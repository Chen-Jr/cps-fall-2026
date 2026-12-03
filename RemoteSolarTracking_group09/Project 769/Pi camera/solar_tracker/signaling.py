"""
HTTP Signaling, WebSocket Data Stream, and REST Control Server for Project 769.
Provides multiple ways for the PC Web Interface to receive & save data:
  1. WebRTC Signaling (`POST /api/offer`) -> VideoTrack + DataChannels (`telemetry`, `spectrum`, `control`)
  2. WebSocket Stream (`GET /ws`)         -> Live JSON stream of 33BLE telemetry + spectrum + bidirectional control
  3. HTTP REST APIs (`/api/status`, `/api/control`, `/api/tracker/command`, `/api/capture`, `/api/logs/*`)
     so the PC side can view, control, and save snapshots/CSVs anytime.
"""

import asyncio
import datetime
import json
import logging
import os
from typing import Set
from aiohttp import web, WSMsgType

from .webrtc import (
    handle_offer,
    dispatch_control_command,
    get_full_system_status,
    register_ws_broadcaster,
)
from .camera import camera_manager, camera_controller
from .ble_relay import ble_relay
from .telemetry_logger import telemetry_logger

logger = logging.getLogger(__name__)

ws_clients: Set[web.WebSocketResponse] = set()


def _broadcast_to_websockets(msg_dict: dict):
    if not ws_clients:
        return
    payload = json.dumps(msg_dict)
    dead = set()
    for ws in list(ws_clients):
        if ws.closed:
            dead.add(ws)
            continue
        try:
            asyncio.ensure_future(ws.send_str(payload))
        except Exception:
            dead.add(ws)
    for ws in dead:
        ws_clients.discard(ws)


# Register WebSocket broadcaster with webrtc/ble_relay pipeline
register_ws_broadcaster(_broadcast_to_websockets)


@web.middleware
async def cors_middleware(request, handler):
    if request.method == "OPTIONS":
        response = web.Response(status=204)
    else:
        response = await handler(request)

    response.headers["Access-Control-Allow-Origin"] = "*"
    response.headers["Access-Control-Allow-Methods"] = "GET, POST, OPTIONS"
    response.headers["Access-Control-Allow-Headers"] = "Content-Type"
    return response


async def offer_handler(request: web.Request) -> web.Response:
    """WebRTC SDP Offer -> Answer negotiation endpoint."""
    try:
        params = await request.json()
        sdp = params.get("sdp")
        type_ = params.get("type")
        answer = await handle_offer(sdp, type_)
        return web.json_response(answer)
    except Exception as e:
        logger.error(f"Failed to handle WebRTC offer: {e}", exc_info=True)
        return web.json_response({"status": "error", "message": str(e)}, status=500)


async def websocket_handler(request: web.Request) -> web.WebSocketResponse:
    """
    Parallel WebSocket transport (/ws) for streaming 33BLE telemetry & spectrum
    and sending camera/tracker commands without relying solely on WebRTC DataChannels.
    """
    ws = web.WebSocketResponse(heartbeat=20.0)
    await ws.prepare(request)
    ws_clients.add(ws)
    logger.info(f"WebSocket client connected ({request.remote}). Total WS clients: {len(ws_clients)}")

    # Send initial full status + latest telemetry & spectrum immediately
    try:
        await ws.send_str(json.dumps(get_full_system_status()))
    except Exception:
        pass

    try:
        async for msg in ws:
            if msg.type == WSMsgType.TEXT:
                try:
                    data = json.loads(msg.data)
                    if data.get("cmd") == "capture":
                        res = data.get("resolution", "4k")
                        jpeg_bytes = await camera_controller.capture_still(res)
                        await ws.send_str(json.dumps({
                            "type": "capture_result",
                            "resolution": res,
                            "size": len(jpeg_bytes),
                            "camera": camera_manager.camera_friendly_name,
                        }))
                        await ws.send_bytes(jpeg_bytes)
                    else:
                        resp = dispatch_control_command(data)
                        await ws.send_str(json.dumps(resp))
                except Exception as e:
                    await ws.send_str(json.dumps({"status": "error", "message": str(e)}))
            elif msg.type == WSMsgType.ERROR:
                logger.warning(f"WebSocket closed with exception {ws.exception()}")
    finally:
        ws_clients.discard(ws)
        logger.info(f"WebSocket client disconnected. Total WS clients: {len(ws_clients)}")

    return ws


async def status_handler(request: web.Request) -> web.Response:
    """GET /api/status — returns board, camera, BLE status, latest telemetry, and latest spectrum."""
    return web.json_response(get_full_system_status())


async def control_handler(request: web.Request) -> web.Response:
    """POST /api/control or /api/tracker/command — unified HTTP command endpoint."""
    try:
        data = await request.json()
        resp = dispatch_control_command(data)
        status_code = 200 if resp.get("status") in ("ok", "pong") or resp.get("type") == "status" else 400
        return web.json_response(resp, status=status_code)
    except Exception as e:
        logger.error(f"control_handler error: {e}")
        return web.json_response({"status": "error", "message": str(e)}, status=500)


async def capture_handler(request: web.Request) -> web.Response:
    """GET or POST /api/capture — captures a JPEG snapshot and returns binary image for saving on PC."""
    try:
        resolution = request.query.get("resolution", "4k")
        if request.method == "POST":
            try:
                body = await request.json()
                resolution = body.get("resolution", resolution)
            except Exception:
                pass
        jpeg_bytes = await camera_controller.capture_still(resolution)
        ts_str = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
        filename = f"solar_tracker_{resolution}_{ts_str}.jpg"
        return web.Response(
            body=jpeg_bytes,
            content_type="image/jpeg",
            headers={"Content-Disposition": f'attachment; filename="{filename}"'},
        )
    except Exception as e:
        logger.error(f"capture_handler error: {e}")
        return web.json_response({"status": "error", "message": str(e)}, status=500)


async def download_telemetry_csv_handler(request: web.Request) -> web.Response:
    """GET /api/logs/telemetry — downloads the Pi's telemetry CSV log file to the PC."""
    path = os.path.abspath(telemetry_logger.csv_telem_path)
    if not os.path.exists(path):
        return web.json_response({"status": "error", "message": "Telemetry CSV log does not exist yet."}, status=404)
    telemetry_logger.mark_downloaded("telemetry")
    return web.FileResponse(
        path,
        headers={"Content-Disposition": 'attachment; filename="telemetry.csv"'},
    )


async def download_spectrum_csv_handler(request: web.Request) -> web.Response:
    """GET /api/logs/spectrum — downloads the Pi's AS7343 spectrum CSV log file to the PC."""
    path = os.path.abspath(telemetry_logger.csv_spec_path)
    if not os.path.exists(path):
        return web.json_response({"status": "error", "message": "Spectrum CSV log does not exist yet."}, status=404)
    telemetry_logger.mark_downloaded("spectrum")
    return web.FileResponse(
        path,
        headers={"Content-Disposition": 'attachment; filename="spectrum.csv"'},
    )


async def restart_camera_handler(request: web.Request) -> web.Response:
    """POST /api/restart_camera — reinitializes Picamera2 hardware without dropping service."""
    try:
        loop = asyncio.get_running_loop()
        await loop.run_in_executor(None, camera_manager.restart)
        return web.json_response({
            "status": "ok",
            "message": "Camera hardware restarted",
            "camera": camera_manager.get_status_dict(),
        })
    except Exception as e:
        logger.error(f"restart_camera_handler error: {e}")
        return web.json_response({"status": "error", "message": str(e)}, status=500)


async def restart_ble_handler(request: web.Request) -> web.Response:
    """POST /api/restart_ble — triggers BLE Relay reconnection to SolarTracker-MCU."""
    try:
        ble_relay.trigger_restart()
        return web.json_response({"status": "ok", "message": "BLE Relay restart triggered"})
    except Exception as e:
        logger.error(f"restart_ble_handler error: {e}")
        return web.json_response({"status": "error", "message": str(e)}, status=500)


async def init_app() -> web.Application:
    app = web.Application(middlewares=[cors_middleware])

    # WebRTC SDP signaling & global CORS preflight
    app.router.add_route("OPTIONS", "/{tail:.*}", offer_handler)
    app.router.add_post("/api/offer", offer_handler)

    # WebSocket real-time telemetry/spectrum stream & control
    app.router.add_get("/ws", websocket_handler)

    # REST status, control, still capture & CSV log download endpoints
    app.router.add_get("/api/status", status_handler)
    app.router.add_post("/api/control", control_handler)
    app.router.add_post("/api/tracker/command", control_handler)
    app.router.add_get("/api/capture", capture_handler)
    app.router.add_post("/api/capture", capture_handler)
    app.router.add_get("/api/logs/telemetry", download_telemetry_csv_handler)
    app.router.add_get("/api/logs/spectrum", download_spectrum_csv_handler)
    app.router.add_post("/api/restart_camera", restart_camera_handler)
    app.router.add_post("/api/restart_ble", restart_ble_handler)

    # Static file serving for built-in test client (web/)
    web_dir = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "web")
    if os.path.exists(web_dir):
        app.router.add_static("/", web_dir, show_index=True)

    return app

