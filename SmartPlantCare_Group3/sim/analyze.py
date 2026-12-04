#!/usr/bin/env python3
# checks + scope plots + summary.md for the sim results
import csv, json, re, statistics, sys, os
import matplotlib; matplotlib.use('Agg')
import matplotlib.pyplot as plt
R = sys.argv[1] if len(sys.argv) > 1 else 'results'
NAMES = {1: 'Dry start (30 %), 36 h', 2: 'Wet start (65 %), 12 h', 3: 'Small reservoir (560 mL), dry start (10 %), 6 h',
         4: 'Sensor out of the soil (reads dry air), 3 h', 5: 'Low battery 3.35 V, 6 h', 6: 'Daily limit 0 mL, dry start, 3 h',
         7: 'Power-on restart after a no_rise fault (resets at 1.5 h and 11 h), 12 h'}
RAW_DRY, RAW_WET = 2900, 1300
def raw_at(pct): return RAW_DRY - (RAW_DRY - RAW_WET) * pct / 100
START_RAW, STOP_RAW = raw_at(35), raw_at(55)
RESETS = {7: (5400.0, 39600.0)}
FW = 'unknown'
def fw_version():
    m = re.search(r'fw (\d+\.\d+\.\d+)', open(f'{R}/s1_serial.log').read())
    return m.group(1) if m else 'unknown'

def load(s):
    tr = list(csv.DictReader(open(f'{R}/s{s}_trace.csv')))
    ev = list(csv.DictReader(open(f'{R}/s{s}_pump_events.csv')))
    tel = [json.loads(l) for l in open(f'{R}/s{s}_telemetry.jsonl')]
    log = open(f'{R}/s{s}_serial.log').read()
    return tr, ev, tel, log

def episodes(log):
    eps = []; cur = None
    for line in log.splitlines():
        m = re.match(r'\[\s*([\d.]+) s\] (.*)', line)
        if not m: continue
        t, msg = float(m.group(1)), m.group(2)
        if 'dryness confirmed: watering' in msg: cur = {'start': t, 'after': []}
        m2 = re.search(r'after pulse (\d+): moisture ([\d.]+)%', msg)
        if m2 and cur is not None: cur['after'].append(float(m2.group(2)))
        m3 = re.search(r'watered (\d+) pulse\(s\), (\d+) mL today', msg)
        if m3 and cur is not None:
            cur['pulses'] = int(m3.group(1)); cur['ml_today'] = int(m3.group(2)); cur['end'] = t; eps.append(cur); cur = None
    return eps

def power(log):
    a = [int(x) for x in re.findall(r'\[POWER\] awake (\d+) ms', log)]
    return a

def check(s, tr, ev, tel, log):
    ons = [e for e in ev if e['event'] == 'pump_on']; offs = [e for e in ev if e['event'] == 'pump_off']
    tl = [x['payload'] for x in tel if x['topic'].endswith('/telemetry') and isinstance(x['payload'], dict)]
    alerts = [x['payload']['kind'] for x in tel if x['topic'].endswith('/alert')]
    eps = episodes(log); C = []
    if s in (1, 3, 4):
        ok = True
        for i, p in enumerate(tl):
            if p.get('watered_ml', 0) > 0:
                prev = [q.get('moist_pct', 100) for q in tl[max(0, i - 2):i]]
                if p.get('dry_streak', 0) < 3 or len(prev) < 2 or any(v >= 35 for v in prev): ok = False
        C.append(('Waters only after 3 dry readings in a row', ok))
        lens = [float(b['t_s']) - float(a['t_s']) for a, b in zip(ons, offs)]
        C.append(('Every pump run 30 s or less', all(l <= 30.0 for l in lens)))
    if s == 1:
        C.append(('Each episode stops at 55 % or after 4 pulses', all(e['pulses'] <= 4 and (e['pulses'] == 4 or (e['after'] and e['after'][-1] >= 55)) for e in eps) and len(eps) > 0))
        days = {}
        for row in tr: days[int(float(row['t_s']) // 1)] = 0
        maxday = max(float(r['delivered_today_ml']) for r in tr)
        C.append((f'Water per day 400 mL or less (max {maxday:.0f} mL)', maxday <= 400.0001))
        gaps = [eps[i + 1]['start'] - eps[i]['end'] for i in range(len(eps) - 1)]
        C.append(('30 min lockout between waterings', all(g >= 1800 for g in gaps)))
        C.append((f'Watering happened ({len(eps)} episodes)', len(eps) >= 1))
    if s in (2, 5, 6):
        C.append(('Pump never runs', len(ons) == 0))
    if s == 3:
        C.append(('reservoir_empty alert raised', 'reservoir_empty' in alerts))
        C.append(('Never starts the pump with the float at EMPTY', all(float(e['reservoir_ml']) >= 500 for e in ons)))
    if s == 4:
        C.append(('no_rise alert after 4 pulses', 'no_rise' in alerts and len(ons) == 4))
        C.append(('No watering after the fault', 'watering blocked: no_rise fault not cleared' in log and len(ons) == 4))
    if s == 5:
        C.append(('low_battery alert raised', 'low_battery' in alerts))
        sl = [int(x) for x in re.findall(r'deep sleep (\d+) s', log)]
        C.append(('Sleeps 1 h between wakes', len(sl) > 0 and all(x == 3600 for x in sl)))
    if s == 6:
        C.append(('Logs "watering off"', 'watering off: daily limit is 0 mL' in log))
    if s == 7:
        r1, r2 = RESETS[7]
        st = [(x['t'], x['payload']) for x in tel if x['topic'].endswith('/state')]
        after = lambda t0: next(p for t, p in st if t >= t0)
        C.append(('no_rise alert after 4 pulses', 'no_rise' in alerts and len(ons) == 4))
        C.append(('Power-on reset restores 160 mL and the latched fault from flash',
                  re.search(r'\[\s*5400\.0 s\] \[BOOT\] guard restored after power_on reset: 160 mL today .* no_rise SET', log) is not None))
        p1 = after(r1)
        C.append((f'First state after the reset: fault_no_rise {p1["fault_no_rise"]}, water_ml_today {p1["water_ml_today"]:.0f}',
                  p1['fault_no_rise'] is True and abs(p1['water_ml_today'] - 160) < 0.5))
        C.append(('No pump run after either reset', all(float(e['t_s']) < r1 for e in ons)))
        p2 = after(r2)
        C.append((f'Reset on the next day: day total back to {p2["water_ml_today"]:.0f} mL, fault still latched',
                  p2['fault_no_rise'] is True and p2['water_ml_today'] == 0))
    return C, eps, alerts, ons

def scope(s, tr, ev, tel, path, upto=None, title=True):
    t = [float(r['t_s']) / 3600 for r in tr]
    plt.style.use('dark_background')
    fig, ax = plt.subplots(4, 1, figsize=(19.2, 10.8), dpi=100, sharex=True)
    fig.patch.set_facecolor('#1e1e1e')
    tl = [(x['t'] / 3600, x['payload']) for x in tel if x['topic'].endswith('/telemetry') and isinstance(x['payload'], dict)]
    Y = '#f2c94c'; C2 = '#4fc3f7'
    ax[0].plot(t, [float(r['raw_adc']) for r in tr], color=Y, lw=1.6, label='sensor (no noise)')
    ax[0].plot([a for a, p in tl], [p['moist_raw'] for a, p in tl], 'o', color='white', ms=3, label='firmware reading at each wake')
    ax[0].axhline(START_RAW, color='#ef5350', ls='--', lw=1.2, label=f'start {START_RAW:.0f} (35 %)')
    ax[0].axhline(STOP_RAW, color='#66bb6a', ls='--', lw=1.2, label=f'stop {STOP_RAW:.0f} (55 %)')
    ax[0].set_ylabel('Soil raw ADC'); ax[0].invert_yaxis()
    ax[1].plot(t, [float(r['moisture_pct']) for r in tr], color=Y, lw=1.6, label='sensor sees')
    ax[1].plot(t, [float(r['soil_ml']) / 10 for r in tr], color=C2, lw=1, alpha=0.7, label='soil water')
    ax[1].axhline(35, color='#ef5350', ls='--', lw=1.2); ax[1].axhline(55, color='#66bb6a', ls='--', lw=1.2)
    ax[1].set_ylabel('Moisture %')
    # pump command from exact events
    px, py = [0], [0]
    for e in ev:
        tt = float(e['t_s']) / 3600; v = 1 if e['event'] == 'pump_on' else 0
        px += [tt, tt]; py += [1 - v, v]
    px.append(t[-1]); py.append(py[-1])
    ax[2].plot(px, py, color=Y, lw=1.6); ax[2].set_ylim(-0.15, 1.25); ax[2].set_yticks([0, 1]); ax[2].set_ylabel('Pump (GPIO26)')
    ax[3].plot(t, [float(r['reservoir_ml']) for r in tr], color=C2, lw=1.6, label='reservoir mL')
    ax[3].plot(t, [float(r['delivered_today_ml']) for r in tr], color=Y, lw=1.6, label='water given today mL')
    ax[3].axhline(500, color='#ef5350', ls=':', lw=1, label='float EMPTY (500 mL)')
    ax[3].set_ylabel('mL'); ax[3].set_xlabel('Time (h) from Thu Nov 19, 14:00')
    for rt in RESETS.get(s, ()):
        for a in ax: a.axvline(rt / 3600, color='#ff80ab', ls='-.', lw=1.2)
    if s in RESETS: ax[2].text(RESETS[s][0] / 3600, 1.1, ' power-on reset', color='#ff80ab', fontsize=10)
    for a in ax:
        a.set_facecolor('#000000'); a.grid(color='#3a3a3a', lw=0.6)
        if a.get_legend_handles_labels()[0]: a.legend(loc='upper right', fontsize=9, framealpha=0.6)
    ax[3].set_xlim(0, t[-1])
    if title: fig.suptitle(f'PlantCare firmware v{fw_version()}, closed-loop simulation · scenario {s}: {NAMES[s]}', fontsize=15)
    fig.tight_layout(rect=(0, 0, 1, 0.96 if title else 1))
    fig.savefig(path, facecolor=fig.get_facecolor()); 
    return fig, ax

if __name__ == '__main__':
    rows = []; detail = []
    FW = fw_version()
    for s in range(1, 8):
        tr, ev, tel, log = load(s)
        C, eps, alerts, ons = check(s, tr, ev, tel, log)
        aw = power(log)
        f, a = scope(s, tr, ev, tel, f'{R}/s{s}_scope.png'); plt.close(f)
        first = f'{float(ons[0]["t_s"])/60:.1f} min' if ons else 'none'
        delivered = sum(2 for _ in ons)  # set properly below
        ml = 0.0
        for e_on, e_off in zip([e for e in ev if e['event']=='pump_on'], [e for e in ev if e['event']=='pump_off']):
            ml += (float(e_off['t_s']) - float(e_on['t_s'])) * 20
        allpass = all(ok for _, ok in C)
        rows.append((s, NAMES[s], 'PASS' if allpass else 'FAIL', first, len(ons), ml, len(aw),
                     f'{min(aw)/1000:.1f} / {statistics.median(aw)/1000:.1f} / {max(aw)/1000:.1f}' if aw else '-', sorted(set(alerts))))
        detail.append((s, C))
    L = [f'# Closed-loop simulation of PlantCare firmware v{FW}', '',
         f'The unmodified firmware (PlantCare.ino v{FW}) was compiled for a PC and run against a model of the pot: soil water with a 90 s',
         'infiltration lag to the sensor, about 250 mL/day evapotranspiration (more in daylight), drainage back to the reservoir above 800 mL,',
         'a 20 mL/s pump, a float switch that reads EMPTY below 500 mL, an INA219 at 0x40 and 8 counts of ADC noise. Calibration: raw 2900 in',
         'dry air, 1300 in water (35 % = raw 2340, 55 % = raw 2020). Each scenario starts Thu Nov 19, 14:00 (Toronto time) after a power-on reset.',
         'Scenario 7 also cuts the power at 1.5 h and at 11 h (01:00 the next day): RTC memory is cleared, flash is kept.', '',
         '| # | Scenario | Result | First pump start | Pump runs | Water (mL) | Wakes | Awake s (min / median / max) | Alerts |',
         '| --- | --- | --- | --- | --- | --- | --- | --- | --- |']
    for s, n, res, first, nons, ml, nw, aw, al in rows:
        L.append(f'| {s} | {n} | {res} | {first} | {nons} | {ml:.0f} | {nw} | {aw} | {", ".join(al) or "none"} |')
    L += ['', '## Checks', '']
    for s, C in detail:
        L.append(f'**Scenario {s}: {NAMES[s]}**'); L.append('')
        for c, ok in C: L.append(f'- {"PASS" if ok else "FAIL"}: {c}')
        L.append('')
    L += ['## Not simulated', '',
          '- DHT11 timing: the model has no DHT11, so air readings are "n/a" (the sensor reads are skipped, as on a unit without one).',
          '- Real Wi-Fi, TLS and the cloud broker: Wi-Fi connects after 1.2 s and MQTT always succeeds; publishes are recorded to the telemetry file.',
          '- Deep-sleep current and battery discharge: the battery voltage is fixed per scenario.',
          '- Awake times are virtual: they come from the firmware\'s own [POWER] lines on the simulated clock (sensor settle and ADC averaging,',
          '  Wi-Fi 1.2 s, MQTT 1.5 s listen window). A wake that waters also includes its 60 s soaks spent in light sleep, hence the maximum',
          '  of about 4 min. The Wokwi runs of Nov 15 (v0.4.1) and Nov 29 (v0.4.4) both measured about 4.2 to 9.0 s for ordinary wakes.', '',
          'Files per scenario: sN_serial.log (firmware serial output with simulated time), sN_telemetry.jsonl (every MQTT publish),',
          'sN_trace.csv (model state every 5 s), sN_pump_events.csv (exact pump on/off), sN_scope.png (scope view).']
    open(f'{R}/summary.md', 'w').write('\n'.join(L) + '\n')
    print('\n'.join(L[:20]))
