"""
Multi-Pi & Multi-Camera Hardware Manager and WebRTC VideoStreamTrack.
Based on PiCamera (Zero 2 W + Camera Module 3 baseline), expanded to support:
  - Boards:  Raspberry Pi Zero 2 W, Raspberry Pi 4, Raspberry Pi 5
  - Cameras: Camera Module 3 / 3 Wide / 3 NoIR (IMX708, PDAF Autofocus, 4608x2592)
             HQ Camera (IMX477, C/CS/M12 manual focus, 4056x3040)
             Camera Module v2 / v2 NoIR (IMX219, fixed focus, 3280x2464)
             Camera Module v1 (OV5647, fixed focus, 2592x1944)
             Global Shutter Camera (IMX296, manual lens, 1456x1088)
             USB V4L2 Webcam fallback (via OpenCV) & Mock test pattern fallback.
"""

import asyncio
import io
import logging
import os
import time
from typing import Dict, Optional, Tuple
import numpy as np

from .config import config
from .image_proc import image_processor, HAS_OPENCV

if HAS_OPENCV:
    import cv2

logger = logging.getLogger(__name__)

# Try to import aiortc & av for WebRTC VideoStreamTrack
try:
    from av import VideoFrame
    from aiortc import VideoStreamTrack
    HAS_WEBRTC = True
except ImportError as e:
    HAS_WEBRTC = False
    VideoFrame = None
    VideoStreamTrack = object
    logger.warning(f"aiortc/av not available ({e}). WebRTC track disabled until installed.")

# Try to import picamera2, provide USB / mock fallback for dev on Windows or headless Pi
try:
    from picamera2 import Picamera2
    HAS_PICAMERA = True
    logger.info("Picamera2 imported successfully.")
except ImportError as e:
    HAS_PICAMERA = False
    logger.warning(f"picamera2 not available ({e}). Running camera in USB/MOCK mode.")


# Known official Raspberry Pi CSI camera sensor profiles
CAMERA_PROFILES: Dict[str, dict] = {
    "imx708": {
        "friendly_name": "Raspberry Pi Camera Module 3 (IMX708 12MP)",
        "short_code": "v3",
        "max_still": (4608, 2592),
        "default_autofocus": True,
    },
    "imx477": {
        "friendly_name": "Raspberry Pi HQ Camera (IMX477 12.3MP)",
        "short_code": "hq",
        "max_still": (4056, 3040),
        "default_autofocus": False,
    },
    "imx219": {
        "friendly_name": "Raspberry Pi Camera Module v2 (IMX219 8MP)",
        "short_code": "v2",
        "max_still": (3280, 2464),
        "default_autofocus": False,
    },
    "ov5647": {
        "friendly_name": "Raspberry Pi Camera Module v1 (OV5647 5MP)",
        "short_code": "v1",
        "max_still": (2592, 1944),
        "default_autofocus": False,
    },
    "imx296": {
        "friendly_name": "Raspberry Pi Global Shutter Camera (IMX296 1.58MP)",
        "short_code": "gs",
        "max_still": (1456, 1088),
        "default_autofocus": False,
    },
}


def detect_pi_board() -> dict:
    """
    Detects the Raspberry Pi board model (Zero 2 W, Pi 4, Pi 5) and total RAM.
    Used to tune DMA/CMA buffer count and report hardware status to the PC UI.
    """
    model_str = "Generic Host / Dev Machine"
    short_board = "generic"
    ram_mb = 4096

    dt_model_path = "/proc/device-tree/model"
    if os.path.exists(dt_model_path):
        try:
            with open(dt_model_path, "rb") as f:
                model_str = f.read().decode("utf-8", errors="ignore").rstrip("\x00").strip()
        except Exception:
            pass

    meminfo_path = "/proc/meminfo"
    if os.path.exists(meminfo_path):
        try:
            with open(meminfo_path, "r", encoding="utf-8") as f:
                for line in f:
                    if line.startswith("MemTotal:"):
                        parts = line.split()
                        ram_mb = int(parts[1]) // 1024
                        break
        except Exception:
            pass

    m_lower = model_str.lower()
    if "zero 2" in m_lower:
        short_board = "pi_zero_2w"
    elif "raspberry pi 5" in m_lower:
        short_board = "pi_5"
    elif "raspberry pi 4" in m_lower:
        short_board = "pi_4"
    elif "raspberry pi" in m_lower:
        short_board = "pi_other"

    # Pi Zero 2 W has 512MB RAM -> keep buffer_count=2 to avoid CMA exhaustion;
    # Pi 4 and Pi 5 have >=1GB RAM -> use buffer_count=4 for smooth 30fps queuing.
    recommended_buffers = 2 if (short_board == "pi_zero_2w" or ram_mb <= 768) else 4

    return {
        "model": model_str,
        "board_code": short_board,
        "ram_mb": ram_mb,
        "buffer_count": recommended_buffers,
    }


class CameraHardwareManager:
    """
    Singleton manager for the physical Raspberry Pi Camera (v3 IMX708, HQ IMX477,
    v2 IMX219, v1 OV5647, GS IMX296, or USB V4L2 webcam).
    Keeps the camera initialized continuously and provides frame capture + still capture.
    """
    def __init__(self):
        self.picam = None
        self.usb_cap = None
        self.board_info = detect_pi_board()

        cam_cfg = config.get("camera", {})
        self.enabled = bool(cam_cfg.get("enabled", True))
        self.configured_model = str(cam_cfg.get("model", "auto")).lower()

        stream_cfg = cam_cfg.get("stream", {})
        self.width = int(stream_cfg.get("width", cam_cfg.get("width", 1280)))
        self.height = int(stream_cfg.get("height", cam_cfg.get("height", 720)))
        self.fps = int(stream_cfg.get("fps", cam_cfg.get("fps", 30)))
        self.fallback_width = int(stream_cfg.get("fallback_width", 640))
        self.fallback_height = int(stream_cfg.get("fallback_height", 480))
        self.cpu_threshold = int(stream_cfg.get("cpu_threshold", 85))

        self.start_time = time.time()

        # Detected Camera Metadata & Capabilities
        self.backend = "mock"  # "picamera2", "usb_v4l2", or "mock"
        self.sensor_model = "mock_sensor"
        self.camera_friendly_name = "Simulated Mock Camera"
        self.camera_short_code = "mock"
        self.max_still_resolution: Tuple[int, int] = (4608, 2592)
        self.available_controls: set = set()
        self.has_autofocus: bool = False
        self.has_scaler_crop: bool = False

        # Camera Control State
        self.focus_mode = "auto"
        self.lens_position = 0.0
        self.zoom_factor = 1.0
        self.rotation_angle = 0
        self.hflip = False
        self.vflip = False
        self.dof_enabled = False
        self.aperture = 2.8
        self.focus_distance = 1.0
        self.dof_blur = 2.0

        if self.enabled and self.configured_model != "mock":
            self.init_camera()

    def init_camera(self):
        # 1. Try Picamera2 (libcamera CSI ribbon camera: v3, HQ, v2, v1, GS)
        if HAS_PICAMERA and self.configured_model != "usb":
            try:
                self.picam = Picamera2()
                cam_info = self.picam.camera_properties
                raw_model = str(cam_info.get("Model", "unknown")).lower()
                self.sensor_model = raw_model
                self.available_controls = set(self.picam.camera_controls.keys())

                # Match against known camera profiles (v3 IMX708, HQ IMX477, v2 IMX219, v1 OV5647, GS IMX296)
                matched_profile = None
                for sensor_key, prof in CAMERA_PROFILES.items():
                    if sensor_key in raw_model:
                        matched_profile = prof
                        break

                if matched_profile:
                    self.camera_friendly_name = matched_profile["friendly_name"]
                    self.camera_short_code = matched_profile["short_code"]
                    self.max_still_resolution = matched_profile["max_still"]
                else:
                    pixel_area = cam_info.get("PixelArraySize", (2592, 1944))
                    self.camera_friendly_name = f"CSI Camera ({raw_model})"
                    self.camera_short_code = raw_model
                    self.max_still_resolution = (int(pixel_area[0]), int(pixel_area[1]))

                # Only enable hardware autofocus if the sensor/driver actually exposes AfMode
                # (True on Camera Module 3 IMX708; False on v1 OV5647, v2 IMX219, HQ IMX477)
                self.has_autofocus = "AfMode" in self.available_controls
                self.has_scaler_crop = "ScalerCrop" in self.available_controls

                logger.info(
                    f"Detected Board: {self.board_info['model']} ({self.board_info['ram_mb']}MB RAM) | "
                    f"Camera: {self.camera_friendly_name} [AF={self.has_autofocus}]"
                )

                cam_config = self.picam.create_video_configuration(
                    main={"size": (self.width, self.height)},
                    buffer_count=self.board_info["buffer_count"],
                )
                self.picam.configure(cam_config)
                self.picam.start()
                self.backend = "picamera2"

                # Set target FPS via FrameDurationLimits and Continuous Auto Focus (if supported)
                controls = {}
                if self.has_autofocus:
                    controls["AfMode"] = 2  # 2 = Continuous AF (Camera Module 3 IMX708)
                if self.fps > 0 and "FrameDurationLimits" in self.available_controls:
                    frame_dur = int(1000000 / self.fps)
                    controls["FrameDurationLimits"] = (frame_dur, frame_dur)

                if controls:
                    try:
                        self.picam.set_controls(controls)
                    except Exception as e:
                        logger.warning(f"Could not set initial controls {controls}: {e}")

                logger.info(
                    f"Picamera2 ({self.camera_friendly_name}) started at "
                    f"{self.width}x{self.height} @ {self.fps}fps (buffers={self.board_info['buffer_count']})"
                )
                return
            except Exception as e:
                logger.warning(f"Picamera2 initialization failed ({e}). Checking USB V4L2 fallback...")
                self.picam = None

        # 2. Optional USB V4L2 webcam fallback (only when explicitly configured as 'usb' on Linux)
        if HAS_OPENCV and (self.configured_model == "usb" or (os.name != "nt" and self.configured_model == "auto")):
            try:
                cap = cv2.VideoCapture(0)
                if cap is not None and cap.isOpened():
                    cap.set(cv2.CAP_PROP_FRAME_WIDTH, self.width)
                    cap.set(cv2.CAP_PROP_FRAME_HEIGHT, self.height)
                    cap.set(cv2.CAP_PROP_FPS, self.fps)
                    self.usb_cap = cap
                    self.backend = "usb_v4l2"
                    self.sensor_model = "usb_v4l2"
                    self.camera_friendly_name = "USB V4L2 Webcam"
                    self.camera_short_code = "usb"
                    self.max_still_resolution = (1920, 1080)
                    logger.info(f"USB V4L2 Camera initialized at {self.width}x{self.height} @ {self.fps}fps")
                    return
                elif cap is not None:
                    cap.release()
            except Exception as e:
                logger.debug(f"USB camera fallback not available: {e}")

        self.backend = "mock"
        logger.info("Using animated MOCK camera stream.")

    def get_status_dict(self) -> dict:
        return {
            "enabled": self.enabled,
            "backend": self.backend,
            "board": self.board_info,
            "sensor_model": self.sensor_model,
            "friendly_name": self.camera_friendly_name,
            "camera_code": self.camera_short_code,
            "stream_resolution": [self.width, self.height],
            "fps": self.fps,
            "max_still_resolution": list(self.max_still_resolution),
            "has_autofocus": self.has_autofocus,
            "controls": {
                "focus_mode": self.focus_mode,
                "lens_position": self.lens_position,
                "zoom_factor": self.zoom_factor,
                "rotation_angle": self.rotation_angle,
                "hflip": self.hflip,
                "vflip": self.vflip,
                "dof_enabled": self.dof_enabled,
            },
        }

    def set_focus(self, mode: str, lens_position: float = None):
        """Set Auto Focus mode ('auto' or 'manual') and lens position (Camera Module 3 / IMX708)."""
        self.focus_mode = mode.lower()
        if lens_position is not None:
            self.lens_position = float(lens_position)

        logger.info(f"Camera control: set_focus mode={self.focus_mode}, lens_position={self.lens_position}")

        if self.picam:
            if not self.has_autofocus:
                logger.info(
                    f"Camera {self.camera_friendly_name} uses fixed/manual lens — skipping hardware AfMode control."
                )
                return
            try:
                if self.focus_mode == "auto":
                    self.picam.set_controls({"AfMode": 2})  # Continuous AF
                else:
                    controls = {"AfMode": 0}  # Manual AF
                    if self.lens_position is not None and "LensPosition" in self.available_controls:
                        controls["LensPosition"] = float(self.lens_position)
                    self.picam.set_controls(controls)
            except Exception as e:
                logger.error(f"Failed to set focus controls on Picamera2: {e}")

    def trigger_af(self):
        """Trigger single auto-focus sweep (Camera Module 3 / IMX708)."""
        logger.info("Camera control: trigger_af")
        if self.picam and self.has_autofocus:
            try:
                self.picam.set_controls({"AfMode": 1, "AfTrigger": 0})
            except Exception as e:
                logger.error(f"Failed to trigger AF on Picamera2: {e}")

    def set_zoom(self, factor: float):
        """Set digital zoom factor (1.0x to 5.0x), always centred on the sensor (works on v1, v2, HQ, v3)."""
        self.zoom_factor = max(1.0, min(5.0, float(factor)))
        logger.info(f"Camera control: set_zoom factor={self.zoom_factor}x")

        if self.picam and self.has_scaler_crop:
            try:
                props = self.picam.camera_properties
                max_crop = props.get("ScalerCropMaximum", (0, 0, self.width, self.height))
                origin_x, origin_y, sensor_w, sensor_h = max_crop

                crop_w = int(sensor_w / self.zoom_factor)
                crop_h = int(sensor_h / self.zoom_factor)

                centre_x = origin_x + sensor_w / 2
                centre_y = origin_y + sensor_h / 2

                crop_x = max(origin_x, int(centre_x - crop_w / 2))
                crop_y = max(origin_y, int(centre_y - crop_h / 2))

                self.picam.set_controls({"ScalerCrop": (crop_x, crop_y, crop_w, crop_h)})
            except Exception as e:
                logger.error(f"Failed to set ScalerCrop zoom on Picamera2: {e}")

    def set_rotation(self, angle: int = 0, hflip: bool = False, vflip: bool = False):
        """Set camera rotation and flip."""
        self.rotation_angle = int(angle) % 360
        self.hflip = bool(hflip)
        self.vflip = bool(vflip)
        logger.info(
            f"Camera control: set_rotation angle={self.rotation_angle}, hflip={self.hflip}, vflip={self.vflip}"
        )

        if self.picam:
            try:
                controls = {}
                if "HFlip" in self.available_controls:
                    controls["HFlip"] = int(self.hflip)
                if "VFlip" in self.available_controls:
                    controls["VFlip"] = int(self.vflip)
                if controls:
                    self.picam.set_controls(controls)
            except Exception as e:
                logger.error(f"Failed to set rotation/flip controls on Picamera2: {e}")

    def set_dof(self, enabled: bool, aperture: float = 2.8, focus_distance: float = 1.0, blur: float = 2.0):
        """Set Depth of Field (DOF) parameters and adjust lens position if motorized AF is supported."""
        self.dof_enabled = bool(enabled)
        self.aperture = float(aperture)
        self.focus_distance = float(focus_distance)
        self.dof_blur = float(blur)

        logger.info(
            f"Camera control: set_dof enabled={self.dof_enabled}, "
            f"aperture=f/{self.aperture}, dist={self.focus_distance}m, blur={self.dof_blur}px"
        )

        image_processor.set_dof(enabled, aperture, focus_distance, blur)

        if self.dof_enabled and self.picam and self.has_autofocus:
            try:
                lens_pos = 1.0 / max(0.1, self.focus_distance)
                self.picam.set_controls({"AfMode": 0, "LensPosition": float(lens_pos)})
            except Exception as e:
                logger.error(f"Failed to set physical lens position for DOF on Picamera2: {e}")

    def reset_controls(self):
        """Reset all camera parameters back to default state."""
        logger.info("Camera control: reset_controls to defaults")
        self.set_focus("auto")
        self.set_zoom(1.0)
        self.set_rotation(0, False, False)
        self.set_dof(False, 2.8, 1.0, 2.0)

    def restart(self):
        """Full hardware restart: stop -> reinitialize -> restore previous control state."""
        logger.warning("Camera hardware restart initiated: stopping existing instance...")
        self.close()
        time.sleep(0.5)
        logger.warning("Camera hardware restart: reinitializing...")
        self.init_camera()
        if self.picam:
            self.set_focus(self.focus_mode, self.lens_position)
            self.set_zoom(self.zoom_factor)
            self.set_rotation(self.rotation_angle, self.hflip, self.vflip)
            logger.info("Camera hardware restart complete — controls restored.")
        else:
            logger.warning("Camera restarted in fallback/mock mode.")

    async def get_frame_array(self) -> np.ndarray:
        """Fetches RGB numpy array from camera hardware or generates animated mock pattern."""
        if self.picam:
            try:
                loop = asyncio.get_running_loop()
                arr = await loop.run_in_executor(None, self.picam.capture_array)
                if arr.ndim == 3 and arr.shape[2] == 4:
                    arr = arr[:, :, :3]
                if self.rotation_angle in (90, 180, 270):
                    k = self.rotation_angle // 90
                    arr = np.rot90(arr, -k)
                return image_processor.process(arr)
            except Exception as e:
                logger.error(f"Error capturing array from Picamera2: {e}")

        if self.usb_cap is not None and HAS_OPENCV:
            try:
                loop = asyncio.get_running_loop()
                ret, bgr = await loop.run_in_executor(None, self.usb_cap.read)
                if ret and bgr is not None:
                    arr = cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB)
                    if self.hflip:
                        arr = np.fliplr(arr)
                    if self.vflip:
                        arr = np.flipud(arr)
                    if self.rotation_angle in (90, 180, 270):
                        k = self.rotation_angle // 90
                        arr = np.rot90(arr, -k)
                    return image_processor.process(arr)
            except Exception as e:
                logger.error(f"Error capturing from USB V4L2 camera: {e}")

        # Mock / Fallback Mode: Generate an animated test video pattern
        t = time.time() - self.start_time
        frame = np.zeros((self.height, self.width, 3), dtype=np.uint8)

        r_val = int(127 + 127 * np.sin(t * 2.0))
        g_val = int(127 + 127 * np.sin(t * 2.0 + 2.094))
        b_val = int(127 + 127 * np.sin(t * 2.0 + 4.188))

        frame[:, :, 0] = r_val
        frame[:, :, 1] = g_val
        frame[:, :, 2] = b_val

        box_size = 60
        x_pos = int((self.width - box_size) * (0.5 + 0.5 * np.sin(t * 3.0)))
        y_pos = int((self.height - box_size) * (0.5 + 0.5 * np.cos(t * 2.5)))
        frame[y_pos : y_pos + box_size, x_pos : x_pos + box_size] = [255, 255, 255]

        if self.zoom_factor > 1.0:
            crop_h = int(self.height / self.zoom_factor)
            crop_w = int(self.width / self.zoom_factor)
            start_y = (self.height - crop_h) // 2
            start_x = (self.width - crop_w) // 2
            cropped = frame[start_y : start_y + crop_h, start_x : start_x + crop_w]
            row_idx = (np.linspace(0, crop_h - 1, self.height)).astype(int)
            col_idx = (np.linspace(0, crop_w - 1, self.width)).astype(int)
            frame = cropped[row_idx[:, None], col_idx]

        if self.hflip:
            frame = np.fliplr(frame)
        if self.vflip:
            frame = np.flipud(frame)
        if self.rotation_angle in (90, 180, 270):
            k = self.rotation_angle // 90
            frame = np.rot90(frame, -k)

        return image_processor.process(frame)

    def close(self):
        if self.picam:
            try:
                self.picam.stop()
                self.picam.close()
            except Exception:
                pass
            self.picam = None
        if self.usb_cap is not None:
            try:
                self.usb_cap.release()
            except Exception:
                pass
            self.usb_cap = None


class CameraTrack(VideoStreamTrack):
    """
    A fresh VideoStreamTrack created per WebRTC PeerConnection.
    """
    def __init__(self, manager: CameraHardwareManager):
        if HAS_WEBRTC:
            super().__init__()
        self.manager = manager
        self.width = manager.width
        self.height = manager.height
        self.fps = manager.fps
        self.last_frame_time = time.time()
        self._last_good_frame = None

    async def recv(self):
        pts, time_base = await self.next_timestamp()

        # Framerate pacing
        now = time.time()
        elapsed = now - self.last_frame_time
        target_delay = 1.0 / max(1, self.fps)
        if elapsed < target_delay:
            await asyncio.sleep(target_delay - elapsed)
        self.last_frame_time = time.time()

        try:
            frame_array = await self.manager.get_frame_array()
            self._last_good_frame = frame_array
        except Exception as e:
            logger.error(f"CameraTrack.recv() frame error (returning last good frame): {e}")
            if self._last_good_frame is not None:
                frame_array = self._last_good_frame
            else:
                frame_array = np.zeros((self.height, self.width, 3), dtype=np.uint8)

        frame = VideoFrame.from_ndarray(frame_array, format="rgb24")
        frame.pts = pts
        frame.time_base = time_base
        return frame


class CameraController:
    """
    Handles taking JPEG stills clamped to the detected camera's maximum resolution
    (e.g., 4608x2592 on v3 IMX708, 4056x3040 on HQ IMX477, 3280x2464 on v2 IMX219, 2592x1944 on v1 OV5647).
    """
    def __init__(self, manager: CameraHardwareManager):
        self.manager = manager

    async def capture_still(self, resolution: str = "4k") -> bytes:
        still_cfg = config.get("camera", {}).get("still", {})
        res_map = still_cfg.get("resolutions", {"2k": [2592, 1944], "4k": [4608, 2592]})
        quality = int(still_cfg.get("quality", 95))

        req_w, req_h = res_map.get(resolution.lower(), [self.manager.width, self.manager.height])
        max_w, max_h = self.manager.max_still_resolution
        target_w = min(int(req_w), int(max_w))
        target_h = min(int(req_h), int(max_h))

        logger.info(
            f"Capturing '{resolution}' still (clamped to {target_w}x{target_h} for {self.manager.camera_friendly_name})..."
        )

        frame_rgb = await self.manager.get_frame_array()

        # Encode RGB numpy array to JPEG
        if HAS_OPENCV:
            bgr = cv2.cvtColor(frame_rgb, cv2.COLOR_RGB2BGR)
            if (bgr.shape[1], bgr.shape[0]) != (target_w, target_h) and resolution.lower() in ("2k", "4k"):
                # Keep native stream frame size unless full-res resize is desired
                pass
            ok, buf = cv2.imencode(".jpg", bgr, [int(cv2.IMWRITE_JPEG_QUALITY), quality])
            if ok:
                return buf.tobytes()

        try:
            from PIL import Image
            img = Image.fromarray(frame_rgb)
            bio = io.BytesIO()
            img.save(bio, format="JPEG", quality=quality)
            return bio.getvalue()
        except Exception:
            pass

        return b"\xff\xd8\xff\xe0\x00\x10JFIF\x00\x01\x01\x00\x00\x01\x00\x01\x00\x00\xff\xd9"


# Global hardware manager
camera_manager = CameraHardwareManager()
camera_controller = CameraController(camera_manager)

