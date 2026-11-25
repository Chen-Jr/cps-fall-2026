"""Loads settings from config.py next to this file, with defaults for anything missing."""
import importlib.util
import os

HERE = os.path.dirname(os.path.abspath(__file__))


def _load():
    path = os.path.join(HERE, "config.py")
    if not os.path.exists(path):
        raise SystemExit("No config.py found in " + HERE)
    spec = importlib.util.spec_from_file_location("seat_config", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


_cfg = _load()


def get(name, default=None):
    """Read a setting, falling back to a default if config.py lacks it."""
    return getattr(_cfg, name, default)


MQTT_HOST = get("MQTT_HOST", "127.0.0.1")
MQTT_PORT = int(get("MQTT_PORT", 1883))
MQTT_USER = get("MQTT_USER")          # optional: only if Mosquitto uses a password file
MQTT_PASSWORD = get("MQTT_PASSWORD")

_db = get("DB_PATH", "seat.db")
# A relative path means "next to this file", whatever folder the app starts from.
DB_PATH = _db if os.path.isabs(_db) else os.path.join(HERE, _db)

WEB_PORT = int(get("WEB_PORT", 8080))
WEB_PASSWORD = get("WEB_PASSWORD", "change-me")
STORAGE_SECRET = get("STORAGE_SECRET", "change-me-too")
DEFAULT_AUTO_CLOSE_S = int(get("DEFAULT_AUTO_CLOSE_S", 30))
