"""
BLE Relay & Client Service for Arduino Nano 33 BLE Sense
Matches PiCamera / EnvMonitor architecture with async Bleak connection,
auto-reconnect, dynamic GATT subscription, and mock fallback.
"""

import asyncio
import datetime
import logging
import math
import time
from typing import Callable, List, Optional, Union

from .config import config
from .protocol import (
    CommandId,
    SPECTRUM_CHANNEL_NAMES,
    SpectrumData,
    TelemetryData,
    TrackingMode,
    decode_spectrum_packet,
    decode_telemetry_packet,
    encode_command,
    encode_timesync_payload,
)

logger = logging.getLogger(__name__)

# Try to import Bleak; enable MOCK mode if running on unsupported platform or if missing
try:
    from bleak import BleakClient, BleakScanner
    HAS_BLEAK = True
except ImportError:
    HAS_BLEAK = False
    logger.warning("bleak not installed. Running BLE Relay in MOCK mode.")


class BLERelay:
    def __init__(self, cfg: Optional[dict] = None):
        self.cfg = cfg or config["ble"]
        self.device_name = self.cfg.get("device_name", "SolarTracker-MCU")
        self.service_uuid = self.cfg.get("service_uuid", "19b10000-e8f2-537e-4f6c-d104768a1214")
        self.char_telemetry_uuid = self.cfg.get("char_telemetry_uuid", "19b10001-e8f2-537e-4f6c-d104768a1214")
        self.char_control_uuid = self.cfg.get("char_control_uuid", "19b10002-e8f2-537e-4f6c-d104768a1214")
        self.char_timesync_uuid = self.cfg.get("char_timesync_uuid", "19b10003-e8f2-537e-4f6c-d104768a1214")
        self.char_spectrum_uuid = self.cfg.get("char_spectrum_uuid", "19b10004-e8f2-537e-4f6c-d104768a1214")

        self.scan_timeout = float(self.cfg.get("scan_timeout", 10.0))
        self.reconnect_interval = float(self.cfg.get("reconnect_interval", 5.0))
        self.auto_sync_rtc = bool(self.cfg.get("auto_sync_rtc", True))
        self.rtc_sync_interval = float(self.cfg.get("rtc_sync_interval_sec", 3600.0))

        self.running = False
        self.restart_requested = False
        self._client: Optional[BleakClient] = None
        self._cmd_queue: List[bytes] = []
        self._loop: Optional[asyncio.AbstractEventLoop] = None
        self._last_rtc_sync: float = 0.0
        self.connection_details: str = "Not connected"
        self.connected_address: Optional[str] = None
        self.demo_mode_active: bool = False
        self.yaw_180_mode: bool = False
        self.pan_inverted: bool = False
        self.last_rtc_set_str: Optional[str] = None

        # Cached latest telemetry states
        self.latest_telemetry: Optional[TelemetryData] = None
        self.latest_spectrum: Optional[SpectrumData] = None

        # Registered listeners
        self._telemetry_callbacks: List[Callable[[TelemetryData], None]] = []
        self._spectrum_callbacks: List[Callable[[SpectrumData], None]] = []
        self._connection_callbacks: List[Callable[[bool, str], None]] = []

    def is_connected(self) -> bool:
        if not HAS_BLEAK:
            return self.running
        return self._client is not None and self._client.is_connected

    def get_status_dict(self) -> dict:
        return {
            "connected": self.is_connected(),
            "mock_mode": not HAS_BLEAK,
            "device_name": self.device_name,
            "address": self.connected_address,
            "details": self.connection_details,
            "telemetry": self.latest_telemetry.to_dict() if self.latest_telemetry else None,
            "spectrum": self.latest_spectrum.to_dict() if self.latest_spectrum else None,
        }

    def add_telemetry_callback(self, cb: Callable[[TelemetryData], None]):
        if cb not in self._telemetry_callbacks:
            self._telemetry_callbacks.append(cb)

    def add_spectrum_callback(self, cb: Callable[[SpectrumData], None]):
        if cb not in self._spectrum_callbacks:
            self._spectrum_callbacks.append(cb)

    def add_connection_callback(self, cb: Callable[[bool, str], None]):
        if cb not in self._connection_callbacks:
            self._connection_callbacks.append(cb)

    def trigger_restart(self):
        logger.info("Triggering BLE Relay reconnection/restart...")
        self.restart_requested = True

    def stop(self):
        self.running = False
        self.restart_requested = True
        logger.info("BLE Relay stop requested.")

    def _notify_connection_status(self, connected: bool, details: str):
        self.connection_details = details
        for cb in self._connection_callbacks:
            try:
                cb(connected, details)
            except Exception as e:
                logger.error(f"Error in connection callback: {e}")

    # =========================================================================
    # COMMAND WRITING METHODS
    # =========================================================================

    def send_command(self, payload: bytes):
        """
        Thread-safely dispatches or queues a command payload to be written to controlChar.
        Safe to call from any thread or synchronous UI callback.
        """
        self._cmd_queue.append(payload)
        if self._client is not None and self._client.is_connected and self._loop is not None:
            try:
                self._loop.call_soon_threadsafe(
                    self._loop.create_task, self._write_queued_command(payload)
                )
                if self._cmd_queue and self._cmd_queue[-1] == payload:
                    self._cmd_queue.pop()
            except RuntimeError:
                pass

    async def _write_queued_command(self, payload: bytes):
        if self._client is None or not self._client.is_connected:
            logger.warning(f"BLE CMD: Cannot send payload {payload.hex()} - client not connected.")
            return

        try:
            await self._client.write_gatt_char(
                self.char_control_uuid,
                payload,
                response=True
            )
            logger.info(f"BLE CMD: Successfully wrote command payload: {payload.hex()}")
        except Exception as e:
            logger.error(f"BLE CMD: Failed to write command {payload.hex()}: {e}")

    def set_mode(self, mode: Union[TrackingMode, int, str]):
        if isinstance(mode, str):
            mode_upper = mode.strip().upper()
            mode_map = {m.name: m.value for m in TrackingMode}
            if mode_upper in mode_map:
                mode_val = mode_map[mode_upper]
            else:
                mode_val = int(mode_upper)
        else:
            mode_val = int(mode)
        cmd_bytes = encode_command(CommandId.CMD_SET_MODE, mode_val)
        logger.info(f"Command: Set tracking mode -> {TrackingMode(mode_val).name}")
        self.send_command(cmd_bytes)

    def set_manual_angles(self, pan_deg: float, tilt_deg: float):
        cmd_bytes = encode_command(CommandId.CMD_MANUAL_ANGLES, pan_deg, tilt_deg)
        logger.info(f"Command: Manual angles -> Pan: {pan_deg:.1f} deg, Tilt: {tilt_deg:.1f} deg")
        self.send_command(cmd_bytes)

    def calibrate_imu(self):
        cmd_bytes = encode_command(CommandId.CMD_CALIBRATE_IMU)
        logger.info("Command: Zero-calibrate IMU Attitude")
        self.send_command(cmd_bytes)

    def toggle_optical_trim(self, enable: bool):
        cmd_bytes = encode_command(CommandId.CMD_TOGGLE_OPTICAL, enable)
        logger.info(f"Command: Toggle optical trim -> {'Enabled' if enable else 'Disabled'}")
        self.send_command(cmd_bytes)

    def toggle_thermal_derate(self, enable: bool):
        cmd_bytes = encode_command(CommandId.CMD_TOGGLE_THERMAL, enable)
        logger.info(f"Command: Toggle thermal derating -> {'Enabled' if enable else 'Disabled'}")
        self.send_command(cmd_bytes)

    def recover_i2c_bus(self):
        cmd_bytes = encode_command(CommandId.CMD_RECOVER_I2C)
        logger.info("Command: Trigger I2C bus clock-toggling recovery")
        self.send_command(cmd_bytes)

    def toggle_step_hold(self, enable: bool):
        cmd_bytes = encode_command(CommandId.CMD_STEP_HOLD, enable)
        logger.info(f"Command: Toggle Step-and-Hold -> {'Enabled' if enable else 'Disabled'}")
        self.send_command(cmd_bytes)

    def run_homing(self):
        cmd_bytes = encode_command(CommandId.CMD_RUN_HOMING)
        logger.info("Command: Trigger safe startup homing & compass yaw commissioning")
        self.send_command(cmd_bytes)

    def toggle_demo_mode(self, enable: bool):
        self.demo_mode_active = bool(enable)
        cmd_bytes = encode_command(CommandId.CMD_DEMO_MODE, self.demo_mode_active)
        logger.info(f"Command: Toggle Phase 11 Demo Mode -> {'ACTIVE' if self.demo_mode_active else 'STOPPED (Normal)'}")
        self.send_command(cmd_bytes)

    def set_yaw_180_mode(self, enable: bool):
        self.yaw_180_mode = bool(enable)
        cmd_bytes = encode_command(CommandId.CMD_YAW_RANGE_MODE, self.yaw_180_mode)
        logger.info(f"Command: Set Yaw Range Mode -> {'180-deg (1:1 Direct + Flip)' if self.yaw_180_mode else '360-deg (1:2 Gear)'}")
        self.send_command(cmd_bytes)

    def set_pan_inverted(self, invert: bool):
        self.pan_inverted = bool(invert)
        cmd_bytes = encode_command(CommandId.CMD_PAN_INVERT, self.pan_inverted)
        logger.info(f"Command: Set Pan Servo Direction -> {'INVERTED (CCW->CW)' if self.pan_inverted else 'NORMAL (CW)'}")
        self.send_command(cmd_bytes)

    def set_custom_rtc_time(self, dt: datetime.datetime):
        """
        Thread-safely writes a custom or user-entered datetime to the MCU's DS3231/DS1302 RTC
        via char_timesync_uuid (19b10003-...).
        """
        self._last_rtc_sync = time.time()
        self.last_rtc_set_str = dt.strftime("%Y-%m-%d %H:%M:%S")
        payload = encode_timesync_payload(dt)
        logger.info(f"Command: Set MCU RTC clock -> {self.last_rtc_set_str} (payload={payload.hex()})")

        if self._client is not None and self._client.is_connected and self._loop is not None:
            try:
                self._loop.call_soon_threadsafe(
                    self._loop.create_task, self._write_timesync_payload(payload, self.last_rtc_set_str)
                )
            except RuntimeError:
                pass

    async def _write_timesync_payload(self, payload: bytes, label: str):
        if self._client is None or not self._client.is_connected:
            logger.warning(f"[RTC SET] Cannot write RTC time ({label}) - client not connected.")
            return
        try:
            await self._client.write_gatt_char(self.char_timesync_uuid, payload, response=True)
            logger.info(f"[RTC SET] Successfully updated MCU RTC to: {label}")
        except Exception as e:
            logger.error(f"[RTC SET] Failed to update MCU RTC: {e}")

    async def sync_rtc_time(self, force: bool = False):
        """
        Sends local Pi system time (synchronized via NTP) to the DS3231/DS1302 on the MCU.
        """
        now_ts = time.time()
        if not force and (now_ts - self._last_rtc_sync < self.rtc_sync_interval):
            return

        if not self._client or not self._client.is_connected:
            return

        dt = datetime.datetime.now()
        payload = encode_timesync_payload(dt)

        try:
            await self._client.write_gatt_char(
                self.char_timesync_uuid,
                payload,
                response=True
            )
            self._last_rtc_sync = now_ts
            logger.info(f"[RTC SYNC] Synced MCU clock to Pi time: {dt.strftime('%Y-%m-%d %H:%M:%S')}")
        except Exception as e:
            logger.error(f"[RTC SYNC] Failed to sync RTC time: {e}")

    # =========================================================================
    # MAIN RELAY LOOP & NOTIFICATION DISPATCH
    # =========================================================================

    async def run(self):
        """
        Main lifecycle loop. Connects to the Nano 33 BLE Sense,
        subscribes to telemetry & spectral streams, handles commands, and auto-reconnects.
        """
        self._loop = asyncio.get_running_loop()
        self.running = True
        logger.info(f"Starting Solar Tracker BLE Relay. Target: '{self.device_name}', Service: '{self.service_uuid}'")

        if not HAS_BLEAK:
            await self._run_mock_loop()
            return

        while self.running:
            self.restart_requested = False
            self._client = None
            self.connected_address = None
            try:
                logger.info(f"Scanning for '{self.device_name}' (timeout: {self.scan_timeout}s)...")
                discovered = await BleakScanner.discover(timeout=self.scan_timeout, return_adv=True)

                target_device = None
                target_adv = None

                clean_svc = self.service_uuid.lower().replace("-", "")

                for addr, (dev, adv) in discovered.items():
                    d_name = (dev.name or "").lower()
                    loc_name = (adv.local_name or "").lower()
                    t_name = self.device_name.lower()

                    name_match = (t_name in d_name) or (t_name in loc_name)

                    uuid_match = False
                    if adv.service_uuids:
                        for s_uuid in adv.service_uuids:
                            if clean_svc in s_uuid.lower().replace("-", ""):
                                uuid_match = True
                                break

                    if name_match or uuid_match:
                        target_device = dev
                        target_adv = adv
                        break

                if not target_device:
                    logger.debug(f"Target '{self.device_name}' not found. Retrying in {self.reconnect_interval}s...")
                    self._notify_connection_status(False, "Device not found during scan")
                    await asyncio.sleep(self.reconnect_interval)
                    continue

                disp_name = target_device.name or target_adv.local_name or "SolarTracker-MCU"
                logger.info(f"Found target '{disp_name}' [{target_device.address}]. Connecting...")

                async with BleakClient(target_device) as client:
                    self._client = client
                    self.connected_address = target_device.address
                    logger.info(f"Connected to {disp_name}! Negotiating MTU and GATT services...")
                    self._notify_connection_status(True, f"Connected to {disp_name} ({target_device.address})")

                    # Synchronize RTC time immediately upon connection
                    if self.auto_sync_rtc:
                        await self.sync_rtc_time(force=True)

                    # Flush any queued commands from offline period
                    while self._cmd_queue:
                        cmd = self._cmd_queue.pop(0)
                        await self._write_queued_command(cmd)

                    # Callback for binary telemetry notifications
                    def telemetry_handler(sender, data: bytearray):
                        telemetry = decode_telemetry_packet(bytes(data))
                        if telemetry:
                            self.latest_telemetry = telemetry
                            for cb in self._telemetry_callbacks:
                                try:
                                    cb(telemetry)
                                except Exception as err:
                                    logger.error(f"Error in telemetry callback: {err}")
                        else:
                            logger.warning(f"Unrecognized telemetry packet ({len(data)} bytes)")

                    # Callback for AS7343 spectral notifications
                    def spectrum_handler(sender, data: bytearray):
                        spectrum = decode_spectrum_packet(bytes(data))
                        if spectrum:
                            self.latest_spectrum = spectrum
                            for cb in self._spectrum_callbacks:
                                try:
                                    cb(spectrum)
                                except Exception as err:
                                    logger.error(f"Error in spectrum callback: {err}")
                        else:
                            logger.warning(f"Unrecognized spectrum packet ({len(data)} bytes)")

                    # Subscribe to notifications
                    subscribed_telemetry = False
                    subscribed_spectrum = False

                    for service in client.services:
                        for char in service.characteristics:
                            char_clean = char.uuid.lower().replace("-", "")

                            if self.char_telemetry_uuid.lower().replace("-", "") in char_clean:
                                try:
                                    await client.start_notify(char.uuid, telemetry_handler)
                                    subscribed_telemetry = True
                                    logger.info(f"Subscribed to Telemetry notifications [{char.uuid}]")
                                except Exception as ex:
                                    logger.error(f"Failed to subscribe to Telemetry: {ex}")

                            if self.char_spectrum_uuid.lower().replace("-", "") in char_clean:
                                try:
                                    await client.start_notify(char.uuid, spectrum_handler)
                                    subscribed_spectrum = True
                                    logger.info(f"Subscribed to Spectrum notifications [{char.uuid}]")
                                except Exception as ex:
                                    logger.error(f"Failed to subscribe to Spectrum: {ex}")

                    if not subscribed_telemetry:
                        logger.warning("Telemetry characteristic not matched by UUID. Attempting fallback...")
                        for service in client.services:
                            for char in service.characteristics:
                                if "notify" in [p.lower() for p in char.properties]:
                                    try:
                                        await client.start_notify(char.uuid, telemetry_handler)
                                        subscribed_telemetry = True
                                        logger.info(f"Fallback subscribed to {char.uuid}")
                                        break
                                    except Exception:
                                        pass
                            if subscribed_telemetry:
                                break

                    logger.info("BLE Relay streaming active. Monitoring telemetry...")

                    while self.running and client.is_connected and not self.restart_requested:
                        if self.auto_sync_rtc:
                            await self.sync_rtc_time(force=False)
                        await asyncio.sleep(1.0)

                    if client.is_connected:
                        try:
                            if subscribed_telemetry:
                                await client.stop_notify(self.char_telemetry_uuid)
                            if subscribed_spectrum:
                                await client.stop_notify(self.char_spectrum_uuid)
                        except Exception:
                            pass

                    self._notify_connection_status(False, "Disconnected from peripheral")
                    self._client = None
                    self.connected_address = None

            except Exception as e:
                logger.error(f"BLE Relay connection loop error: {e}")
                self._notify_connection_status(False, f"Connection error: {e}")
                await asyncio.sleep(self.reconnect_interval)

    # =========================================================================
    # MOCK MODE SIMULATION (FOR LOCAL DEV & TESTING)
    # =========================================================================

    async def _run_mock_loop(self):
        """Simulates realistic solar tracking and sensor telemetry for testing without hardware."""
        logger.info("Starting MOCK mode simulation (simulating SolarTracker-MCU)...")
        self.connected_address = "MOCK:33:BL:E0:00:01"
        self._notify_connection_status(True, "Connected (MOCK MODE)")

        demo_wps = [
            (100.0, 30.0, 50.0, 30.0),   # WP1 Morning East
            (180.0, 89.0, 90.0, 85.0),   # WP2 Singularity #3 Keyhole (clamped 85)
            (10.0,  65.0, 95.0, 115.0),  # WP3 Singularity #1 Dual-Branch Flip
            (260.0, 25.0, 130.0, 25.0),  # WP4 Afternoon West
            (90.0,  0.0,  45.0, 0.0),    # WP5 Singularity #2 Long-Way Night Home
        ]
        sim_time = 0.0
        while self.running:
            sim_time += 0.2

            if self.demo_mode_active:
                wp_idx = int(sim_time / 15.0) % len(demo_wps)
                sun_az, sun_el, pan, tilt = demo_wps[wp_idx]
                mode_id = TrackingMode.DEMO
            else:
                # Simulated sun movement (azimuth 90-270, elevation 10-70)
                sun_az = 90.0 + 90.0 * (1.0 + math.sin(sim_time / 40.0)) / 2.0
                sun_el = max(0.0, 15.0 + 55.0 * math.sin(sim_time / 40.0))

                # Tracker following sun with slight delay
                pan = sun_az + 0.5 * math.sin(sim_time / 5.0)
                tilt = sun_el + 0.3 * math.cos(sim_time / 5.0)
                mode_id = TrackingMode.HYBRID if sun_el > 5.0 else TrackingMode.PARKED_NIGHT

            mode_name = TrackingMode(mode_id).name

            # Panel temp & ambient lux
            temp_c = 22.0 + 8.0 * (sun_el / 70.0) + 0.5 * math.sin(sim_time / 10.0)
            lux = max(100.0, 80000.0 * (sun_el / 70.0) + 50.0 * math.sin(sim_time))

            # Solar panel electrical output (INA260)
            panel_v = 18.0 + 2.5 * (sun_el / 70.0)
            panel_ma = 500.0 * (lux / 80000.0)
            panel_mw = panel_v * panel_ma

            # Battery voltage (18650, 3.6V to 4.15V)
            batt_v = 3.85 + 0.15 * math.sin(sim_time / 100.0)

            # Simulated 5-class Edge Impulse ML outputs
            if sun_el > 25.0:
                ml_cls, ml_name = 4, "Sun"
                s_art, s_ind, s_no, s_ovc, s_sun = 0.01, 0.01, 0.00, 0.10, 0.88
            elif sun_el > 5.0:
                ml_cls, ml_name = 3, "Overcast"
                s_art, s_ind, s_no, s_ovc, s_sun = 0.02, 0.03, 0.02, 0.78, 0.15
            else:
                ml_cls, ml_name = 2, "No light"
                s_art, s_ind, s_no, s_ovc, s_sun = 0.01, 0.02, 0.94, 0.03, 0.00

            telemetry = TelemetryData(
                timestamp_ms=int(sim_time * 1000),
                pan_deg=pan,
                tilt_deg=tilt,
                sun_azimuth_deg=sun_az,
                sun_elevation_deg=sun_el,
                imu_pitch_deg=tilt,
                imu_roll_deg=0.2 * math.cos(sim_time / 3.0),
                panel_temp_c=temp_c,
                ambient_lux=lux,
                battery_v=batt_v,
                mode_id=mode_id,
                mode_name=mode_name,
                error_flags=0,
                error_messages=[],
                panel_v=panel_v,
                panel_ma=panel_ma,
                panel_mw=panel_mw,
                status_bits=0x33,  # power valid, charging, spectral valid, ml valid
                is_charging=panel_mw > 500.0,
                is_power_valid=True,
                is_spectral_valid=True,
                is_ml_valid=True,
                is_yaw_180_mode=self.yaw_180_mode,
                is_pan_inverted=self.pan_inverted,
                ml_class_id=ml_cls,
                ml_class_name=ml_name,
                ml_confidence=max(s_art, s_ind, s_no, s_ovc, s_sun),
                ml_artificial_light=s_art,
                ml_indoor=s_ind,
                ml_no_light=s_no,
                ml_overcast=s_ovc,
                ml_sun=s_sun,
            )
            self.latest_telemetry = telemetry

            for cb in self._telemetry_callbacks:
                try:
                    cb(telemetry)
                except Exception as ex:
                    logger.error(f"Error in mock telemetry callback: {ex}")

            # Every 2 seconds generate mock spectral packet
            if int(sim_time * 5) % 10 == 0:
                raw_channels = [
                    int(2000 * (lux / 80000.0) * (0.5 + 0.5 * math.sin(i + sim_time / 10.0)))
                    for i in range(14)
                ]
                channel_dict = {
                    name: count for name, count in zip(SPECTRUM_CHANNEL_NAMES, raw_channels)
                }
                spectrum = SpectrumData(
                    channels=channel_dict,
                    raw_counts=raw_channels,
                    gain_index=5,
                    is_saturated=False,
                    flicker_hz=0,
                )
                self.latest_spectrum = spectrum
                for cb in self._spectrum_callbacks:
                    try:
                        cb(spectrum)
                    except Exception as ex:
                        logger.error(f"Error in mock spectrum callback: {ex}")

            await asyncio.sleep(0.2)


# Global singleton instance for easy import across modules
ble_relay = BLERelay()
