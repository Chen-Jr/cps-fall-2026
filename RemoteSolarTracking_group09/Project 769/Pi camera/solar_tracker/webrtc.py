"""
WebRTC PeerConnection, VideoStreamTrack, and DataChannel Manager for Project 769.
Forwards both:
  1. Raspberry Pi Camera video stream (v3 IMX708, HQ IMX477, v2 IMX219, v1 OV5647, GS IMX296)
  2. Arduino Nano 33 BLE Sense Rev2 filtered telemetry & 14-channel AS7343 spectral data
to the local PC Web Interface via WebRTC DataChannels (and parallel WebSocket broadcast hooks).
"""

import asyncio
import json
import logging
import time
from typing import Callable, List, Set

from .config import config
from .camera import CameraTrack, camera_manager, camera_controller, HAS_WEBRTC
from .image_proc import image_processor
from .ble_relay import ble_relay
from .telemetry_logger import telemetry_logger
from .protocol import TelemetryData, SpectrumData

if HAS_WEBRTC:
    from aiortc import RTCPeerConnection, RTCSessionDescription, RTCIceServer, RTCConfiguration

logger = logging.getLogger(__name__)

pcs: Set = set()
telemetry_channels: Set = set()   # DataChannels labeled 'telemetry' or 'env'
spectrum_channels: Set = set()    # DataChannels labeled 'spectrum'
control_channels: Set = set()     # DataChannels labeled 'control'

# External broadcast hooks (used by WebSocket /ws in signaling.py so PC can also receive via WS)
ws_broadcast_callbacks: List[Callable[[dict], None]] = []

DC_BUFFER_LIMIT = 128 * 1024  # 128 KB back-pressure guard


def register_ws_broadcaster(cb: Callable[[dict], None]):
    if cb not in ws_broadcast_callbacks:
        ws_broadcast_callbacks.append(cb)


def _notify_ws(payload_dict: dict):
    for cb in ws_broadcast_callbacks:
        try:
            cb(payload_dict)
        except Exception as e:
            logger.error(f"Error in WS broadcast callback: {e}")


def _send_to_channel_set(channels: Set, payload_str: str):
    to_remove = set()
    for ch in channels:
        if ch.readyState == "open":
            try:
                if hasattr(ch, "bufferedAmount") and ch.bufferedAmount and ch.bufferedAmount > DC_BUFFER_LIMIT:
                    continue
                ch.send(payload_str)
            except Exception as e:
                logger.error(f"Error sending on DataChannel '{ch.label}': {e}")
                to_remove.add(ch)
        elif ch.readyState == "closed":
            to_remove.add(ch)
    for ch in to_remove:
        channels.discard(ch)


def broadcast_telemetry(t: TelemetryData):
    """Broadcasts filtered 33BLE telemetry to WebRTC DataChannels and WebSocket clients."""
    msg = {
        "type": "telemetry",
        "data": t.to_dict(),
    }
    payload = json.dumps(msg)
    _send_to_channel_set(telemetry_channels, payload)
    _notify_ws(msg)


def broadcast_spectrum(s: SpectrumData):
    """Broadcasts 14-channel AS7343 spectrum + flicker_hz to WebRTC DataChannels and WebSocket clients."""
    msg = {
        "type": "spectrum",
        "data": s.to_dict(),
    }
    payload = json.dumps(msg)
    _send_to_channel_set(spectrum_channels, payload)
    _send_to_channel_set(telemetry_channels, payload)
    _notify_ws(msg)


def broadcast_control(msg_dict: dict):
    """Push a JSON notification to all connected WebRTC control channels and WebSocket clients."""
    payload = json.dumps(msg_dict)
    _send_to_channel_set(control_channels, payload)
    _notify_ws(msg_dict)


def get_full_system_status() -> dict:
    """Returns combined status of Pi hardware, camera, BLE link, latest telemetry/spectrum, and logger."""
    return {
        "type": "status",
        "camera": camera_manager.get_status_dict(),
        "ble": ble_relay.get_status_dict(),
        "logging": {
            "enabled": telemetry_logger.enabled,
            "telemetry_csv": telemetry_logger.csv_telem_path,
            "spectrum_csv": telemetry_logger.csv_spec_path,
        },
    }


def dispatch_control_command(data: dict) -> dict:
    """
    Unified command dispatcher for both Camera and SolarTracker 33BLE commands.
    Can be called from WebRTC 'control' DataChannel, WebSocket '/ws', or HTTP REST endpoints.
    """
    cmd = str(data.get("cmd", "")).strip()
    if not cmd:
        return {"status": "error", "msg": "Missing 'cmd' field"}

    if cmd == "ping":
        return {"status": "pong"}

    if cmd == "get_status":
        return get_full_system_status()

    logger.info(f"Dispatching control command: {cmd} | params={data}")

    # -------------------------------------------------------------------------
    # 1. Camera & Image Processing Commands (Pi Camera v3 / HQ / v2 / v1 / GS)
    # -------------------------------------------------------------------------
    if cmd == "set_focus":
        camera_manager.set_focus(data.get("mode", "auto"), data.get("lens_position"))
        return {"status": "ok", "cmd": "set_focus", "has_autofocus": camera_manager.has_autofocus}

    elif cmd == "trigger_af":
        camera_manager.trigger_af()
        return {"status": "ok", "cmd": "trigger_af", "has_autofocus": camera_manager.has_autofocus}

    elif cmd == "set_zoom":
        camera_manager.set_zoom(data.get("factor", 1.0))
        return {"status": "ok", "cmd": "set_zoom", "factor": camera_manager.zoom_factor}

    elif cmd == "set_rotation":
        camera_manager.set_rotation(
            data.get("angle", 0),
            data.get("hflip", False),
            data.get("vflip", False),
        )
        return {"status": "ok", "cmd": "set_rotation"}

    elif cmd == "set_dof":
        camera_manager.set_dof(
            data.get("enabled", False),
            data.get("aperture", 2.8),
            data.get("focus_distance", 1.0),
            data.get("blur", 2.0),
        )
        return {"status": "ok", "cmd": "set_dof"}

    elif cmd == "reset_controls":
        camera_manager.reset_controls()
        image_processor.update_config({
            "enabled": True,
            "engine": "webgl",
            "color_space": "RGB",
            "filter": {"type": "none"},
            "fx": {"pseudocolor": "none"},
        })
        return {"status": "ok", "cmd": "reset_controls"}

    elif cmd == "set_image_proc":
        image_processor.update_config(data)
        return {"status": "ok", "cmd": "set_image_proc"}

    elif cmd == "restart_camera":
        loop = asyncio.get_running_loop()
        loop.run_in_executor(None, camera_manager.restart)
        return {"status": "ok", "cmd": "restart_camera"}

    # -------------------------------------------------------------------------
    # 2. SolarTracker Arduino Nano 33 BLE Sense Commands (GATT Write)
    # -------------------------------------------------------------------------
    elif cmd in ("set_tracker_mode", "mode"):
        mode_arg = data.get("mode", data.get("mode_id", "HYBRID"))
        ble_relay.set_mode(mode_arg)
        return {"status": "ok", "cmd": cmd, "mode": mode_arg}

    elif cmd in ("set_manual_angles", "angles"):
        pan = float(data.get("pan", data.get("pan_deg", 90.0)))
        tilt = float(data.get("tilt", data.get("tilt_deg", 45.0)))
        ble_relay.set_manual_angles(pan, tilt)
        return {"status": "ok", "cmd": cmd, "pan": pan, "tilt": tilt}

    elif cmd in ("calibrate_imu", "cal"):
        ble_relay.calibrate_imu()
        return {"status": "ok", "cmd": cmd}

    elif cmd in ("toggle_optical", "optical"):
        enable = bool(data.get("enable", True))
        ble_relay.toggle_optical_trim(enable)
        return {"status": "ok", "cmd": cmd, "enable": enable}

    elif cmd in ("toggle_thermal", "thermal"):
        enable = bool(data.get("enable", True))
        ble_relay.toggle_thermal_derate(enable)
        return {"status": "ok", "cmd": cmd, "enable": enable}

    elif cmd in ("toggle_step_hold", "step_hold"):
        enable = bool(data.get("enable", True))
        ble_relay.toggle_step_hold(enable)
        return {"status": "ok", "cmd": cmd, "enable": enable}

    elif cmd in ("run_homing", "home"):
        ble_relay.run_homing()
        return {"status": "ok", "cmd": cmd}

    elif cmd in ("toggle_demo_mode", "demo_mode", "demo"):
        enable = bool(data.get("enable", True))
        ble_relay.toggle_demo_mode(enable)
        return {"status": "ok", "cmd": cmd, "enable": enable}

    elif cmd in ("set_yaw_180_mode", "yaw_180_mode", "yaw_mode"):
        enable = bool(data.get("enable", False))
        ble_relay.set_yaw_180_mode(enable)
        return {"status": "ok", "cmd": cmd, "yaw_180_mode": enable}

    elif cmd in ("set_pan_inverted", "pan_invert", "invert_pan"):
        invert = bool(data.get("invert", data.get("enable", False)))
        ble_relay.set_pan_inverted(invert)
        return {"status": "ok", "cmd": cmd, "pan_inverted": invert}

    elif cmd in ("set_rtc_datetime", "set_rtc"):
        import datetime
        dt_str = data.get("datetime", "")
        dt = None
        if dt_str:
            try:
                dt = datetime.datetime.fromisoformat(str(dt_str))
            except ValueError:
                return {"status": "error", "cmd": cmd, "msg": f"Invalid ISO datetime: {dt_str}"}
        elif "year" in data:
            try:
                dt = datetime.datetime(
                    int(data.get("year", 2026)),
                    int(data.get("month", 1)),
                    int(data.get("day", 1)),
                    int(data.get("hour", 12)),
                    int(data.get("minute", 0)),
                    int(data.get("second", 0)),
                )
            except ValueError as e:
                return {"status": "error", "cmd": cmd, "msg": str(e)}
        else:
            dt = datetime.datetime.now()

        ble_relay.set_custom_rtc_time(dt)
        return {
            "status": "ok",
            "cmd": cmd,
            "rtc_datetime": dt.strftime("%Y-%m-%d %H:%M:%S"),
        }

    elif cmd in ("recover_i2c", "reset_i2c"):
        ble_relay.recover_i2c_bus()
        return {"status": "ok", "cmd": cmd}

    elif cmd == "sync_rtc":
        if ble_relay._loop is not None:
            asyncio.run_coroutine_threadsafe(ble_relay.sync_rtc_time(force=True), ble_relay._loop)
        return {"status": "ok", "cmd": "sync_rtc"}

    elif cmd == "restart_ble":
        ble_relay.trigger_restart()
        return {"status": "ok", "cmd": "restart_ble"}

    # -------------------------------------------------------------------------
    # 3. Pi-Side CSV Logging Control
    # -------------------------------------------------------------------------
    elif cmd == "set_pi_logging":
        enable = bool(data.get("enable", True))
        telemetry_logger.set_enabled(enable)
        return {"status": "ok", "cmd": "set_pi_logging", "enable": enable}

    return {"status": "error", "cmd": cmd, "msg": f"Unknown command: {cmd}"}


def create_rtc_configuration():
    ice_servers = []
    for stun in config.get("ice", {}).get("stun_servers", []):
        ice_servers.append(RTCIceServer(urls=[stun]))

    for turn in config.get("ice", {}).get("turn_servers", []):
        ice_servers.append(
            RTCIceServer(
                urls=[turn.get("url")],
                username=turn.get("username"),
                credential=turn.get("credential"),
            )
        )
    return RTCConfiguration(iceServers=ice_servers)


async def cleanup_stale_pcs():
    stale = [p for p in list(pcs) if p.connectionState in ("closed", "failed")]
    for p in stale:
        try:
            await p.close()
        except Exception:
            pass
        pcs.discard(p)
    if stale:
        logger.info(f"Cleaned up {len(stale)} stale peer connection(s). Active connections: {len(pcs)}")


async def handle_capture(channel, resolution: str = "4k"):
    jpeg_bytes = await camera_controller.capture_still(resolution)
    channel.send(json.dumps({
        "type": "capture_result",
        "resolution": resolution,
        "size": len(jpeg_bytes),
        "camera": camera_manager.camera_friendly_name,
    }))
    channel.send(jpeg_bytes)


async def create_peer_connection():
    if not HAS_WEBRTC:
        raise RuntimeError("aiortc is not installed. Run ./install.sh or pip install aiortc av")

    await cleanup_stale_pcs()
    rtc_config = create_rtc_configuration()
    pc = RTCPeerConnection(configuration=rtc_config)
    pcs.add(pc)

    _disconnect_time = {"ts": None}

    @pc.on("connectionstatechange")
    async def on_connectionstatechange():
        state = pc.connectionState
        logger.info(f"WebRTC Connection state is {state}")
        if state == "connected":
            _disconnect_time["ts"] = None
        elif state == "disconnected":
            _disconnect_time["ts"] = time.time()
            logger.warning("Peer disconnected — starting 15s grace period for ICE recovery.")
            await asyncio.sleep(15)
            if pc.connectionState == "disconnected" and _disconnect_time["ts"] is not None:
                logger.warning("Peer did not recover after 15s grace period. Closing.")
                try:
                    await pc.close()
                except Exception:
                    pass
                pcs.discard(pc)
        elif state in ("failed", "closed"):
            _disconnect_time["ts"] = None
            try:
                await pc.close()
            except Exception:
                pass
            pcs.discard(pc)
            await cleanup_stale_pcs()

    # Add video track (instantiated fresh for each peer connection)
    video_track = CameraTrack(camera_manager)
    pc.addTrack(video_track)

    @pc.on("datachannel")
    def on_datachannel(channel):
        logger.info(f"WebRTC DataChannel '{channel.label}' opened")

        if channel.label == "control":
            control_channels.add(channel)
            # Push initial hardware & BLE status snapshot on open
            try:
                channel.send(json.dumps(get_full_system_status()))
            except Exception:
                pass

            @channel.on("close")
            def on_control_close():
                control_channels.discard(channel)

            @channel.on("message")
            def on_message(message):
                try:
                    data = json.loads(message)
                    cmd = data.get("cmd")
                    if cmd == "capture":
                        asyncio.ensure_future(handle_capture(channel, data.get("resolution", "4k")))
                        return
                    resp = dispatch_control_command(data)
                    channel.send(json.dumps(resp))
                except Exception as e:
                    logger.error(f"Error handling control DataChannel message: {e}")

        elif channel.label in ("telemetry", "env"):
            telemetry_channels.add(channel)
            if ble_relay.latest_telemetry:
                try:
                    channel.send(json.dumps({"type": "telemetry", "data": ble_relay.latest_telemetry.to_dict()}))
                except Exception:
                    pass

            @channel.on("close")
            def on_telem_close():
                telemetry_channels.discard(channel)

        elif channel.label == "spectrum":
            spectrum_channels.add(channel)
            if ble_relay.latest_spectrum:
                try:
                    channel.send(json.dumps({"type": "spectrum", "data": ble_relay.latest_spectrum.to_dict()}))
                except Exception:
                    pass

            @channel.on("close")
            def on_spec_close():
                spectrum_channels.discard(channel)

    return pc


async def wait_for_ice_complete(pc):
    while pc.iceGatheringState != "complete":
        await asyncio.sleep(0.05)


async def handle_offer(sdp: str, type_: str) -> dict:
    await cleanup_stale_pcs()
    offer = RTCSessionDescription(sdp, type_)
    pc = await create_peer_connection()
    await pc.setRemoteDescription(offer)

    answer = await pc.createAnswer()
    await pc.setLocalDescription(answer)

    try:
        await asyncio.wait_for(
            asyncio.create_task(wait_for_ice_complete(pc)),
            timeout=5.0,
        )
    except asyncio.TimeoutError:
        logger.warning("ICE candidate gathering timed out on Pi (5s), proceeding with available candidates.")

    return {
        "sdp": pc.localDescription.sdp,
        "type": pc.localDescription.type,
    }


async def cleanup_pcs():
    coros = [pc.close() for pc in list(pcs)]
    if coros:
        await asyncio.gather(*coros, return_exceptions=True)
    pcs.clear()

