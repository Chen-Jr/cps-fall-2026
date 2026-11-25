"""Pi side of MQTT: stores the Pico's messages in SQLite, keeps `live` current for the
web page and sends commands to the Pico. Handlers run on MqttService's background thread."""
import functools
import json
import os
import sys
import threading
import uuid
from collections import deque
from datetime import datetime, timedelta

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "shared"))
from mqtt_service import MqttService   # noqa: E402
import seat_topics as T                # noqa: E402

import cfg                             # noqa: E402
import db                              # noqa: E402

CLIENT_ID = "seat-pi"

# What the web page reads. `rev` goes up whenever the database changed, so
# the page only reloads its tables when it has to.
live = {
    "state": "UNKNOWN",     # DOWN / UP / CLOSING / FAULT, or UNKNOWN before the first message
    "since": None,          # Pi-clock text of the last change of `state`
    "reason": None,         # why it changed (sensor / auto / manual / ...)
    "online": False,        # is the Pico connected to the broker?
    "pico_timer_s": None,   # auto-close timer the Pico confirmed (seat/config); 0 = off
    "last_message": None,   # when the last Pico message arrived
    "rev": 0,
}

# Recent message keys remembered for skipping repeats (a full outbox replay plus QoS 1 duplicates).
RECENT_KEYS = 100
# Settings row with the (boot, seq) of the last stored seat/state, so the retained copy is skipped after a restart.
LAST_STATE_SETTING = "last_state_key"

_lock = threading.Lock()
_mqtt = None
_recent_states = deque(maxlen=RECENT_KEYS)   # keys of recent seat/state messages (see _message_key)
_recent_logs = deque(maxlen=RECENT_KEYS)     # keys of recent seat/log messages
_live_pos = None                  # (boot, seq) of the message live["state"] came from
_last_status = None               # "online" / "offline", to log only real changes
_timer_fixed_from = None          # the Pico timer we last sent a correcting set_timer for


# ---------- helpers ----------
def _bump():
    with _lock:
        live["rev"] += 1


def _opt_str(value):
    return value if isinstance(value, str) else None


def _opt_int(value):
    return value if isinstance(value, int) and not isinstance(value, bool) else None


def _number(value):
    return value if isinstance(value, (int, float)) and not isinstance(value, bool) else None


def _opt_id(value):
    """The Pico's boot id: a number or text, never a bool."""
    return value if _opt_int(value) is not None or isinstance(value, str) else None


def _message_key(data, fallback):
    """Key for skipping repeats: (boot, seq) is unique per Pico message; else `fallback` (content-based)."""
    boot, seq = _opt_id(data.get("boot")), _opt_int(data.get("seq"))
    if boot is not None and seq is not None:
        return ("boot", boot, seq)
    return fallback


def _event_time(received, data):
    """When the event happened (Pi clock): arrival time minus `queued_ms` for replayed messages."""
    queued_ms = _number(data.get("queued_ms"))
    if queued_ms is None or queued_ms <= 0:
        return received
    happened = datetime.strptime(received, db.TIME_FORMAT) - timedelta(milliseconds=queued_ms)
    return happened.strftime(db.TIME_FORMAT)


def _is_newer_state(boot, seq, is_queued):
    """Should this seat/state replace the live state? Same boot: higher seq wins.
    A different boot wins only if sent live (replays can't pull the page backwards)."""
    if boot is None or seq is None or _live_pos is None:
        return True
    live_boot, live_seq = _live_pos
    if boot == live_boot:
        return seq > live_seq
    return not is_queued


def _pi_log(level, event, message):
    try:
        db.add_log("pi", level, event, message)
    except Exception as e:                       # the database must not take the bridge down
        print("Could not write a log row:", repr(e))


def _bad(topic, data, why=""):
    preview = repr(data)
    if len(preview) > 200:
        preview = preview[:200] + "..."
    _pi_log(T.WARN, "bad_message", ("Unusable message on %s%s: %s" % (topic, why, preview)))
    _bump()


def _safe(handler):
    """Make sure no exception escapes a message handler."""
    @functools.wraps(handler)
    def wrapper(topic, data):
        try:
            handler(topic, data)
        except Exception as e:
            print("mqtt_bridge: error in %s: %r" % (handler.__name__, e))
            _pi_log(T.ERROR, "bridge_error", "%s failed: %r" % (handler.__name__, e))
            _bump()
    return wrapper


# ---------- incoming messages ----------
@_safe
def on_state(topic, data):
    global _live_pos
    if not isinstance(data, dict) or data.get("state") not in T.STATES:
        _bad(topic, data)
        return
    msg = {
        "state": data["state"], "prev": _opt_str(data.get("prev")),
        "reason": _opt_str(data.get("reason")), "ts": _opt_str(data.get("ts")),
        "seq": _opt_int(data.get("seq")),
    }
    boot = _opt_id(data.get("boot"))
    key = _message_key(data, (msg["seq"], msg["state"], msg["prev"], msg["reason"], msg["ts"]))
    with _lock:
        if key in _recent_states:                # QoS 1 repeat, or the retained copy after a restart
            return
    received = db.now_text()
    happened = _event_time(received, data)
    db.add_state_event(msg, happened)
    up_for_s = _number(data.get("up_for_s"))
    if msg["state"] == T.DOWN and up_for_s is not None and up_for_s >= 0:
        went_up = datetime.strptime(happened, db.TIME_FORMAT) - timedelta(seconds=up_for_s)
        db.add_up_session(went_up.strftime(db.TIME_FORMAT), happened, up_for_s, msg["reason"])
    position = (boot, msg["seq"]) if boot is not None and msg["seq"] is not None else None
    if position:
        db.set_setting(LAST_STATE_SETTING, json.dumps(position))
    with _lock:
        _recent_states.append(key)
        if _is_newer_state(boot, msg["seq"], _number(data.get("queued_ms")) is not None):
            _live_pos = position
            if msg["state"] != live["state"] or live["since"] is None:
                live["since"] = happened         # a reconnect repeating the same state isn't a change
            live["state"] = msg["state"]
            live["reason"] = msg["reason"]
        live["last_message"] = received
        live["rev"] += 1


@_safe
def on_log(topic, data):
    if not isinstance(data, dict):
        _bad(topic, data)
        return
    level = data.get("level")
    level = level if level in (T.INFO, T.WARN, T.ERROR) else T.INFO
    event = _opt_str(data.get("event"))
    text = _opt_str(data.get("msg"))
    ts = _opt_str(data.get("ts"))
    seq = _opt_int(data.get("seq"))
    key = _message_key(data, (seq, event, ts, text))
    with _lock:
        if seq is not None and key in _recent_logs:         # QoS 1 repeat
            return
        _recent_logs.append(key)
    received = db.now_text()
    happened = _event_time(received, data)
    db.add_log("pico", level, event, text, ts, happened)
    cmd_id = _opt_str(data.get("cmd_id"))
    if cmd_id:
        db.confirm_command(cmd_id, happened)
    with _lock:
        live["last_message"] = received
        live["rev"] += 1


@_safe
def on_status(topic, data):
    global _last_status, _timer_fixed_from
    text = data.strip() if isinstance(data, str) else str(data)
    if text == T.ONLINE:
        status = "online"
    elif text.startswith("offline"):
        status = "offline"
    else:
        _bad(topic, data, " (expected online or offline:...)")
        return
    with _lock:
        changed = status != _last_status
        _last_status = status
        if changed and status == "online":
            _timer_fixed_from = None             # a new connection may correct the timer once more
        live["online"] = status == "online"
        live["rev"] += 1
    if changed:       # the retained copy after an app restart isn't news
        if status == "online":
            _pi_log(T.INFO, "pico_online", "Pico is online")
        else:
            _pi_log(T.WARN, "pico_offline", "Pico is offline (%s)" % text)


@_safe
def on_config(topic, data):
    seconds = data.get("auto_close_s") if isinstance(data, dict) else None
    if not T.valid_timer(seconds):
        _bad(topic, data)
        return
    with _lock:
        live["pico_timer_s"] = seconds
        live["rev"] += 1
    _sync_timer(seconds)


def _sync_timer(pico_seconds):
    """The saved timer is the truth: if the online Pico reports another, send it once
    (again only after a reconnect or a new value, so it can't loop)."""
    global _timer_fixed_from
    saved = int(db.get_setting("auto_close_s", cfg.DEFAULT_AUTO_CLOSE_S))
    with _lock:
        if pico_seconds == saved or not T.valid_timer(saved):
            _timer_fixed_from = None
            return
        if not live["online"] or pico_seconds == _timer_fixed_from:
            return
    if _send(T.CMD_SET_TIMER, saved, source="pi") is None:
        return      # not connected: the broker hands us the retained seat/config again on reconnect
    with _lock:
        _timer_fixed_from = pico_seconds
    _pi_log(T.INFO, "timer_sync", "Pico reported a %s timer but %s is saved; sent set_timer %d s"
            % (_timer_text(pico_seconds), _timer_text(saved), saved))
    _bump()


def _timer_text(seconds):
    return "off" if seconds == 0 else "%d s" % seconds


def _on_connected():
    _pi_log(T.INFO, "bridge_connected", "Connected to MQTT broker %s:%s" % (cfg.MQTT_HOST, cfg.MQTT_PORT))
    _bump()


# ---------- start / stop ----------
def _load_from_db():
    """Pick up where we left off, so the page is right straight after a restart."""
    global _live_pos, _last_status
    last = db.get_last_state_event()
    if last:
        # Content key, for a retained message without a boot id.
        _recent_states.append((last["seq"], last["state"], last["prev_state"], last["reason"], last["pico_ts"]))
        live.update(state=last["state"], since=last["received_at"], reason=last["reason"])
    saved_key = db.get_setting(LAST_STATE_SETTING)
    if saved_key:
        boot, seq = json.loads(saved_key)
        _recent_states.append(("boot", boot, seq))
        _live_pos = (boot, seq)
    status = db.get_last_status_event()
    if status:
        _last_status = "online" if status["event"] == "pico_online" else "offline"


def start(host=None, port=None):
    """Open the database, then connect to the broker in a background thread."""
    global _mqtt
    if _mqtt is not None:
        return
    host = host or cfg.MQTT_HOST
    port = port or cfg.MQTT_PORT
    db.init_db()
    _load_from_db()
    _mqtt = MqttService(CLIENT_ID, host, port, user=cfg.MQTT_USER, password=cfg.MQTT_PASSWORD)
    _mqtt.subscribe(T.STATE, on_state)
    _mqtt.subscribe(T.LOG, on_log)
    _mqtt.subscribe(T.STATUS, on_status)
    _mqtt.subscribe(T.CONFIG, on_config)
    _mqtt.on_connected(_on_connected)
    _mqtt.start_background()


def stop():
    global _mqtt
    if _mqtt is not None:
        _mqtt.close()
        _mqtt = None


def broker_connected():
    return _mqtt is not None and _mqtt.is_connected


def snapshot():
    """A copy of `live` plus the broker connection state."""
    with _lock:
        data = dict(live)
    data["broker"] = broker_connected()
    return data


# ---------- commands to the Pico ----------
def _send(cmd, seconds=None, source="web"):
    """Save the command, then publish it. Returns the command id, or None. source: "web" or "pi"."""
    if not broker_connected():
        return None
    cmd_id = uuid.uuid4().hex[:8]
    payload = {"cmd": cmd, "id": cmd_id}
    if seconds is not None:
        payload["seconds"] = seconds
    db.add_command(cmd_id, cmd, seconds, source)      # first, so the Pico's reply can always find its row
    if not _mqtt.publish(T.CMD, payload, retain=False):    # never retained: it would fire again later
        db.delete_command(cmd_id)
        return None
    _bump()
    return cmd_id


def send_close():
    """Ask the Pico to close the seat. Returns the command id, or None if not sent."""
    return _send(T.CMD_CLOSE)


def send_set_timer(seconds):
    """Set the auto-close timer (0 = off, else 5-600 s). Returns the command id or None; saved only if sent."""
    if not T.valid_timer(seconds):
        raise ValueError("timer must be 0 or %d-%d seconds" % (T.TIMER_MIN_S, T.TIMER_MAX_S))
    # Saved before publishing: the Pico's reply can reach _sync_timer before this returns.
    previous = db.get_setting("auto_close_s")
    db.set_setting("auto_close_s", seconds)
    cmd_id = _send(T.CMD_SET_TIMER, seconds)
    if cmd_id is None and previous is not None:
        db.set_setting("auto_close_s", previous)
    return cmd_id
