import os
import logging

logger = logging.getLogger(__name__)

try:
    import yaml
    HAS_YAML = True
except ImportError:
    HAS_YAML = False
    logger.warning("yaml not found. Using default internal configuration.")


def _deep_update(target: dict, src: dict) -> dict:
    for k, v in src.items():
        if isinstance(v, dict) and isinstance(target.get(k), dict):
            _deep_update(target[k], v)
        else:
            target[k] = v
    return target


def get_default_config() -> dict:
    return {
        "camera": {
            "enabled": True,
            "model": "auto",
            "stream": {
                "width": 1280,
                "height": 720,
                "fps": 30,
                "fallback_width": 640,
                "fallback_height": 480,
                "cpu_threshold": 85,
            },
            "still": {
                "resolutions": {
                    "2k": [2592, 1944],
                    "4k": [4608, 2592],
                },
                "format": "jpeg",
                "quality": 95,
            },
        },
        "ble": {
            "device_name": "SolarTracker-MCU",
            "service_uuid": "19b10000-e8f2-537e-4f6c-d104768a1214",
            "char_telemetry_uuid": "19b10001-e8f2-537e-4f6c-d104768a1214",
            "char_control_uuid": "19b10002-e8f2-537e-4f6c-d104768a1214",
            "char_timesync_uuid": "19b10003-e8f2-537e-4f6c-d104768a1214",
            "char_spectrum_uuid": "19b10004-e8f2-537e-4f6c-d104768a1214",
            "scan_timeout": 10.0,
            "reconnect_interval": 5.0,
            "auto_sync_rtc": True,
            "rtc_sync_interval_sec": 3600,
        },
        "logging": {
            "enabled": True,
            "log_level": "INFO",
            "csv_telemetry_enabled": True,
            "csv_telemetry_path": "logs/telemetry.csv",
            "csv_spectrum_enabled": True,
            "csv_spectrum_path": "logs/spectrum.csv",
            "retention_hours": 24.0,
            "grace_buffer_hours": 6.0,
            "prune_check_interval_sec": 300.0,
        },
        "signaling": {
            "host": "0.0.0.0",
            "port": 8080,
        },
        "ice": {
            "stun_servers": [
                "stun:stun.l.google.com:19302",
                "stun:stun1.l.google.com:19302",
            ],
            "turn_servers": [],
        },
    }


def load_config(config_path: str = "config.yaml") -> dict:
    defaults = get_default_config()

    candidate_paths = [
        config_path,
        os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "config.yaml"),
    ]

    found_path = None
    for p in candidate_paths:
        if os.path.exists(p):
            found_path = p
            break

    if not found_path or not HAS_YAML:
        return defaults

    try:
        with open(found_path, "r", encoding="utf-8") as f:
            cfg = yaml.safe_load(f)
            if isinstance(cfg, dict):
                _deep_update(defaults, cfg)
        return defaults
    except Exception as e:
        logger.warning(f"Error loading {found_path}: {e}. Falling back to default configuration.")
        return defaults


# Global config instance loaded at startup
config = load_config()
