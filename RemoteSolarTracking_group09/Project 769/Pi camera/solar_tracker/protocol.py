"""
Protocol definitions, binary struct packing/unpacking, and telemetry models
for Arduino Nano 33 BLE Sense communication.
"""

from dataclasses import dataclass, field
import datetime
from enum import IntEnum
import struct
from typing import Dict, List, Optional


class TrackingMode(IntEnum):
    INIT = 0
    STANDBY = 1
    ASTRONOMICAL = 2
    HYBRID = 3
    THERMAL_DERATE = 4
    PARKED_NIGHT = 5
    MANUAL = 6
    STEP_HOLD = 7
    DEMO = 8


class MLClass(IntEnum):
    ARTIFICIAL_LIGHT = 0
    INDOOR = 1
    NO_LIGHT = 2
    OVERCAST = 3
    SUN = 4
    UNKNOWN = 255


ML_CLASS_NAMES = [
    "Artificial light",
    "Indoor",
    "No light",
    "Overcast",
    "Sun",
]


def get_ml_class_name(cls_id: int) -> str:
    if 0 <= cls_id < len(ML_CLASS_NAMES):
        return ML_CLASS_NAMES[cls_id]
    return "Unknown"


class CommandId(IntEnum):
    CMD_SET_MODE = 0x01
    CMD_MANUAL_ANGLES = 0x02
    CMD_CALIBRATE_IMU = 0x03
    CMD_TOGGLE_OPTICAL = 0x04
    CMD_TOGGLE_THERMAL = 0x05
    CMD_RECOVER_I2C = 0x06
    CMD_STEP_HOLD = 0x07
    CMD_RUN_HOMING = 0x08
    CMD_DEMO_MODE = 0x09
    CMD_YAW_RANGE_MODE = 0x0A
    CMD_PAN_INVERT = 0x0B


class ErrorFlags:
    ERR_NONE = 0
    ERR_IMU_PITCH_MISMATCH = 1 << 0
    ERR_I2C_BUS_FAULT = 1 << 1
    ERR_RTC_LOST_POWER = 1 << 2
    ERR_WATCHDOG_RESET = 1 << 3
    ERR_SENSOR_OFFLINE = 1 << 4
    ERR_POWER_MON_OFFLINE = 1 << 5
    ERR_BATTERY_LOW = 1 << 6
    ERR_BATTERY_CRITICAL = 1 << 7
    ERR_SPECTRAL_OFFLINE = 1 << 8
    ERR_POSITION_DRIFT = 1 << 9
    ERR_COMPASS_UNRELIABLE = 1 << 10
    ERR_HOMING_ABORTED = 1 << 11

    FLAG_DESCRIPTIONS = {
        ERR_IMU_PITCH_MISMATCH: "IMU Pitch Mismatch",
        ERR_I2C_BUS_FAULT: "I2C Bus Fault",
        ERR_RTC_LOST_POWER: "RTC Lost Power",
        ERR_WATCHDOG_RESET: "Watchdog Reset Recovered",
        ERR_SENSOR_OFFLINE: "Sensor Offline",
        ERR_POWER_MON_OFFLINE: "INA260 Power Monitor Offline",
        ERR_BATTERY_LOW: "Battery Low (<3.50V)",
        ERR_BATTERY_CRITICAL: "Battery Critical (<3.30V)",
        ERR_SPECTRAL_OFFLINE: "AS7343 Spectral Offline",
        ERR_POSITION_DRIFT: "15-Min Check Position Drift Corrected",
        ERR_COMPASS_UNRELIABLE: "Compass Sweep Unreliable (Using Assembly Zero)",
        ERR_HOMING_ABORTED: "Startup Tilt Probe Aborted (Gear Protection)",
    }

    @classmethod
    def decode(cls, error_flags: int) -> List[str]:
        alerts = []
        for bit, desc in cls.FLAG_DESCRIPTIONS.items():
            if error_flags & bit:
                alerts.append(desc)
        return alerts


class StatusBits:
    POWER_VALID = 1 << 0
    CHARGING = 1 << 1
    BATTERY_LOW = 1 << 2
    BATTERY_CRITICAL = 1 << 3
    SPECTRAL_VALID = 1 << 4
    ML_VALID = 1 << 5
    YAW_180_MODE = 1 << 6
    PAN_INVERTED = 1 << 7

    @classmethod
    def is_power_valid(cls, status: int) -> bool:
        return bool(status & cls.POWER_VALID)

    @classmethod
    def is_charging(cls, status: int) -> bool:
        return bool(status & cls.CHARGING)

    @classmethod
    def is_battery_low(cls, status: int) -> bool:
        return bool(status & cls.BATTERY_LOW)

    @classmethod
    def is_battery_critical(cls, status: int) -> bool:
        return bool(status & cls.BATTERY_CRITICAL)

    @classmethod
    def is_spectral_valid(cls, status: int) -> bool:
        return bool(status & cls.SPECTRAL_VALID)

    @classmethod
    def is_ml_valid(cls, status: int) -> bool:
        return bool(status & cls.ML_VALID)

    @classmethod
    def is_yaw_180_mode(cls, status: int) -> bool:
        return bool(status & cls.YAW_180_MODE)

    @classmethod
    def is_pan_inverted(cls, status: int) -> bool:
        return bool(status & cls.PAN_INVERTED)


# AS7343 14 spectral channels nominal names
SPECTRUM_CHANNEL_NAMES = [
    "F1_405nm", "F2_425nm", "F3_475nm", "F4_515nm", "F5_550nm", "F6_640nm",
    "F7_690nm", "F8_745nm", "FZ_450nm", "FY_555nm", "FXL_600nm", "NIR_855nm",
    "CLEAR_A", "CLEAR_B"
]

# Telemetry binary format:
# Rev 3 (79 bytes): <I9fBI3fBB5f (appends uint8 mlPredictedClass + 5 float mlScores)
TELEMETRY_REV3_FORMAT = "<I9fBI3fBB5f"
TELEMETRY_REV3_SIZE = struct.calcsize(TELEMETRY_REV3_FORMAT)  # 79

# Rev 2 (58 bytes): <I9fBI3fB
TELEMETRY_REV2_FORMAT = "<I9fBI3fB"
TELEMETRY_REV2_SIZE = struct.calcsize(TELEMETRY_REV2_FORMAT)  # 58

# Legacy Rev 1 format: (45 bytes)
TELEMETRY_REV1_FORMAT = "<I9fBI"
TELEMETRY_REV1_SIZE = struct.calcsize(TELEMETRY_REV1_FORMAT)  # 45

# AS7343 Spectrum binary format:
# Rev 2 (32 bytes): 14 channels uint16 + uint8 gainIndex + uint8 flags + uint16 flickerHz
SPECTRUM_REV2_FORMAT = "<14HBBH"
SPECTRUM_REV2_SIZE = struct.calcsize(SPECTRUM_REV2_FORMAT)  # 32

# Rev 1 (30 bytes): 14 channels uint16 + uint8 gainIndex + uint8 flags
SPECTRUM_FORMAT = "<14HBB"
SPECTRUM_SIZE = struct.calcsize(SPECTRUM_FORMAT)  # 30


@dataclass
class TelemetryData:
    timestamp_ms: int
    pan_deg: float
    tilt_deg: float
    sun_azimuth_deg: float
    sun_elevation_deg: float
    imu_pitch_deg: float
    imu_roll_deg: float
    panel_temp_c: float
    ambient_lux: float
    battery_v: float
    mode_id: int
    mode_name: str
    error_flags: int
    error_messages: List[str]
    panel_v: float = 0.0
    panel_ma: float = 0.0
    panel_mw: float = 0.0
    status_bits: int = 0
    is_charging: bool = False
    is_power_valid: bool = False
    is_battery_low: bool = False
    is_battery_critical: bool = False
    is_spectral_valid: bool = False
    is_ml_valid: bool = False
    is_yaw_180_mode: bool = False
    is_pan_inverted: bool = False
    ml_class_id: int = 255
    ml_class_name: str = "Unknown"
    ml_confidence: float = 0.0
    ml_artificial_light: float = 0.0
    ml_indoor: float = 0.0
    ml_no_light: float = 0.0
    ml_overcast: float = 0.0
    ml_sun: float = 0.0
    received_at: str = field(default_factory=lambda: datetime.datetime.now().isoformat())

    def to_dict(self) -> dict:
        return {
            "timestamp_ms": self.timestamp_ms,
            "pan_deg": round(self.pan_deg, 2),
            "tilt_deg": round(self.tilt_deg, 2),
            "sun_azimuth_deg": round(self.sun_azimuth_deg, 2),
            "sun_elevation_deg": round(self.sun_elevation_deg, 2),
            "imu_pitch_deg": round(self.imu_pitch_deg, 2),
            "imu_roll_deg": round(self.imu_roll_deg, 2),
            "panel_temp_c": round(self.panel_temp_c, 2),
            "ambient_lux": round(self.ambient_lux, 1),
            "battery_v": round(self.battery_v, 3),
            "mode_id": self.mode_id,
            "mode_name": self.mode_name,
            "error_flags": f"0x{self.error_flags:03X}",
            "error_messages": self.error_messages,
            "panel_v": round(self.panel_v, 3),
            "panel_ma": round(self.panel_ma, 2),
            "panel_mw": round(self.panel_mw, 2),
            "status_bits": f"0x{self.status_bits:02X}",
            "is_charging": self.is_charging,
            "is_power_valid": self.is_power_valid,
            "is_battery_low": self.is_battery_low,
            "is_battery_critical": self.is_battery_critical,
            "is_spectral_valid": self.is_spectral_valid,
            "is_ml_valid": self.is_ml_valid,
            "is_yaw_180_mode": self.is_yaw_180_mode,
            "is_pan_inverted": self.is_pan_inverted,
            "ml_class_id": self.ml_class_id,
            "ml_class_name": self.ml_class_name,
            "ml_confidence": round(self.ml_confidence, 4),
            "ml_scores": {
                "Artificial light": round(self.ml_artificial_light, 4),
                "Indoor": round(self.ml_indoor, 4),
                "No light": round(self.ml_no_light, 4),
                "Overcast": round(self.ml_overcast, 4),
                "Sun": round(self.ml_sun, 4),
            },
            "ml_artificial_light": round(self.ml_artificial_light, 4),
            "ml_indoor": round(self.ml_indoor, 4),
            "ml_no_light": round(self.ml_no_light, 4),
            "ml_overcast": round(self.ml_overcast, 4),
            "ml_sun": round(self.ml_sun, 4),
            "received_at": self.received_at,
        }


@dataclass
class SpectrumData:
    channels: Dict[str, int]
    raw_counts: List[int]
    gain_index: int
    is_saturated: bool
    flicker_hz: int = 0
    received_at: str = field(default_factory=lambda: datetime.datetime.now().isoformat())

    def to_dict(self) -> dict:
        return {
            "channels": self.channels,
            "raw_counts": self.raw_counts,
            "gain_index": self.gain_index,
            "is_saturated": self.is_saturated,
            "flicker_hz": self.flicker_hz,
            "received_at": self.received_at,
        }


def decode_telemetry_packet(data: bytes) -> Optional[TelemetryData]:
    """
    Decodes binary telemetry packet received from Arduino Nano 33 BLE Sense.
    Supports Rev 3 (79-byte with 5 Edge Impulse ML outputs),
    Rev 2 (58-byte with INA260 power and status flags),
    and Rev 1 (45-byte) fallback.
    """
    if not data:
        return None

    if len(data) >= TELEMETRY_REV3_SIZE:
        unpacked = struct.unpack(TELEMETRY_REV3_FORMAT, data[:TELEMETRY_REV3_SIZE])
        (timestamp_ms, pan, tilt, sun_az, sun_el,
         imu_pitch, imu_roll, temp_c, lux, batt_v,
         mode_id, err_flags,
         panel_v, panel_ma, panel_mw, status_bits,
         ml_cls, s_art, s_ind, s_nolight, s_overcast, s_sun) = unpacked

        try:
            mode_name = TrackingMode(mode_id).name
        except ValueError:
            mode_name = f"UNKNOWN({mode_id})"

        scores = [s_art, s_ind, s_nolight, s_overcast, s_sun]
        ml_valid = StatusBits.is_ml_valid(status_bits)
        ml_conf = scores[ml_cls] if (0 <= ml_cls < 5) else max(scores, default=0.0)

        return TelemetryData(
            timestamp_ms=timestamp_ms,
            pan_deg=pan,
            tilt_deg=tilt,
            sun_azimuth_deg=sun_az,
            sun_elevation_deg=sun_el,
            imu_pitch_deg=imu_pitch,
            imu_roll_deg=imu_roll,
            panel_temp_c=temp_c,
            ambient_lux=lux,
            battery_v=batt_v,
            mode_id=mode_id,
            mode_name=mode_name,
            error_flags=err_flags,
            error_messages=ErrorFlags.decode(err_flags),
            panel_v=panel_v,
            panel_ma=panel_ma,
            panel_mw=panel_mw,
            status_bits=status_bits,
            is_charging=StatusBits.is_charging(status_bits),
            is_power_valid=StatusBits.is_power_valid(status_bits),
            is_battery_low=StatusBits.is_battery_low(status_bits),
            is_battery_critical=StatusBits.is_battery_critical(status_bits),
            is_spectral_valid=StatusBits.is_spectral_valid(status_bits),
            is_ml_valid=ml_valid,
            is_yaw_180_mode=StatusBits.is_yaw_180_mode(status_bits),
            is_pan_inverted=StatusBits.is_pan_inverted(status_bits),
            ml_class_id=ml_cls,
            ml_class_name=get_ml_class_name(ml_cls),
            ml_confidence=ml_conf,
            ml_artificial_light=s_art,
            ml_indoor=s_ind,
            ml_no_light=s_nolight,
            ml_overcast=s_overcast,
            ml_sun=s_sun,
        )

    elif len(data) >= TELEMETRY_REV2_SIZE:
        unpacked = struct.unpack(TELEMETRY_REV2_FORMAT, data[:TELEMETRY_REV2_SIZE])
        (timestamp_ms, pan, tilt, sun_az, sun_el,
         imu_pitch, imu_roll, temp_c, lux, batt_v,
         mode_id, err_flags,
         panel_v, panel_ma, panel_mw, status_bits) = unpacked

        try:
            mode_name = TrackingMode(mode_id).name
        except ValueError:
            mode_name = f"UNKNOWN({mode_id})"

        return TelemetryData(
            timestamp_ms=timestamp_ms,
            pan_deg=pan,
            tilt_deg=tilt,
            sun_azimuth_deg=sun_az,
            sun_elevation_deg=sun_el,
            imu_pitch_deg=imu_pitch,
            imu_roll_deg=imu_roll,
            panel_temp_c=temp_c,
            ambient_lux=lux,
            battery_v=batt_v,
            mode_id=mode_id,
            mode_name=mode_name,
            error_flags=err_flags,
            error_messages=ErrorFlags.decode(err_flags),
            panel_v=panel_v,
            panel_ma=panel_ma,
            panel_mw=panel_mw,
            status_bits=status_bits,
            is_charging=StatusBits.is_charging(status_bits),
            is_power_valid=StatusBits.is_power_valid(status_bits),
            is_battery_low=StatusBits.is_battery_low(status_bits),
            is_battery_critical=StatusBits.is_battery_critical(status_bits),
            is_spectral_valid=StatusBits.is_spectral_valid(status_bits),
            is_yaw_180_mode=StatusBits.is_yaw_180_mode(status_bits),
            is_pan_inverted=StatusBits.is_pan_inverted(status_bits),
        )

    elif len(data) >= TELEMETRY_REV1_SIZE:
        unpacked = struct.unpack(TELEMETRY_REV1_FORMAT, data[:TELEMETRY_REV1_SIZE])
        (timestamp_ms, pan, tilt, sun_az, sun_el,
         imu_pitch, imu_roll, temp_c, lux, batt_v,
         mode_id, err_flags) = unpacked

        try:
            mode_name = TrackingMode(mode_id).name
        except ValueError:
            mode_name = f"UNKNOWN({mode_id})"

        return TelemetryData(
            timestamp_ms=timestamp_ms,
            pan_deg=pan,
            tilt_deg=tilt,
            sun_azimuth_deg=sun_az,
            sun_elevation_deg=sun_el,
            imu_pitch_deg=imu_pitch,
            imu_roll_deg=imu_roll,
            panel_temp_c=temp_c,
            ambient_lux=lux,
            battery_v=batt_v,
            mode_id=mode_id,
            mode_name=mode_name,
            error_flags=err_flags,
            error_messages=ErrorFlags.decode(err_flags),
        )

    return None


def decode_spectrum_packet(data: bytes) -> Optional[SpectrumData]:
    """
    Decodes 32-byte (Rev 2 with flickerHz) or 30-byte (Rev 1) AS7343 14-channel spectral packet from BLE.
    """
    if len(data) < SPECTRUM_SIZE:
        return None

    flicker_hz = 0
    if len(data) >= SPECTRUM_REV2_SIZE:
        unpacked = struct.unpack(SPECTRUM_REV2_FORMAT, data[:SPECTRUM_REV2_SIZE])
        raw_channels = list(unpacked[:14])
        gain_index = unpacked[14]
        flags = unpacked[15]
        flicker_hz = int(unpacked[16])
    else:
        unpacked = struct.unpack(SPECTRUM_FORMAT, data[:SPECTRUM_SIZE])
        raw_channels = list(unpacked[:14])
        gain_index = unpacked[14]
        flags = unpacked[15]

    is_saturated = bool(flags & 0x01)
    channel_dict = {
        name: count for name, count in zip(SPECTRUM_CHANNEL_NAMES, raw_channels)
    }

    return SpectrumData(
        channels=channel_dict,
        raw_counts=raw_channels,
        gain_index=gain_index,
        is_saturated=is_saturated,
        flicker_hz=flicker_hz,
    )


def encode_command(cmd_id: CommandId, *args) -> bytes:
    """
    Encodes command payload for controlChar (CMD 0x01 through 0x07).
    """
    if cmd_id == CommandId.CMD_SET_MODE:
        mode = int(args[0])
        return bytes([CommandId.CMD_SET_MODE, mode & 0xFF])

    elif cmd_id == CommandId.CMD_MANUAL_ANGLES:
        pan = float(args[0])
        tilt = float(args[1])
        return bytes([CommandId.CMD_MANUAL_ANGLES]) + struct.pack("<ff", pan, tilt)

    elif cmd_id == CommandId.CMD_CALIBRATE_IMU:
        return bytes([CommandId.CMD_CALIBRATE_IMU])

    elif cmd_id == CommandId.CMD_TOGGLE_OPTICAL:
        enable = 1 if args[0] else 0
        return bytes([CommandId.CMD_TOGGLE_OPTICAL, enable])

    elif cmd_id == CommandId.CMD_TOGGLE_THERMAL:
        enable = 1 if args[0] else 0
        return bytes([CommandId.CMD_TOGGLE_THERMAL, enable])

    elif cmd_id == CommandId.CMD_RECOVER_I2C:
        return bytes([CommandId.CMD_RECOVER_I2C])

    elif cmd_id == CommandId.CMD_STEP_HOLD:
        enable = 1 if args[0] else 0
        return bytes([CommandId.CMD_STEP_HOLD, enable])

    elif cmd_id == CommandId.CMD_RUN_HOMING:
        return bytes([CommandId.CMD_RUN_HOMING])

    elif cmd_id == CommandId.CMD_DEMO_MODE:
        enable = 1 if args[0] else 0
        return bytes([CommandId.CMD_DEMO_MODE, enable])

    elif cmd_id == CommandId.CMD_YAW_RANGE_MODE:
        enable = 1 if args[0] else 0
        return bytes([CommandId.CMD_YAW_RANGE_MODE, enable])

    elif cmd_id == CommandId.CMD_PAN_INVERT:
        invert = 1 if args[0] else 0
        return bytes([CommandId.CMD_PAN_INVERT, invert])

    else:
        raise ValueError(f"Unknown Command ID: {cmd_id}")


def encode_timesync_payload(dt: Optional[datetime.datetime] = None) -> bytes:
    """
    Encodes a 7-byte timestamp payload for DS3231/DS1302 synchronization:
    [YYYY_hi, YYYY_lo, MM, DD, hh, mm, ss]
    """
    if dt is None:
        dt = datetime.datetime.now()

    year = dt.year
    return bytes([
        (year >> 8) & 0xFF,
        year & 0xFF,
        dt.month,
        dt.day,
        dt.hour,
        dt.minute,
        dt.second,
    ])
