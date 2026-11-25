#!/usr/bin/env python3
"""NiceGUI web app: live seat state, Close button, auto-close timer and history.
Run from the pi folder (.venv/bin/python app.py), then open http://<pi-ip>:8080."""
import asyncio
import hmac
import time
from datetime import datetime

from nicegui import app, ui
from starlette.responses import RedirectResponse

import cfg
import db
import mqtt_bridge as bridge
import seat_topics as T      # mqtt_bridge has already put ../shared on the path

# colour, text colour, one-line meaning
STATE_LOOK = {
    T.DOWN: ("#2e7d32", "#ffffff", "Seat is down"),
    T.UP: ("#f9a825", "#1b1b1b", "Seat is up"),
    T.CLOSING: ("#1976d2", "#ffffff", "Closing the seat..."),
    T.FAULT: ("#c62828", "#ffffff", "Close failed"),
    "UNKNOWN": ("#757575", "#ffffff", "No state received yet"),
}

REASON_TEXT = {
    "boot": "Pico started",
    "reconnect": "Pico reconnected",
    "sensor": "seat lifted",
    "auto": "auto-close timer",
    "manual": "Close button",
    "by_hand": "lowered by hand",
    "close_failed": "close failed",
}

# Colours for the state and level columns of the history tables.
STATE_BADGE = r"""
<q-td :props="props">
  <q-badge :style="{background: ({DOWN:'#2e7d32',UP:'#f9a825',CLOSING:'#1976d2',FAULT:'#c62828'})[props.value] || '#757575',
                    color: props.value === 'UP' ? '#1b1b1b' : '#fff'}">{{ props.value }}</q-badge>
</q-td>"""
LEVEL_BADGE = r"""
<q-td :props="props">
  <q-badge :color="props.value === 'ERROR' ? 'red' : props.value === 'WARN' ? 'orange' : 'grey'">{{ props.value }}</q-badge>
</q-td>"""


# ---------- small formatting helpers ----------
def fmt_duration(seconds):
    """83.4 -> '1 min 23 s'"""
    if seconds is None:
        return "-"
    seconds = int(round(seconds))
    if seconds < 60:
        return "%d s" % seconds
    minutes, secs = divmod(seconds, 60)
    if minutes < 60:
        return "%d min %02d s" % (minutes, secs)
    hours, minutes = divmod(minutes, 60)
    return "%d h %02d min" % (hours, minutes)


def fmt_timer(seconds):
    if seconds is None:
        return "unknown"
    return "off" if seconds == 0 else "%d s" % seconds


def seconds_since(text):
    """Seconds since a Pi-clock text such as '2026-11-17 14:03:00'."""
    try:
        return (datetime.now() - datetime.strptime(text, db.TIME_FORMAT)).total_seconds()
    except (TypeError, ValueError):
        return None


def reason_text(reason):
    return REASON_TEXT.get(reason, reason or "")


def columns(*pairs):
    return [{"name": name, "label": label, "field": name, "align": "left"} for name, label in pairs]


# ---------- login ----------
@ui.page("/login")
def login_page():
    if app.storage.user.get("authenticated"):
        return RedirectResponse("/")
    ui.dark_mode(False)     # the colours are designed for light mode only
    ui.query("body").style("background-color: #f5f5f5")   # else a dark browser theme shows through

    async def try_login():
        if hmac.compare_digest(password.value.encode(), str(cfg.WEB_PASSWORD).encode()):
            app.storage.user["authenticated"] = True
            ui.navigate.to("/")
        else:
            await asyncio.sleep(1)          # slows down password guessing
            password.value = ""
            ui.notify("Wrong password", type="negative")

    with ui.card().classes("absolute-center w-80"):
        ui.label("Toilet seat closer").classes("text-xl font-bold")
        password = ui.input("Password", password=True, password_toggle_button=True).classes("w-full")
        password.on("keydown.enter", try_login)
        ui.button("Log in", on_click=try_login).classes("w-full")


def logout():
    app.storage.user["authenticated"] = False
    ui.navigate.to("/login")


# ---------- the main page ----------
@ui.page("/")
def index_page():
    if not app.storage.user.get("authenticated"):
        return RedirectResponse("/login")
    ui.dark_mode(False)     # the colours are designed for light mode only
    ui.query("body").style("background-color: #f5f5f5")   # else a dark browser theme shows through

    seen = {"rev": -1, "state": None, "online": None, "last_click": 0.0}

    # --- header ---
    with ui.header().classes("items-center justify-between"):
        ui.label("Toilet seat closer").classes("text-lg font-bold")
        ui.button(icon="logout", on_click=logout).props("flat round color=white").tooltip("Log out")

    with ui.column().classes("w-full max-w-3xl mx-auto gap-4"):
        banner = ui.label().classes("w-full p-3 rounded text-white font-medium")
        banner.style("background:#c62828")

        # --- live state ---
        with ui.card().classes("w-full items-center text-center") as state_card:
            state_label = ui.label("UNKNOWN").classes("text-6xl font-bold")
            meaning_label = ui.label().classes("text-xl")
            detail_label = ui.label().classes("text-base")
            pico_label = ui.label().classes("text-sm")

        # --- manual close ---
        close_button = ui.button("Close seat", icon="arrow_downward").props("size=xl").classes("w-full")
        close_hint = ui.label().classes("text-sm text-gray-600 -mt-2")

        # --- auto-close timer ---
        with ui.card().classes("w-full"):
            ui.label("Auto-close timer").classes("text-lg font-medium")
            ui.label("How long the seat can stay up before the Pico closes it. "
                     "0 turns auto-close off; otherwise 5 to 600 seconds.").classes("text-sm text-gray-600")
            with ui.row().classes("items-center w-full"):
                timer_input = ui.number("Seconds", value=int(db.get_setting("auto_close_s", cfg.DEFAULT_AUTO_CLOSE_S)),
                                        min=0, max=T.TIMER_MAX_S, step=1, precision=0).classes("w-40")
                save_button = ui.button("Save", icon="save")
            timer_status = ui.label().classes("text-sm")

        # --- numbers ---
        with ui.row().classes("w-full gap-2"):
            stat_labels = {}
            for key, title in (("today_count", "Left up today"), ("today_avg_s", "Average up time today"),
                               ("today_max_s", "Longest today"), ("faults_today", "Faults today")):
                with ui.card().classes("grow items-center p-2"):
                    stat_labels[key] = ui.label("-").classes("text-xl font-bold")
                    ui.label(title).classes("text-xs text-gray-600")

        # --- history ---
        ui.label("History").classes("text-lg font-medium")
        with ui.tabs().classes("w-full") as tabs:
            tab_states = ui.tab("State changes")
            tab_sessions = ui.tab("Seat up times")
            tab_logs = ui.tab("Logs")
            tab_commands = ui.tab("Commands")
        with ui.tab_panels(tabs, value=tab_states).classes("w-full"):
            with ui.tab_panel(tab_states).classes("p-0"):
                states_table = ui.table(
                    columns=columns(("time", "Time"), ("state", "State"), ("from", "From"), ("reason", "Why")),
                    rows=[], row_key="id", pagination=10).props("dense flat").classes("w-full")
                states_table.add_slot("body-cell-state", STATE_BADGE)
            with ui.tab_panel(tab_sessions).classes("p-0"):
                sessions_table = ui.table(
                    columns=columns(("up", "Went up"), ("down", "Went down"), ("for", "Up for"), ("by", "Closed by")),
                    rows=[], row_key="id", pagination=10).props("dense flat").classes("w-full")
            with ui.tab_panel(tab_logs).classes("p-0"):
                logs_table = ui.table(
                    columns=columns(("time", "Time"), ("source", "From"), ("level", "Level"), ("message", "Message")),
                    rows=[], row_key="id", pagination=10).props("dense flat").classes("w-full")
                logs_table.add_slot("body-cell-level", LEVEL_BADGE)
            with ui.tab_panel(tab_commands).classes("p-0"):
                commands_table = ui.table(
                    columns=columns(("sent", "Sent"), ("cmd", "Command"), ("value", "Value"), ("answered", "Pico answered")),
                    rows=[], row_key="id", pagination=10).props("dense flat").classes("w-full")

    # ---------- actions ----------
    def on_close():
        now = time.monotonic()
        if now - seen["last_click"] < 2:           # ignore a double click
            return
        seen["last_click"] = now
        if bridge.send_close():
            ui.notify("Close command sent", type="positive")
        else:
            ui.notify("Not sent: the web app is not connected to the MQTT broker.", type="negative")

    def on_save():
        value = timer_input.value
        if value is None or value != int(value) or not T.valid_timer(int(value)):
            ui.notify("Enter 0 (auto-close off) or a whole number from %d to %d seconds."
                      % (T.TIMER_MIN_S, T.TIMER_MAX_S), type="negative")
            return
        seconds = int(value)
        snap = bridge.snapshot()
        if not snap["online"]:
            # The saved setting is the truth: mqtt_bridge sends it when the Pico reports its timer again.
            db.set_setting("auto_close_s", seconds)
            ui.notify("The Pico is offline; it will get %s when it reconnects." % fmt_timer(seconds),
                      type="warning")
            return
        if bridge.send_set_timer(seconds):
            ui.notify("Timer sent: %s. Waiting for the Pico to confirm." % fmt_timer(seconds), type="positive")
        else:
            ui.notify("Not sent: the web app is not connected to the MQTT broker.", type="negative")

    close_button.on_click(on_close)
    save_button.on_click(on_save)
    timer_input.on("keydown.enter", on_save)

    # ---------- refreshing ----------
    def reload_tables():
        states_table.rows = [
            {"id": r["id"], "time": r["received_at"], "state": r["state"],
             "from": r["prev_state"] or "", "reason": reason_text(r["reason"])}
            for r in db.get_recent_state_events(50)]
        states_table.update()
        sessions_table.rows = [
            {"id": r["id"], "up": r["went_up_at"] or "", "down": r["went_down_at"],
             "for": fmt_duration(r["up_for_s"]), "by": reason_text(r["closed_by"])}
            for r in db.get_recent_up_sessions(50)]
        sessions_table.update()
        logs_table.rows = [
            {"id": r["id"], "time": r["received_at"], "source": r["source"], "level": r["level"],
             "message": r["message"] or r["event"] or ""}
            for r in db.get_recent_logs(100)]
        logs_table.update()
        commands_table.rows = [
            {"id": r["id"], "sent": r["sent_at"],
             "cmd": "Close seat" if r["cmd"] == T.CMD_CLOSE else "Set timer",
             "value": fmt_timer(r["seconds"]) if r["cmd"] == T.CMD_SET_TIMER else "",
             "answered": r["confirmed_at"] or "no answer"}
            for r in db.get_recent_commands(50)]
        commands_table.update()

        stats = db.get_stats()
        stat_labels["today_count"].text = str(stats["today_count"])
        stat_labels["today_avg_s"].text = fmt_duration(stats["today_avg_s"])
        stat_labels["today_max_s"].text = fmt_duration(stats["today_max_s"])
        stat_labels["faults_today"].text = str(stats["faults_today"])

    def refresh():
        snap = bridge.snapshot()
        state = snap["state"] if snap["state"] in STATE_LOOK else "UNKNOWN"
        online = snap["online"]
        background, text_colour, meaning = STATE_LOOK[state]

        # the big state card
        state_card.style(replace="background:%s;color:%s;opacity:%s" % (background, text_colour, 1 if online else 0.55))
        state_label.text = state
        meaning_label.text = meaning
        if snap["since"]:
            age = seconds_since(snap["since"])
            detail = "since %s" % snap["since"][11:]
            if age is not None:
                detail += " (%s ago)" % fmt_duration(age)
            if snap["reason"]:
                detail += ", " + reason_text(snap["reason"])
            detail_label.text = detail
        else:
            detail_label.text = ""
        if not snap["broker"]:
            pico_label.text = "Not connected to the MQTT broker"
        elif online:
            pico_label.text = "Pico online"
        else:
            pico_label.text = "Pico offline: last known state"

        # the banner
        if not snap["broker"]:
            banner.text = "The web app cannot reach the MQTT broker. The state below may be out of date."
        elif not online:
            banner.text = "The Pico is offline. Showing the last known state."
        elif state == T.FAULT:
            banner.text = "The last close failed. Check the seat, then press Close seat or lower it by hand."
        else:
            banner.text = ""
        banner.set_visibility(bool(banner.text))

        # the Close button
        can_close = online and state in (T.UP, T.FAULT)
        close_button.set_enabled(can_close)
        if can_close:
            close_hint.text = ""
        elif not online:
            close_hint.text = "Unavailable: the Pico is offline."
        elif state == T.CLOSING:
            close_hint.text = "The seat is already closing."
        else:
            close_hint.text = "Nothing to close: the seat is not up."

        # the timer: the saved setting is the truth for every open page
        saved = db.get_setting("auto_close_s")
        confirmed, requested = snap["pico_timer_s"], int(saved) if saved is not None else None
        if confirmed is None:
            timer_status.text = "The Pico has not reported its timer yet."
        elif requested is None or requested == confirmed:
            timer_status.text = "Pico confirmed: %s" % fmt_timer(confirmed)
        elif not online:
            timer_status.text = ("Pico last reported %s. You saved %s; it will get it when it reconnects."
                                 % (fmt_timer(confirmed), fmt_timer(requested)))
        else:
            timer_status.text = ("Pico is using %s. You saved %s; waiting for the Pico to confirm."
                                 % (fmt_timer(confirmed), fmt_timer(requested)))

        # pop-up alerts when something changes while the page is open
        if seen["state"] is not None:
            if state == T.FAULT and seen["state"] != T.FAULT:
                ui.notify("FAULT: the seat could not be closed.", type="negative", close_button="Dismiss", timeout=0)
            if seen["online"] and not online:
                ui.notify("The Pico went offline.", type="warning", close_button="Dismiss", timeout=0)
            elif seen["online"] is False and online:
                ui.notify("The Pico is back online.", type="positive")
        seen["state"], seen["online"] = state, online

        # tables: only when something was written to the database
        if snap["rev"] != seen["rev"]:
            seen["rev"] = snap["rev"]
            reload_tables()

    reload_tables()
    refresh()
    ui.timer(1.0, refresh)


# ---------- start-up ----------
app.on_startup(bridge.start)
app.on_shutdown(bridge.stop)

if __name__ in {"__main__", "__mp_main__"}:
    if cfg.WEB_PASSWORD in ("change-me", "") or cfg.STORAGE_SECRET == "change-me-too":
        print("WARNING: set WEB_PASSWORD and STORAGE_SECRET in pi/config.py before using this for real.")
    # reload=False: with reload there would be two copies of the program, and two MQTT connections.
    ui.run(host="0.0.0.0", port=cfg.WEB_PORT, title="Toilet seat closer", favicon="🚽",
           reload=False, show=False, show_welcome_message=False, storage_secret=cfg.STORAGE_SECRET)
