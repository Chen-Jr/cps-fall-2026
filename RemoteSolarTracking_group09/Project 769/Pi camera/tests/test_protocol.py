"""
Unit tests for solar_tracker protocol packing, unpacking, and command generation.
"""

import datetime
import struct
import unittest

from solar_tracker.protocol import (
    CommandId,
    ErrorFlags,
    StatusBits,
    TrackingMode,
    decode_spectrum_packet,
    decode_telemetry_packet,
    encode_command,
    encode_timesync_payload,
    TELEMETRY_REV1_SIZE,
    TELEMETRY_REV2_SIZE,
    SPECTRUM_SIZE
)


class TestProtocol(unittest.TestCase):
    def test_rev2_telemetry_packing_and_unpacking(self):
        # Pack synthetic Rev 2 struct: <I9fBIf3fB
        ts_ms = 123456
        pan = 120.5
        tilt = 45.2
        sun_az = 121.0
        sun_el = 45.0
        imu_p = 45.1
        imu_r = 0.5
        temp = 24.8
        lux = 65000.0
        batt = 3.92
        mode_id = 3  # HYBRID
        err_flags = ErrorFlags.ERR_RTC_LOST_POWER  # 0x04
        panel_v = 19.8
        panel_ma = 480.0
        panel_mw = 9504.0
        status_bits = StatusBits.POWER_VALID | StatusBits.CHARGING | StatusBits.SPECTRAL_VALID  # 0x13

        packet = struct.pack(
            "<I9fBI3fB",
            ts_ms, pan, tilt, sun_az, sun_el,
            imu_p, imu_r, temp, lux, batt,
            mode_id, err_flags,
            panel_v, panel_ma, panel_mw, status_bits
        )

        self.assertEqual(len(packet), TELEMETRY_REV2_SIZE)
        self.assertEqual(len(packet), 58)

        data = decode_telemetry_packet(packet)
        self.assertIsNotNone(data)
        self.assertEqual(data.timestamp_ms, ts_ms)
        self.assertAlmostEqual(data.pan_deg, pan, places=1)
        self.assertAlmostEqual(data.tilt_deg, tilt, places=1)
        self.assertAlmostEqual(data.sun_azimuth_deg, sun_az, places=1)
        self.assertAlmostEqual(data.sun_elevation_deg, sun_el, places=1)
        self.assertAlmostEqual(data.panel_temp_c, temp, places=1)
        self.assertAlmostEqual(data.ambient_lux, lux, places=0)
        self.assertAlmostEqual(data.battery_v, batt, places=2)
        self.assertEqual(data.mode_id, 3)
        self.assertEqual(data.mode_name, "HYBRID")
        self.assertEqual(data.error_flags, 0x04)
        self.assertIn("RTC Lost Power", data.error_messages)
        self.assertAlmostEqual(data.panel_v, panel_v, places=1)
        self.assertAlmostEqual(data.panel_ma, panel_ma, places=1)
        self.assertAlmostEqual(data.panel_mw, panel_mw, places=0)
        self.assertTrue(data.is_charging)
        self.assertTrue(data.is_power_valid)
        self.assertTrue(data.is_spectral_valid)
        self.assertFalse(data.is_battery_low)

    def test_rev1_telemetry_backward_compatibility(self):
        # 45 bytes Rev 1 packet
        packet = struct.pack(
            "<I9fBI",
            50000, 90.0, 30.0, 90.0, 30.0, 30.0, 0.0, 22.0, 50000.0, 4.0,
            2, 0
        )
        self.assertEqual(len(packet), TELEMETRY_REV1_SIZE)
        self.assertEqual(len(packet), 45)

        data = decode_telemetry_packet(packet)
        self.assertIsNotNone(data)
        self.assertEqual(data.mode_name, "ASTRONOMICAL")
        self.assertEqual(data.error_flags, 0)
        self.assertEqual(data.error_messages, [])

    def test_spectrum_decoding(self):
        # 14 channels uint16 + uint8 gain + uint8 flags = 30 bytes
        raw_counts = [100 * (i + 1) for i in range(14)]
        gain_idx = 4
        flags = 0x01  # saturated

        packet = struct.pack("<14HBB", *raw_counts, gain_idx, flags)
        self.assertEqual(len(packet), SPECTRUM_SIZE)
        self.assertEqual(len(packet), 30)

        spec = decode_spectrum_packet(packet)
        self.assertIsNotNone(spec)
        self.assertEqual(spec.gain_index, 4)
        self.assertTrue(spec.is_saturated)
        self.assertEqual(spec.raw_counts, raw_counts)
        self.assertEqual(spec.channels["F1_405nm"], 100)
        self.assertEqual(spec.channels["NIR_855nm"], 1200)

    def test_command_encoding(self):
        # CMD 0x01: Mode
        cmd_mode = encode_command(CommandId.CMD_SET_MODE, TrackingMode.MANUAL)
        self.assertEqual(cmd_mode, bytes([0x01, 0x06]))

        # CMD 0x02: Manual angles
        cmd_angles = encode_command(CommandId.CMD_MANUAL_ANGLES, 135.5, 60.0)
        self.assertEqual(cmd_angles[0], 0x02)
        pan, tilt = struct.unpack("<ff", cmd_angles[1:9])
        self.assertAlmostEqual(pan, 135.5, places=1)
        self.assertAlmostEqual(tilt, 60.0, places=1)

        # CMD 0x03: Calibrate IMU
        self.assertEqual(encode_command(CommandId.CMD_CALIBRATE_IMU), bytes([0x03]))

        # CMD 0x04: Optical trim
        self.assertEqual(encode_command(CommandId.CMD_TOGGLE_OPTICAL, True), bytes([0x04, 0x01]))
        self.assertEqual(encode_command(CommandId.CMD_TOGGLE_OPTICAL, False), bytes([0x04, 0x00]))

        # CMD 0x05: Thermal derate
        self.assertEqual(encode_command(CommandId.CMD_TOGGLE_THERMAL, True), bytes([0x05, 0x01]))

        # CMD 0x06: I2C recovery
        self.assertEqual(encode_command(CommandId.CMD_RECOVER_I2C), bytes([0x06]))

    def test_timesync_encoding(self):
        dt = datetime.datetime(2026, 10, 31, 14, 30, 45)
        payload = encode_timesync_payload(dt)
        self.assertEqual(len(payload), 7)
        year = (payload[0] << 8) | payload[1]
        self.assertEqual(year, 2026)
        self.assertEqual(payload[2], 10)
        self.assertEqual(payload[3], 31)
        self.assertEqual(payload[4], 14)
        self.assertEqual(payload[5], 30)
        self.assertEqual(payload[6], 45)


if __name__ == "__main__":
    unittest.main()
