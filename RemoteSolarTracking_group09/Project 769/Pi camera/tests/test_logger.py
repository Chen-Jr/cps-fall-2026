"""
Unit test for telemetry logger and configuration loading.
"""

import os
import shutil
import tempfile
import unittest

from solar_tracker.config import load_config
from solar_tracker.protocol import (
    SpectrumData,
    TelemetryData,
    TrackingMode
)
from solar_tracker.telemetry_logger import TelemetryLogger


class TestLoggerAndConfig(unittest.TestCase):
    def setUp(self):
        self.temp_dir = tempfile.mkdtemp()
        self.telem_csv = os.path.join(self.temp_dir, "test_telem.csv")
        self.spec_csv = os.path.join(self.temp_dir, "test_spec.csv")
        self.cfg = {
            "enabled": True,
            "csv_telemetry_enabled": True,
            "csv_telemetry_path": self.telem_csv,
            "csv_spectrum_enabled": True,
            "csv_spectrum_path": self.spec_csv
        }
        self.logger = TelemetryLogger(self.cfg)

    def tearDown(self):
        shutil.rmtree(self.temp_dir, ignore_errors=True)

    def test_telemetry_csv_logging(self):
        t = TelemetryData(
            timestamp_ms=1000,
            pan_deg=90.0,
            tilt_deg=45.0,
            sun_azimuth_deg=92.0,
            sun_elevation_deg=44.0,
            imu_pitch_deg=44.9,
            imu_roll_deg=0.1,
            panel_temp_c=23.5,
            ambient_lux=50000.0,
            battery_v=3.85,
            mode_id=TrackingMode.HYBRID,
            mode_name="HYBRID",
            error_flags=0,
            error_messages=[],
            panel_v=19.2,
            panel_ma=450.0,
            panel_mw=8640.0,
            status_bits=0x13,
            is_charging=True,
            is_power_valid=True,
            is_spectral_valid=True
        )

        self.logger.log_telemetry(t)
        self.assertTrue(os.path.exists(self.telem_csv))

        with open(self.telem_csv, "r", encoding="utf-8") as f:
            lines = f.readlines()

        self.assertEqual(len(lines), 2)  # Header + 1 row
        self.assertIn("timestamp_ms", lines[0])
        self.assertIn("HYBRID", lines[1])
        self.assertIn("90.00", lines[1])
        self.assertIn("19.200", lines[1])

    def test_spectrum_csv_logging(self):
        s = SpectrumData(
            channels={"F1_405nm": 100},
            raw_counts=[100] * 14,
            gain_index=2,
            is_saturated=False
        )
        self.logger.log_spectrum(s)
        self.assertTrue(os.path.exists(self.spec_csv))

        with open(self.spec_csv, "r", encoding="utf-8") as f:
            lines = f.readlines()

        self.assertEqual(len(lines), 2)
        self.assertIn("gain_index", lines[0])
        self.assertIn("100", lines[1])

    def test_default_config_loading(self):
        cfg = load_config("non_existent_file.yaml")
        self.assertEqual(cfg["ble"]["device_name"], "SolarTracker-MCU")
        self.assertEqual(cfg["ble"]["service_uuid"], "19b10000-e8f2-537e-4f6c-d104768a1214")


if __name__ == "__main__":
    unittest.main()
