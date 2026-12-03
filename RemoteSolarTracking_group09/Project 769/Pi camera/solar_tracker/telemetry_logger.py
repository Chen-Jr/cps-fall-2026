"""
CSV and JSON Telemetry Logger for Solar Tracker Pi Gateway.
Records continuous tracking data, solar generation metrics, and spectral snapshots.
"""

import csv
import datetime
import logging
import os
import threading
import time
from typing import List, Optional

from .config import config
from .protocol import SpectrumData, TelemetryData

logger = logging.getLogger(__name__)


class TelemetryLogger:
    TELEMETRY_HEADER = [
        "received_at",
        "timestamp_ms",
        "mode_id",
        "mode_name",
        "pan_deg",
        "tilt_deg",
        "sun_azimuth_deg",
        "sun_elevation_deg",
        "imu_pitch_deg",
        "imu_roll_deg",
        "panel_temp_c",
        "ambient_lux",
        "battery_v",
        "panel_v",
        "panel_ma",
        "panel_mw",
        "is_charging",
        "is_power_valid",
        "is_spectral_valid",
        "is_ml_valid",
        "ml_class_id",
        "ml_class_name",
        "ml_confidence",
        "ml_artificial_light",
        "ml_indoor",
        "ml_no_light",
        "ml_overcast",
        "ml_sun",
        "error_flags",
        "error_messages",
    ]

    SPECTRUM_HEADER = [
        "received_at",
        "gain_index",
        "is_saturated",
        "flicker_hz",
        "F1_405nm", "F2_425nm", "F3_475nm", "F4_515nm", "F5_550nm", "F6_640nm",
        "F7_690nm", "F8_745nm", "FZ_450nm", "FY_555nm", "FXL_600nm", "NIR_855nm",
        "CLEAR_A", "CLEAR_B",
    ]

    def __init__(self, cfg: Optional[dict] = None):
        log_cfg = cfg or config["logging"]
        base_dir = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        self.enabled = bool(log_cfg.get("enabled", True))
        self.csv_telem_enabled = bool(log_cfg.get("csv_telemetry_enabled", True))
        telem_rel = log_cfg.get("csv_telemetry_path", "logs/telemetry.csv")
        self.csv_telem_path = telem_rel if os.path.isabs(telem_rel) else os.path.join(base_dir, telem_rel)
        self.csv_spec_enabled = bool(log_cfg.get("csv_spectrum_enabled", True))
        spec_rel = log_cfg.get("csv_spectrum_path", "logs/spectrum.csv")
        self.csv_spec_path = spec_rel if os.path.isabs(spec_rel) else os.path.join(base_dir, spec_rel)

        # Rolling 1-day (24h) limit + 6h grace buffer (30h max age before auto-pruning old rows)
        self.retention_hours = float(log_cfg.get("retention_hours", 24.0))
        self.grace_buffer_hours = float(log_cfg.get("grace_buffer_hours", 6.0))
        self.prune_check_interval_sec = float(log_cfg.get("prune_check_interval_sec", 300.0))

        self._lock = threading.Lock()
        self._last_telem_prune_check = 0.0
        self._last_spec_prune_check = 0.0
        self._telem_download_trim_at: float = 0.0
        self._spec_download_trim_at: float = 0.0

        self._init_files()
        self._maybe_prune_csv(self.csv_telem_path, self.TELEMETRY_HEADER, force_to_retention=False)
        self._maybe_prune_csv(self.csv_spec_path, self.SPECTRUM_HEADER, force_to_retention=False)

    def mark_downloaded(self, kind: str = "telemetry", delay_sec: float = 15.0):
        """
        Called when a user downloads the Pi CSV via HTTP.
        Leaves the file untouched while streaming the response, then trims any >24h grace-buffer rows.
        """
        due = time.monotonic() + max(2.0, delay_sec)
        if kind == "spectrum":
            self._spec_download_trim_at = due
        else:
            self._telem_download_trim_at = due

    def _maybe_prune_csv(self, path: str, header: List[str], force_to_retention: bool = False):
        """
        Enforces 1-day (retention_hours=24h) + 6h buffer (max_age=30h):
          - Keeps up to 30h of history if not downloaded yet.
          - Once oldest row exceeds 30h (or after a download completes), atomically removes
            rows older than 24h so the newest 1 day of data remains intact.
        """
        if self.retention_hours <= 0 or not os.path.exists(path):
            return

        now_dt = datetime.datetime.now()
        keep_cutoff_iso = (now_dt - datetime.timedelta(hours=self.retention_hours)).strftime("%Y-%m-%dT%H:%M:%S")
        max_cutoff_iso = (
            now_dt - datetime.timedelta(hours=(self.retention_hours + max(0.0, self.grace_buffer_hours)))
        ).strftime("%Y-%m-%dT%H:%M:%S")
        trigger_iso = keep_cutoff_iso if force_to_retention else max_cutoff_iso

        with self._lock:
            try:
                # O(1) check on the oldest data row (line 2) before scanning the whole file
                oldest_ts = None
                with open(path, "r", encoding="utf-8", errors="ignore") as f:
                    _ = f.readline()  # skip CSV header
                    for _ in range(5):
                        line = f.readline()
                        if not line:
                            break
                        if len(line) >= 19 and line[:4].isdigit() and line[4] == "-":
                            oldest_ts = line[:19]
                            break

                if oldest_ts is None or oldest_ts >= trigger_iso:
                    return

                tmp_path = f"{path}.tmp"
                kept = 0
                removed = 0
                with open(path, "r", encoding="utf-8", errors="ignore") as src, open(
                    tmp_path, "w", newline="", encoding="utf-8"
                ) as dst:
                    dst.write(",".join(header) + "\n")
                    first = True
                    for line in src:
                        if first and line.startswith("received_at,"):
                            first = False
                            continue
                        first = False
                        if len(line) >= 19 and line[:4].isdigit() and line[4] == "-":
                            if line[:19] >= keep_cutoff_iso:
                                dst.write(line)
                                kept += 1
                            else:
                                removed += 1

                os.replace(tmp_path, path)
                logger.info(
                    f"Auto-pruned {os.path.basename(path)}: removed {removed} expired rows "
                    f"(>{self.retention_hours:.0f}h), kept {kept} rows."
                )
            except Exception as e:
                logger.warning(f"CSV auto-prune skipped for {path}: {e}")

    def set_enabled(self, enabled: bool):
        self.enabled = bool(enabled)
        if self.enabled:
            self._init_files()
        logger.info(f"Telemetry CSV logging {'ENABLED' if self.enabled else 'DISABLED'}")

    def _init_files(self):
        if not self.enabled:
            return

        for path, header in [
            (self.csv_telem_path, self.TELEMETRY_HEADER),
            (self.csv_spec_path, self.SPECTRUM_HEADER),
        ]:
            os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
            if not os.path.exists(path):
                try:
                    with open(path, "w", newline="", encoding="utf-8") as f:
                        writer = csv.writer(f)
                        writer.writerow(header)
                except Exception as e:
                    logger.error(f"Failed to initialize CSV log {path}: {e}")

    def log_telemetry(self, t: TelemetryData):
        if not self.enabled or not self.csv_telem_enabled:
            return

        row = [
            t.received_at,
            t.timestamp_ms,
            t.mode_id,
            t.mode_name,
            f"{t.pan_deg:.2f}",
            f"{t.tilt_deg:.2f}",
            f"{t.sun_azimuth_deg:.2f}",
            f"{t.sun_elevation_deg:.2f}",
            f"{t.imu_pitch_deg:.2f}",
            f"{t.imu_roll_deg:.2f}",
            f"{t.panel_temp_c:.2f}",
            f"{t.ambient_lux:.1f}",
            f"{t.battery_v:.3f}",
            f"{t.panel_v:.3f}",
            f"{t.panel_ma:.2f}",
            f"{t.panel_mw:.2f}",
            int(t.is_charging),
            int(t.is_power_valid),
            int(t.is_spectral_valid),
            int(t.is_ml_valid),
            t.ml_class_id,
            t.ml_class_name,
            f"{t.ml_confidence:.4f}",
            f"{t.ml_artificial_light:.4f}",
            f"{t.ml_indoor:.4f}",
            f"{t.ml_no_light:.4f}",
            f"{t.ml_overcast:.4f}",
            f"{t.ml_sun:.4f}",
            f"0x{t.error_flags:03X}",
            ";".join(t.error_messages),
        ]

        try:
            with self._lock:
                with open(self.csv_telem_path, "a", newline="", encoding="utf-8") as f:
                    writer = csv.writer(f)
                    writer.writerow(row)
        except Exception as e:
            logger.error(f"Error logging telemetry to {self.csv_telem_path}: {e}")

        now_mono = time.monotonic()
        if self._telem_download_trim_at > 0.0 and now_mono >= self._telem_download_trim_at:
            self._telem_download_trim_at = 0.0
            self._last_telem_prune_check = now_mono
            self._maybe_prune_csv(self.csv_telem_path, self.TELEMETRY_HEADER, force_to_retention=True)
        elif now_mono - self._last_telem_prune_check >= self.prune_check_interval_sec:
            self._last_telem_prune_check = now_mono
            self._maybe_prune_csv(self.csv_telem_path, self.TELEMETRY_HEADER, force_to_retention=False)

    def log_spectrum(self, s: SpectrumData):
        if not self.enabled or not self.csv_spec_enabled:
            return

        row = [
            s.received_at,
            s.gain_index,
            int(s.is_saturated),
            s.flicker_hz,
            *s.raw_counts,
        ]

        try:
            with self._lock:
                with open(self.csv_spec_path, "a", newline="", encoding="utf-8") as f:
                    writer = csv.writer(f)
                    writer.writerow(row)
        except Exception as e:
            logger.error(f"Error logging spectrum to {self.csv_spec_path}: {e}")

        now_mono = time.monotonic()
        if self._spec_download_trim_at > 0.0 and now_mono >= self._spec_download_trim_at:
            self._spec_download_trim_at = 0.0
            self._last_spec_prune_check = now_mono
            self._maybe_prune_csv(self.csv_spec_path, self.SPECTRUM_HEADER, force_to_retention=True)
        elif now_mono - self._last_spec_prune_check >= self.prune_check_interval_sec:
            self._last_spec_prune_check = now_mono
            self._maybe_prune_csv(self.csv_spec_path, self.SPECTRUM_HEADER, force_to_retention=False)


# Global logger instance
telemetry_logger = TelemetryLogger()
