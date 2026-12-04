#!/usr/bin/env python3
"""
Makes the report figures/tables from the logged data.

usage:
    python tools/analyze.py --db plantcare.db [--lab lab_log.csv] [--plant pot01]
                            --start "YYYY-MM-DD HH:MM" --out results-pot01

in: plantcare.db from Node-RED, optional lab log CSV (ts,pot,kind,value,note). only rows
after --start. moisture is recalculated from raw with one calibration (--raw-dry/--raw-wet,
default = newest saved settings).
lab log kinds: weight_g, water_ml, ref_temp_c, ref_rh_pct, pump_ml_s, sleep_ma, note.
notes "USB backup in"/"USB backup out" mark time that doesn't count as solar.
out: PNGs, CSVs and summary.md in --out
"""
import argparse
import json
import math
import os
import sqlite3
import sys
from datetime import datetime, timezone, timedelta

import numpy as np
import pandas as pd
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import matplotlib.dates as mdates

TZ = "America/Toronto"
COLOR = {"auto": "#2f7d4a", "control": "#7f8c8d", "water": "#2471a3", "low": "#c0392b",
         "target": "#d68910", "air": "#c0392b", "rh": "#2471a3"}


# loading
def to_local(ts_series):
    return pd.to_datetime(ts_series, unit="s", utc=True).dt.tz_convert(TZ)


def load(args):
    con = sqlite3.connect(args.db)
    tel = pd.read_sql("SELECT * FROM telemetry WHERE plant = ? ORDER BY ts", con, params=[args.plant])
    ev = pd.read_sql("SELECT * FROM events WHERE plant = ? ORDER BY ts", con, params=[args.plant])
    cfg = pd.read_sql("SELECT * FROM config WHERE plant = ?", con, params=[args.plant])
    try:
        lab = pd.read_sql("SELECT ts, pot, kind, value, note FROM lab_log WHERE plant = ? ORDER BY ts",
                          con, params=[args.plant])
    except Exception:
        lab = pd.DataFrame(columns=["ts", "pot", "kind", "value", "note"])
    con.close()
    # db rows are already per pot
    lab["pot"] = lab["pot"].astype(str).str.strip().str.lower()
    lab.loc[lab.pot.isin([args.plant.lower(), "auto", "smart", "plant"]), "pot"] = "auto"
    if args.lab:
        extra = pd.read_csv(args.lab)
        if not pd.api.types.is_numeric_dtype(extra["ts"]):
            local = pd.to_datetime(extra["ts"]).dt.tz_localize(TZ, ambiguous="NaT", nonexistent="shift_forward")
            extra["ts"] = ((local - pd.Timestamp("1970-01-01", tz="UTC")).dt.total_seconds()).astype("int64")
        extra["note"] = extra.get("note", "").fillna("") if "note" in extra else ""
        # shared CSV: "auto" (old rows) = pot01
        extra["pot"] = extra["pot"].astype(str).str.strip().str.lower()
        extra.loc[extra.pot.isin(["auto", "smart", "plant", "nan", ""]), "pot"] = "pot01"
        me = args.plant.lower()
        keep = extra.pot.eq(me) | (extra.pot.eq("control") & (me == "pot01"))
        extra = extra[keep].copy()
        extra.loc[extra.pot.eq(me), "pot"] = "auto"
        lab = pd.concat([lab, extra[["ts", "pot", "kind", "value", "note"]]], ignore_index=True)

    start = int(pd.Timestamp(args.start, tz=TZ).timestamp()) if args.start else 0
    end = int(pd.Timestamp(args.end, tz=TZ).timestamp()) if args.end else 2**31
    tel = tel[(tel.ts >= start) & (tel.ts <= end)].copy()
    ev = ev[(ev.ts >= start) & (ev.ts <= end)].copy()
    lab = lab[(lab.ts >= start) & (lab.ts <= end)].copy()
    tel = tel.drop_duplicates(subset=["ts"]).sort_values("ts")
    for df in (tel, ev, lab):
        df["t"] = to_local(df["ts"]) if len(df) else pd.Series(dtype="datetime64[ns, America/Toronto]")

    # these are only in the raw JSON
    def jget(s, key):
        try:
            return json.loads(s).get(key)
        except Exception:
            return None
    tel["pump_ms"] = [jget(s, "pump_ms") for s in tel["json"]] if len(tel) else []
    tel["pump_ms"] = pd.to_numeric(tel["pump_ms"], errors="coerce")
    settings = json.loads(cfg.json.iloc[0]) if len(cfg) else {}
    return tel, ev, lab, settings


# analyses
def recompute_moisture(tel, raw_dry, raw_wet):
    pct = 100.0 * (raw_dry - tel["moist_raw"]) / float(raw_dry - raw_wet)
    tel["moist"] = pct.clip(0, 100)
    return tel


def completeness(tel, wake_min):
    # gap > 1.5 intervals = (gap/interval - 1) missed wakes
    if len(tel) < 2:
        return pd.DataFrame(), 0.0
    gaps = np.diff(tel["ts"].values) / 60.0
    missed = np.where(gaps > 1.5 * wake_min, np.round(gaps / wake_min) - 1, 0)
    tel = tel.copy()
    tel["missed_before"] = np.concatenate([[0], missed])
    day = tel["t"].dt.date
    per_day = tel.groupby(day).agg(received=("ts", "size"), missed=("missed_before", "sum"))
    per_day["missed_pct"] = 100 * per_day.missed / (per_day.received + per_day.missed)
    total = 100 * per_day.missed.sum() / max(1, per_day.received.sum() + per_day.missed.sum())
    return per_day, total


def dry_downs(tel, ev, min_hours):
    # split at each watering, fit a line to each dry spell
    water_ts = sorted(set(tel.loc[tel.watered_ml > 0, "ts"]).union(
        ev.loc[ev.kind == "watered", "ts"]))
    bounds = [tel.ts.min()] + water_ts + [tel.ts.max() + 1]
    rows = []
    for a, b in zip(bounds[:-1], bounds[1:]):
        seg = tel[(tel.ts > a + 1800) & (tel.ts < b)]          # skip 30 min soak-in
        if len(seg) < 6 or (seg.ts.max() - seg.ts.min()) / 3600 < min_hours:
            continue
        hours = (seg.ts - seg.ts.min()) / 3600.0
        slope, icpt = np.polyfit(hours, seg.moist, 1)
        pred = slope * hours + icpt
        ss = ((seg.moist - pred) ** 2).sum()
        r2 = 1 - ss / max(1e-9, ((seg.moist - seg.moist.mean()) ** 2).sum())
        rows.append(dict(start=seg.t.iloc[0], end=seg.t.iloc[-1], hours=float(hours.max()),
                         rate_pct_per_h=-slope, r2=r2,
                         air_t=seg.air_t.mean(), air_rh=seg.air_rh.mean(),
                         lux=seg.lux.mean() if seg.lux.notna().any() else np.nan,
                         daylight_share=float((seg.t.dt.hour.between(7, 16)).mean())))
    dd = pd.DataFrame(rows)
    if len(dd):
        # only spells that actually dried and fit a line
        dd["used"] = (dd.rate_pct_per_h > 0) & (dd.r2 >= 0.5)
    return dd


def climate_model(dd):
    # one factor at a time (too few spells for a multiple regression)
    use = dd[dd.used]
    out = {}
    for col, label in [("daylight_share", "daylight share"), ("air_t", "air temperature"),
                       ("air_rh", "humidity"), ("lux", "light (lux)")]:
        u = use.dropna(subset=[col])
        if len(u) >= 4 and u[col].std() > 0:
            f = fit_line(u[col].values, u.rate_pct_per_h.values)
            if f:
                out[label] = f
    return out or None


def water_use(tel, lab, pump_ml_s):
    tel = tel.copy()
    if tel["pump_ms"].notna().any() and pump_ml_s:
        tel["water_ml"] = tel["pump_ms"].fillna(0) / 1000.0 * pump_ml_s
        basis = f"pump run time x calibrated {pump_ml_s:g} mL/s"
    else:
        tel["water_ml"] = tel["watered_ml"].fillna(0)
        basis = "firmware estimate (watered_ml, at the flow rate set at the time)"
    auto = tel.groupby(tel.t.dt.date)["water_ml"].sum().rename("auto_ml")
    ctrl = lab[(lab.kind == "water_ml") & (lab.pot == "control")]
    ctrl = ctrl.groupby(ctrl.t.dt.date)["value"].sum().rename("control_ml") if len(ctrl) else pd.Series(dtype=float, name="control_ml")
    out = pd.concat([auto, ctrl], axis=1).fillna(0)
    return out, basis


def nearest_join(lab_rows, tel, col, max_min=30):
    # nearest telemetry within max_min of each lab reading
    pairs = []
    for _, r in lab_rows.iterrows():
        d = (tel.ts - r.ts).abs()
        if len(d) and d.min() <= max_min * 60:
            pairs.append((r.value, tel.loc[d.idxmin(), col], r.t))
    return pd.DataFrame(pairs, columns=["ref", "sensor", "t"])


def fit_line(x, y):
    if len(x) < 3:
        return None
    m, c = np.polyfit(x, y, 1)
    pred = m * x + c
    rmse = math.sqrt(((y - pred) ** 2).mean())
    r2 = 1 - ((y - pred) ** 2).sum() / max(1e-9, ((y - y.mean()) ** 2).sum())
    return dict(slope=m, intercept=c, r2=r2, rmse=rmse, n=len(x))


def usb_backup_periods(lab, end_ts):
    # (start, end) from the USB backup in/out notes, no "out" = till end_ts
    n = lab[lab.kind.astype(str).str.lower().eq("note")].copy()
    txt = n["note"].astype(str).str.lower()
    marks = n.assign(m=np.where(txt.str.contains("usb backup in"), 1,
                                np.where(txt.str.contains("usb backup out"), -1, 0)))
    marks = marks[marks.m != 0].sort_values("ts")
    periods, start = [], None
    for ts, m in zip(marks.ts, marks.m):
        if m == 1 and start is None:
            start = int(ts)
        elif m == -1 and start is not None:
            periods.append((start, int(ts)))
            start = None
    if start is not None:
        periods.append((start, int(end_ts)))
    return periods


def energy(tel, lab, sleep_ma_arg, wake_min):
    # awake mAh from the INA219 + sleep mAh from the measured sleep current
    # (lab log sleep_ma or --sleep-ma), the INA219 is off in deep sleep
    t = tel.dropna(subset=["awake_mah"])
    per_day = t.groupby(t.t.dt.date).agg(wakes=("awake_mah", "size"), awake_mah=("awake_mah", "sum"))
    # negative current = charging. one snapshot per wake so it's an estimate. skip USB backup time
    c = tel.dropna(subset=["batt_ma"])
    periods = usb_backup_periods(lab, tel.ts.max() if len(tel) else 0)
    if len(c):
        on_usb = np.zeros(len(c), dtype=bool)
        for a, b in periods:
            on_usb |= (c.ts.values >= a) & (c.ts.values <= b)
        c = c.assign(chg=np.where(on_usb, 0.0, (-c.batt_ma).clip(lower=0) * wake_min / 60.0),
                     usb_h=np.where(on_usb, wake_min / 60.0, 0.0))
        per_day = per_day.join(c.groupby(c.t.dt.date)["chg"].sum().rename("charge_est_mah"), how="outer")
        if periods:
            per_day = per_day.join(c.groupby(c.t.dt.date)["usb_h"].sum().rename("usb_backup_h"), how="left")
    sleep_src = None
    sleep_ma = None
    s = lab[lab.kind == "sleep_ma"]
    if len(s):
        sleep_ma, sleep_src = float(s.value.iloc[-1]), "measured (lab log)"
    elif sleep_ma_arg is not None:
        sleep_ma, sleep_src = sleep_ma_arg, "entered on the command line"
    if sleep_ma is not None:
        per_day["sleep_mah"] = sleep_ma * 24
        per_day["total_mah"] = per_day.awake_mah + per_day.sleep_mah
    # awake_mah is for the previous wake, so pair with the next row.
    # pump cost = pumping wakes minus median non-pumping wake
    pump = None
    if tel["pump_ms"].notna().any() and len(tel) > 2:
        w = tel[["ts", "t", "pump_ms"]].copy()
        w["wake_mah"] = tel["awake_mah"].shift(-1).values
        nxt = tel["ts"].shift(-1).values - tel["ts"].values
        w = w[(nxt <= 1.5 * wake_min * 60) & w.wake_mah.notna()]
        pumped = w.pump_ms.fillna(0) > 0
        if pumped.any() and (~pumped).sum() >= 5:
            base = float(w.loc[~pumped, "wake_mah"].median())
            pw = w[pumped].assign(pump_s=lambda d: d.pump_ms / 1000.0,
                                  pump_extra_mah=lambda d: (d.wake_mah - base).clip(lower=0))
            pump = pw.groupby(pw.t.dt.date).agg(pump_wakes=("ts", "size"), pump_s=("pump_s", "sum"),
                                                pump_extra_mah=("pump_extra_mah", "sum"))
            per_day = per_day.join(pump, how="left")
            per_day[["pump_wakes", "pump_s", "pump_extra_mah"]] = per_day[["pump_wakes", "pump_s", "pump_extra_mah"]].fillna(0)
    bv = tel.dropna(subset=["batt_v"])
    slope = None
    if len(bv) > 10:
        days = (bv.ts - bv.ts.min()) / 86400.0
        slope = float(np.polyfit(days, bv.batt_v, 1)[0])
    return per_day, sleep_ma, sleep_src, slope, pump is not None


# figures
def style(ax, title, ylabel):
    ax.set_title(title, loc="left", fontsize=11, fontweight="bold")
    ax.set_ylabel(ylabel)
    ax.grid(alpha=0.25)
    ax.spines[["top", "right"]].set_visible(False)


def date_axis(ax):
    ax.xaxis.set_major_formatter(mdates.DateFormatter("%b %d", tz=TZ))


def fig_timeline(tel, ev, settings, path):
    fig, (a1, a2) = plt.subplots(2, 1, figsize=(10, 6), sharex=True, gridspec_kw=dict(height_ratios=[2, 1]))
    a1.plot(tel.t, tel.moist, color=COLOR["auto"], lw=1.2, label="Soil moisture (% of sensor range)")
    if settings.get("moist_low"):
        a1.axhline(settings["moist_low"], color=COLOR["low"], ls="--", lw=1, label="Dry threshold")
    if settings.get("moist_target"):
        a1.axhline(settings["moist_target"], color=COLOR["target"], ls=":", lw=1, label="Target")
    w = tel[tel.watered_ml > 0]
    a1.scatter(w.t, w.moist, color=COLOR["water"], zorder=3, s=22, label="Watering")
    style(a1, "Soil moisture and watering", "%")
    a1.legend(loc="upper right", fontsize=8, frameon=False)
    if tel.air_t.notna().any():
        a2.plot(tel.t, tel.air_t, color=COLOR["air"], lw=1, label="Air temperature (°C)")
        a2b = a2.twinx()
        a2b.plot(tel.t, tel.air_rh, color=COLOR["rh"], lw=1, label="Humidity (%RH)")
        a2b.set_ylabel("%RH")
        a2.legend(loc="upper left", fontsize=8, frameon=False)
        a2b.legend(loc="upper right", fontsize=8, frameon=False)
    style(a2, "Air (DHT11)", "°C")
    date_axis(a2)
    fig.tight_layout()
    fig.savefig(path, dpi=150)
    plt.close(fig)


def fig_dry_down(dd, model, path):
    fig, ax = plt.subplots(figsize=(6, 4))
    use = dd[dd.used]
    xcol, xlabel = ("lux", "mean light during the dry spell (lux)") if use.lux.notna().sum() >= 4 else \
                   ("daylight_share", "share of the dry spell in daylight (07-17 h)")
    ax.scatter(use[xcol], use.rate_pct_per_h, color=COLOR["auto"])
    for _, r in use.iterrows():
        ax.annotate(r.start.strftime("%b %d"), (r[xcol], r.rate_pct_per_h), fontsize=7,
                    xytext=(3, 3), textcoords="offset points", color="#666")
    style(ax, "Dry-down rate vs light", "moisture loss (% per hour)")
    ax.set_xlabel(xlabel)
    f = fit_line(use[xcol].dropna().values, use.loc[use[xcol].notna(), "rate_pct_per_h"].values)
    if f:
        xs = np.linspace(use[xcol].min(), use[xcol].max(), 20)
        ax.plot(xs, f["slope"] * xs + f["intercept"], color="#666", lw=1)
        ax.text(0.02, 0.95, f"R² = {f['r2']:.2f}, n = {f['n']}", transform=ax.transAxes, fontsize=8, va="top")
    fig.tight_layout()
    fig.savefig(path, dpi=150)
    plt.close(fig)


def fig_water(wu, path, plant="smart pot"):
    fig, ax = plt.subplots(figsize=(8, 3.5))
    x = np.arange(len(wu))
    ax.bar(x - 0.2, wu.auto_ml, 0.4, color=COLOR["auto"], label=f"{plant} (automatic)")
    if "control_ml" in wu and wu.control_ml.sum() > 0:
        ax.bar(x + 0.2, wu.control_ml, 0.4, color=COLOR["control"], label="Control pot (by hand)")
    ax.set_xticks(x, [d.strftime("%b %d") for d in wu.index], rotation=45, ha="right", fontsize=8)
    style(ax, "Water given per day", "mL")
    ax.legend(fontsize=8, frameon=False)
    fig.tight_layout()
    fig.savefig(path, dpi=150)
    plt.close(fig)


def fig_scatter(df, fit, title, xl, yl, path):
    fig, ax = plt.subplots(figsize=(5, 4))
    ax.scatter(df.ref, df.sensor, color=COLOR["auto"])
    if fit:
        xs = np.linspace(df.ref.min(), df.ref.max(), 20)
        ax.plot(xs, fit["slope"] * xs + fit["intercept"], color="#666", lw=1)
        ax.text(0.02, 0.95, f"R² = {fit['r2']:.2f}, RMSE = {fit['rmse']:.1f}, n = {fit['n']}",
                transform=ax.transAxes, fontsize=8, va="top")
    style(ax, title, yl)
    ax.set_xlabel(xl)
    fig.tight_layout()
    fig.savefig(path, dpi=150)
    plt.close(fig)


def fig_battery(tel, path):
    bv = tel.dropna(subset=["batt_v"])
    fig, ax = plt.subplots(figsize=(8, 3))
    ax.plot(bv.t, bv.batt_v, color=COLOR["auto"], lw=1)
    style(ax, "Battery voltage", "V")
    date_axis(ax)
    fig.tight_layout()
    fig.savefig(path, dpi=150)
    plt.close(fig)


# main
def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--db", default="plantcare.db")
    p.add_argument("--plant", default="pot01")
    p.add_argument("--start", help='first moment of real data, e.g. "2026-11-10 12:00" (Toronto time)')
    p.add_argument("--end")
    p.add_argument("--lab", help="extra lab-log CSV: ts,pot,kind,value,note")
    p.add_argument("--raw-dry", type=float)
    p.add_argument("--raw-wet", type=float)
    p.add_argument("--pump-ml-s", type=float, help="calibrated pump flow (default: lab log, then settings)")
    p.add_argument("--sleep-ma", type=float, help="measured deep-sleep current at the cell, if not in the lab log")
    p.add_argument("--min-dry-hours", type=float, default=6)
    p.add_argument("--cell-mah", type=float, default=2500, help="cell capacity for the autonomy estimate")
    p.add_argument("--out", default="results")
    args = p.parse_args()

    tel, ev, lab, settings = load(args)
    if len(tel) < 3:
        sys.exit("Not enough telemetry after --start.")
    os.makedirs(args.out, exist_ok=True)
    raw_dry = args.raw_dry or settings.get("raw_dry", 3000)
    raw_wet = args.raw_wet or settings.get("raw_wet", 1200)
    wake_min = settings.get("sleep_min", 15)
    pump_lab = lab[lab.kind == "pump_ml_s"]
    pump_ml_s = args.pump_ml_s or (float(pump_lab.value.mean()) if len(pump_lab) else settings.get("pump_ml_s"))
    tel = recompute_moisture(tel, raw_dry, raw_wet)

    out = lambda name: os.path.join(args.out, name)
    lines = [f"# Results summary ({args.plant})", "",
             f"Data from {tel.t.iloc[0]:%Y-%m-%d %H:%M} to {tel.t.iloc[-1]:%Y-%m-%d %H:%M} (Toronto), "
             f"{len(tel)} wakes. Moisture recomputed with raw_dry={raw_dry:g}, raw_wet={raw_wet:g} "
             f"(\"% of sensor range\").", ""]

    per_day, total_missed = completeness(tel, wake_min)
    per_day.to_csv(out("completeness_by_day.csv"))
    lines += ["## Data completeness", "",
              f"Missed wakes overall: **{total_missed:.1f} %** (gaps longer than 1.5x the {wake_min}-min interval).",
              "", per_day.round(1).to_markdown(), ""]

    fig_timeline(tel, ev, settings, out("fig1_moisture_timeline.png"))

    dd = dry_downs(tel, ev, args.min_dry_hours)
    model = climate_model(dd) if len(dd) else None
    if len(dd):
        dd.to_csv(out("dry_downs.csv"), index=False)
        fig_dry_down(dd, model, out("fig2_dry_down_vs_temp.png"))
        mean_rate = dd[dd.used].rate_pct_per_h.mean()
        lines += ["## Dry-down", "", dd.assign(start=dd.start.dt.strftime("%m-%d %H:%M"),
                                             end=dd.end.dt.strftime("%m-%d %H:%M")).round(3).to_markdown(index=False), "",
                  f"Mean dry-down {mean_rate:.2f} %/h over {int(dd.used.sum())} of {len(dd)} dry spells "
                  f"(spells where moisture didn't fall or R2 < 0.5 are left out)."]
        if settings.get("moist_target") and settings.get("moist_low") and mean_rate > 0:
            hrs = (settings["moist_target"] - settings["moist_low"]) / mean_rate
            lines += [f"Simple next-watering model: from target {settings['moist_target']}% to threshold "
                      f"{settings['moist_low']}% takes about **{hrs:.0f} h** at the mean rate."]
        if model:
            lines += ["", "What drives the dry-down rate (one factor at a time):", "",
                      "| factor | slope (%/h per unit) | R2 | n |", "|---|---|---|---|"]
            for k, f in model.items():
                lines += [f"| {k} | {f['slope']:.4f} | {f['r2']:.2f} | {f['n']} |"]
        else:
            lines += ["Fewer than 4 usable dry spells: no driver analysis (report the mean rate only)."]
        lines += [""]

    wu, basis = water_use(tel, lab, pump_ml_s)
    wu.to_csv(out("water_by_day.csv"))
    fig_water(wu, out("fig3_water_per_day.png"), args.plant)
    lines += ["## Water use", "", f"Smart pot water from: {basis}.", "", wu.round(0).to_markdown(), "",
              f"Totals: smart pot {wu.auto_ml.sum():.0f} mL, control {wu.get('control_ml', pd.Series([0])).sum():.0f} mL.", ""]

    lines += ["## Sensor validation", ""]
    w = lab[(lab.kind == "weight_g") & (lab.pot == "auto")]
    if len(w):
        pr = nearest_join(w, tel, "moist_raw", 60)
        fit = fit_line(pr.ref.values, pr.sensor.values) if len(pr) else None
        if fit:
            fig_scatter(pr, fit, "Moisture sensor vs pot weight", "pot weight (g)", "sensor raw (ADC)",
                        out("fig4_moisture_vs_weight.png"))
            lines += [f"- Moisture raw vs pot weight: R2 = {fit['r2']:.2f}, n = {fit['n']} (slope {fit['slope']:.2f} counts/g)."]
    for kind, col, label in [("ref_temp_c", "air_t", "DHT11 temperature"), ("ref_rh_pct", "air_rh", "DHT11 humidity")]:
        r = lab[lab.kind == kind]
        if len(r):
            pr = nearest_join(r, tel, col, 20).dropna()
            if len(pr):
                err = pr.sensor - pr.ref
                lines += [f"- {label}: mean error {err.mean():+.1f}, mean absolute error {err.abs().mean():.1f}, "
                          f"max {err.abs().max():.1f} (n = {len(pr)})."]
    if len(lines) and lines[-1] == "":
        lines += ["No lab-log validation entries in this period yet."]
    lines += [""]

    en, sleep_ma, sleep_src, vslope, has_pump = energy(tel, lab, args.sleep_ma, wake_min)
    if len(en):
        if "total_mah" in en:
            en["total_wh"] = en.total_mah * 3.7 / 1000
        en.to_csv(out("energy_by_day.csv"))
        lines += ["## Energy", "", "Awake charge is measured by the pot's INA219 on every wake."]
        if sleep_ma is not None:
            lines += [f"Sleep charge uses a sleep current of {sleep_ma:g} mA, {sleep_src}."]
        else:
            lines += ["No sleep current entered: totals cover awake time only and understate daily use."]
        if has_pump:
            lines += ["Pumping is included in the awake charge (the INA219 samples during each pulse). "
                      "pump_extra_mah = charge of the wakes that pumped minus a typical wake without pumping."]
        lines += ["", en.round(2).to_markdown(), ""]
        full = en.iloc[1:-1] if len(en) > 2 else en          # first/last day partial
        if "total_mah" in full and len(full):
            use_day = full.total_mah.mean()
            lines += [f"Average use on full days: **{use_day:.0f} mAh/day ({use_day*3.7/1000:.2f} Wh/day)**. "
                      f"A {args.cell_mah:.0f} mAh cell (80 % usable) lasts about **{args.cell_mah*0.8/use_day:.1f} days** with no sun."]
            if "charge_est_mah" in full and full.charge_est_mah.notna().any():
                h = full.charge_est_mah.fillna(0).mean()
                if "usb_backup_h" in en and en.usb_backup_h.fillna(0).sum() > 0:
                    solar_days = full[full.usb_backup_h.fillna(0) == 0]
                    if len(solar_days):
                        h = solar_days.charge_est_mah.fillna(0).mean()
                    lines += [f"USB backup was in for about {en.usb_backup_h.fillna(0).sum():.1f} h in this period "
                              f"(lab log); charging during those hours is left out, and the harvest below is the mean of the "
                              f"{len(solar_days)} full days without any backup."]
                lines += [f"Estimated harvest {h:.0f} mAh/day from 15-min solar charging snapshots: "
                          f"{'more' if h >= use_day else 'less'} than the pot uses ({100*h/use_day:.0f} %)."]
            if has_pump and "awake_mah" in full and full.awake_mah.sum() > 0:
                pe = en.pump_extra_mah.sum()
                lines += [f"Pumping over the whole period: {en.pump_s.sum():.0f} s of pump run time, about "
                          f"**{pe:.1f} mAh** ({100*pe/max(1e-9, en.awake_mah.sum()):.0f} % of the measured awake charge)."]
            lines += [""]
    if vslope is not None:
        fig_battery(tel, out("fig5_battery_voltage.png"))
        lines += [f"Battery voltage trend: {vslope*1000:+.0f} mV/day over the period.", ""]

    alerts = ev[~ev.kind.isin(["watered", "config_sent", "fault_clear_sent"])]
    if len(alerts):
        tab = alerts.groupby("kind").agg(count=("ts", "size"), first=("t", "min"))
        tab["first"] = tab["first"].dt.strftime("%m-%d %H:%M")
        lines += ["## Alerts and failsafe events", "", tab.to_markdown(), ""]

    with open(out("summary.md"), "w") as f:
        f.write("\n".join(lines) + "\n")
    print("\n".join(lines))
    print(f"\nFigures and tables written to {args.out}/")


if __name__ == "__main__":
    main()
