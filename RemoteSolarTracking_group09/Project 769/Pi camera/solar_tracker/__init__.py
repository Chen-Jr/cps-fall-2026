"""
Solar Tracker Raspberry Pi BLE Gateway & WebRTC Camera Package (Project 769).
Provides BLE GATT communication with Arduino Nano 33 BLE Sense ("SolarTracker-MCU"),
multi-camera Picamera2 video streaming (Camera Module 3, HQ, v2, v1, GS),
WebRTC PeerConnection + DataChannel management, WebSocket/REST signaling,
and continuous CSV telemetry/spectrum logging.
"""

from .config import config, get_default_config, load_config
from .protocol import (
    CommandId,
    ErrorFlags,
    MLClass,
    ML_CLASS_NAMES,
    SPECTRUM_CHANNEL_NAMES,
    SpectrumData,
    StatusBits,
    TelemetryData,
    TrackingMode,
    decode_spectrum_packet,
    decode_telemetry_packet,
    encode_command,
    encode_timesync_payload,
    get_ml_class_name,
)
from .ble_relay import BLERelay, ble_relay
from .telemetry_logger import TelemetryLogger, telemetry_logger
from .image_proc import ImageProcessor, image_processor
from .camera import (
    CAMERA_PROFILES,
    CameraController,
    CameraHardwareManager,
    CameraTrack,
    camera_controller,
    camera_manager,
    detect_pi_board,
)

__version__ = "2.0.0"

__all__ = [
    "__version__",
    "config",
    "get_default_config",
    "load_config",
    "TrackingMode",
    "MLClass",
    "ML_CLASS_NAMES",
    "get_ml_class_name",
    "CommandId",
    "ErrorFlags",
    "StatusBits",
    "SPECTRUM_CHANNEL_NAMES",
    "TelemetryData",
    "SpectrumData",
    "decode_telemetry_packet",
    "decode_spectrum_packet",
    "encode_command",
    "encode_timesync_payload",
    "BLERelay",
    "ble_relay",
    "TelemetryLogger",
    "telemetry_logger",
    "ImageProcessor",
    "image_processor",
    "CAMERA_PROFILES",
    "detect_pi_board",
    "CameraHardwareManager",
    "CameraTrack",
    "CameraController",
    "camera_manager",
    "camera_controller",
]
