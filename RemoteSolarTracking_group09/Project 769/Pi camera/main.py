#!/usr/bin/env python3
"""
Solar Tracker Pi Gateway & WebRTC Camera Server Daemon (Project 769)
Supports: Raspberry Pi Zero 2 W, Raspberry Pi 4, Raspberry Pi 5
Cameras:  Camera Module 3 (IMX708), HQ (IMX477), v2 (IMX219), v1 (OV5647), GS (IMX296)
Connects to Arduino Nano 33 BLE Sense ("SolarTracker-MCU"), streams filtered telemetry
and 14-channel AS7343 spectrum + flicker Hz, syncs RTC clock, logs CSVs, and serves
WebRTC video + DataChannel / WebSocket / REST APIs to the local PC Web Interface.
"""

import asyncio
import logging
import signal
import sys
from aiohttp import web

from solar_tracker.config import config
from solar_tracker.ble_relay import ble_relay
from solar_tracker.telemetry_logger import telemetry_logger
from solar_tracker.protocol import TelemetryData, SpectrumData
from solar_tracker.camera import camera_manager
from solar_tracker.signaling import init_app
from solar_tracker.webrtc import (
    broadcast_telemetry,
    broadcast_spectrum,
    broadcast_control,
    cleanup_pcs,
)

# Configure logging
log_level = getattr(logging, config["logging"].get("log_level", "INFO").upper(), logging.INFO)
logging.basicConfig(
    level=log_level,
    format="%(asctime)s [%(levelname)s] %(name)s: %(message)s",
    datefmt="%Y-%m-%d %H:%M:%S",
)
logger = logging.getLogger("SolarTrackerGateway")

_last_console_log_ts = 0.0


def on_telemetry(t: TelemetryData):
    global _last_console_log_ts
    # 1. Log to Pi CSV (if enabled)
    telemetry_logger.log_telemetry(t)

    # 2. Forward to connected PC clients (WebRTC DataChannel + WebSocket)
    broadcast_telemetry(t)

    # 3. Periodic console status line (~1 Hz throttle to keep journalctl clean)
    import time
    now = time.time()
    if now - _last_console_log_ts >= 1.0:
        _last_console_log_ts = now
        charging_str = "CHG" if t.is_charging else "---"
        ml_str = f" | ML: {t.ml_class_name}({t.ml_confidence*100:.0f}%)" if t.is_ml_valid else ""
        alerts_str = f" | Alerts: {','.join(t.error_messages)}" if t.error_messages else ""
        logger.info(
            f"[{t.timestamp_ms/1000.0:7.1f}s] Mode: {t.mode_name:14s} | "
            f"Panel(Pan/Tilt): {t.pan_deg:5.1f}°/{t.tilt_deg:4.1f}° | "
            f"Sun(Az/El): {t.sun_azimuth_deg:5.1f}°/{t.sun_elevation_deg:4.1f}° | "
            f"Temp: {t.panel_temp_c:4.1f}°C | Lux: {t.ambient_lux:6.0f} | "
            f"Batt: {t.battery_v:.2f}V ({charging_str}) | "
            f"Solar: {t.panel_v:4.2f}V {t.panel_ma:5.1f}mA {t.panel_mw:5.0f}mW"
            f"{ml_str}{alerts_str}"
        )


def on_spectrum(s: SpectrumData):
    # 1. Log to Pi CSV (if enabled)
    telemetry_logger.log_spectrum(s)

    # 2. Forward to connected PC clients (WebRTC DataChannel + WebSocket)
    broadcast_spectrum(s)

    sat = " [SATURATED]" if s.is_saturated else ""
    logger.debug(
        f"[AS7343] Gain: {s.gain_index}{sat} | Flicker: {s.flicker_hz}Hz | "
        f"F1: {s.raw_counts[0]}, F5: {s.raw_counts[4]}, F8: {s.raw_counts[7]}, NIR: {s.raw_counts[11]}"
    )


def on_connection_change(connected: bool, details: str):
    if connected:
        logger.info(f"==> BLE Gateway CONNECTED: {details}")
    else:
        logger.warning(f"==> BLE Gateway DISCONNECTED: {details}")

    broadcast_control({
        "type": "ble_connection",
        "connected": connected,
        "details": details,
    })


async def main():
    cam_status = camera_manager.get_status_dict()
    host = config.get("signaling", {}).get("host", "0.0.0.0")
    port = int(config.get("signaling", {}).get("port", 8080))

    logger.info("=================================================================")
    logger.info("   Dual-Axis Solar Tracker Pi BLE Gateway & WebRTC Camera Server ")
    logger.info("=================================================================")
    logger.info(f"Board Detected:    {cam_status['board']['model']} ({cam_status['board']['ram_mb']} MB RAM)")
    logger.info(f"Camera Detected:   {cam_status['friendly_name']} [{cam_status['backend']}]")
    logger.info(f"Stream Config:     {cam_status['stream_resolution'][0]}x{cam_status['stream_resolution'][1]} @ {cam_status['fps']} fps")
    logger.info(f"Target BLE MCU:    {config['ble']['device_name']} ({config['ble']['service_uuid']})")
    logger.info(f"WebRTC & WS HTTP:  http://{host}:{port}  (WebSocket: ws://{host}:{port}/ws)")
    logger.info("=================================================================")

    # Register BLE callbacks
    ble_relay.add_telemetry_callback(on_telemetry)
    ble_relay.add_spectrum_callback(on_spectrum)
    ble_relay.add_connection_callback(on_connection_change)

    # Start HTTP / WebRTC Signaling / WebSocket server (auto-search open port if default is busy)
    app = await init_app()
    runner = web.AppRunner(app)
    await runner.setup()

    site = None
    bound_port = port
    candidate_ports = []
    for p in (port, 8080, 8769, 8090, 5050, 0):
        if p not in candidate_ports:
            candidate_ports.append(p)

    for candidate_port in candidate_ports:
        try:
            site = web.TCPSite(runner, host, candidate_port)
            await site.start()
            # Retrieve actual OS-assigned port when candidate_port == 0
            if site._server and site._server.sockets:
                bound_port = site._server.sockets[0].getsockname()[1]
            else:
                bound_port = candidate_port
            break
        except OSError:
            continue

    logger.info(f"Signaling & WebSocket server listening on http://{host}:{bound_port} (ws://{host}:{bound_port}/ws)")

    # Setup signal handlers for graceful termination on POSIX systems (Pi Zero 2 W / Pi 4 / Pi 5)
    loop = asyncio.get_running_loop()
    if sys.platform != "win32":
        for sig in (signal.SIGINT, signal.SIGTERM):
            loop.add_signal_handler(sig, ble_relay.stop)

    try:
        await ble_relay.run()
    except asyncio.CancelledError:
        pass
    finally:
        logger.info("Shutting down Solar Tracker Gateway & WebRTC Camera Server...")
        ble_relay.stop()
        await cleanup_pcs()
        camera_manager.close()
        await runner.cleanup()
        logger.info("Gateway service stopped cleanly.")


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        logger.info("Terminated by user (Ctrl+C).")
