"""SQLite storage. Each function opens its own short-lived connection, because MQTT
and web requests run on different threads and a connection can't be shared between them."""
import contextlib
import sqlite3
from datetime import datetime

import cfg

SCHEMA = """
CREATE TABLE IF NOT EXISTS state_events (
    id           INTEGER PRIMARY KEY AUTOINCREMENT,
    received_at  TEXT NOT NULL,
    pico_ts      TEXT,
    state        TEXT NOT NULL,
    prev_state   TEXT,
    reason       TEXT,
    seq          INTEGER
);
CREATE TABLE IF NOT EXISTS up_sessions (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    went_up_at    TEXT,
    went_down_at  TEXT NOT NULL,
    up_for_s      REAL NOT NULL,
    closed_by     TEXT
);
CREATE TABLE IF NOT EXISTS commands (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    sent_at       TEXT NOT NULL,
    cmd_id        TEXT NOT NULL,
    cmd           TEXT NOT NULL,
    seconds       INTEGER,
    source        TEXT DEFAULT 'web',
    confirmed_at  TEXT
);
CREATE TABLE IF NOT EXISTS system_logs (
    id           INTEGER PRIMARY KEY AUTOINCREMENT,
    received_at  TEXT NOT NULL,
    source       TEXT NOT NULL,
    level        TEXT NOT NULL,
    event        TEXT,
    message      TEXT,
    pico_ts      TEXT
);
CREATE TABLE IF NOT EXISTS settings (
    key         TEXT PRIMARY KEY,
    value       TEXT NOT NULL,
    updated_at  TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_commands_cmd_id ON commands(cmd_id);
CREATE INDEX IF NOT EXISTS idx_up_sessions_down ON up_sessions(went_down_at);
"""

TIME_FORMAT = "%Y-%m-%d %H:%M:%S"


def now_text():
    """The Pi's own clock as local time text, e.g. 2026-11-17 14:03:00."""
    return datetime.now().strftime(TIME_FORMAT)


@contextlib.contextmanager
def _conn():
    con = sqlite3.connect(cfg.DB_PATH, timeout=10)
    con.row_factory = sqlite3.Row
    try:
        yield con
        con.commit()
    except Exception:
        con.rollback()
        raise
    finally:
        con.close()


def _rows(sql, params=()):
    with _conn() as con:
        return [dict(r) for r in con.execute(sql, params).fetchall()]


# ---------- setup ----------
def init_db():
    """Create the tables if missing and give the settings their defaults."""
    with _conn() as con:
        con.execute("PRAGMA journal_mode=WAL")    # readers don't block the writer
        con.executescript(SCHEMA)
        con.execute("INSERT OR IGNORE INTO settings (key, value, updated_at) VALUES (?, ?, ?)",
                    ("auto_close_s", str(cfg.DEFAULT_AUTO_CLOSE_S), now_text()))


# ---------- writing ----------
def add_state_event(msg, received_at):
    """Store one seat/state message (a dict). Returns the new row id."""
    with _conn() as con:
        cur = con.execute(
            "INSERT INTO state_events (received_at, pico_ts, state, prev_state, reason, seq)"
            " VALUES (?, ?, ?, ?, ?, ?)",
            (received_at, msg.get("ts"), msg["state"], msg.get("prev"),
             msg.get("reason"), msg.get("seq")))
        return cur.lastrowid


def add_up_session(went_up_at, went_down_at, up_for_s, closed_by):
    with _conn() as con:
        con.execute(
            "INSERT INTO up_sessions (went_up_at, went_down_at, up_for_s, closed_by)"
            " VALUES (?, ?, ?, ?)",
            (went_up_at, went_down_at, up_for_s, closed_by))


def add_log(source, level, event, message, pico_ts=None, received_at=None):
    with _conn() as con:
        con.execute(
            "INSERT INTO system_logs (received_at, source, level, event, message, pico_ts)"
            " VALUES (?, ?, ?, ?, ?, ?)",
            (received_at or now_text(), source, level, event, message, pico_ts))


def add_command(cmd_id, cmd, seconds=None, source="web"):
    with _conn() as con:
        con.execute(
            "INSERT INTO commands (sent_at, cmd_id, cmd, seconds, source) VALUES (?, ?, ?, ?, ?)",
            (now_text(), cmd_id, cmd, seconds, source))


def delete_command(cmd_id):
    """Undo add_command() when the message could not be sent."""
    with _conn() as con:
        con.execute("DELETE FROM commands WHERE cmd_id = ?", (cmd_id,))


def confirm_command(cmd_id, confirmed_at=None):
    """The Pico answered a command: remember when (first answer wins)."""
    with _conn() as con:
        con.execute("UPDATE commands SET confirmed_at = ? WHERE cmd_id = ? AND confirmed_at IS NULL",
                    (confirmed_at or now_text(), cmd_id))


def set_setting(key, value):
    with _conn() as con:
        con.execute(
            "INSERT INTO settings (key, value, updated_at) VALUES (?, ?, ?)"
            " ON CONFLICT(key) DO UPDATE SET value = excluded.value, updated_at = excluded.updated_at",
            (key, str(value), now_text()))


# ---------- reading ----------
def get_setting(key, default=None):
    rows = _rows("SELECT value FROM settings WHERE key = ?", (key,))
    return rows[0]["value"] if rows else default


def get_recent_state_events(limit=50):
    return _rows("SELECT * FROM state_events ORDER BY id DESC LIMIT ?", (limit,))


def get_recent_up_sessions(limit=50):
    return _rows("SELECT * FROM up_sessions ORDER BY id DESC LIMIT ?", (limit,))


def get_recent_logs(limit=100):
    return _rows("SELECT * FROM system_logs ORDER BY id DESC LIMIT ?", (limit,))


def get_recent_commands(limit=50):
    return _rows("SELECT * FROM commands ORDER BY id DESC LIMIT ?", (limit,))


def get_last_state_event():
    rows = _rows("SELECT * FROM state_events ORDER BY id DESC LIMIT 1")
    return rows[0] if rows else None


def get_last_status_event():
    """The newest pico_online / pico_offline log row (used to skip repeats)."""
    rows = _rows("SELECT * FROM system_logs WHERE source = 'pi' AND event IN"
                 " ('pico_online', 'pico_offline') ORDER BY id DESC LIMIT 1")
    return rows[0] if rows else None


def get_stats():
    """Simple numbers for the page: times the seat was left up, and for how long."""
    today = datetime.now().strftime("%Y-%m-%d")
    out = {}
    with _conn() as con:
        r = con.execute("SELECT COUNT(*) n, AVG(up_for_s) avg, MAX(up_for_s) mx FROM up_sessions"
                        " WHERE went_down_at >= ?", (today,)).fetchone()
        out["today_count"], out["today_avg_s"], out["today_max_s"] = r["n"], r["avg"], r["mx"]
        r = con.execute("SELECT COUNT(*) n, AVG(up_for_s) avg FROM up_sessions").fetchone()
        out["total_count"], out["total_avg_s"] = r["n"], r["avg"]
        r = con.execute("SELECT COUNT(*) n FROM up_sessions WHERE closed_by = 'auto'").fetchone()
        out["auto_count"] = r["n"]
        r = con.execute("SELECT COUNT(*) n FROM state_events WHERE state = 'FAULT' AND received_at >= ?",
                        (today,)).fetchone()
        out["faults_today"] = r["n"]
    return out
