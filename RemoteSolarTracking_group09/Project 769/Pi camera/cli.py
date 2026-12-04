#!/usr/bin/env python3
"""
Interactive CLI & Control Console for Solar Tracker Pi 4 Gateway.
Allows real-time telemetry observation and manual control dispatch over BLE.
"""

import asyncio
import datetime
import sys
import threading
from typing import Optional

from solar_tracker.ble_relay import ble_relay
from solar_tracker.protocol import (
    CommandId,
    SpectrumData,
    TelemetryData,
    TrackingMode,
    SPECTRUM_CHANNEL_NAMES
)


class TrackerCLI:
    def __init__(self):
        self.running = True
        self.last_telemetry: Optional[TelemetryData] = None
        self.last_spectrum: Optional[SpectrumData] = None
        self.connected = False
        self.live_stream = False

    def on_telemetry(self, t: TelemetryData):
        self.last_telemetry = t
        if self.live_stream:
            chg = "CHG" if t.is_charging else "---"
            print(f"\r[{t.timestamp_ms/1000.0:6.1f}s] {t.mode_name:12s} | "
                  f"Panel: {t.pan_deg:5.1f}°/{t.tilt_deg:4.1f}° | "
                  f"Sun: {t.sun_azimuth_deg:5.1f}°/{t.sun_elevation_deg:4.1f}° | "
                  f"IMU: {t.imu_pitch_deg:5.1f}°/{t.imu_roll_deg:4.1f}° | "
                  f"Batt: {t.battery_v:.2f}V ({chg}) | "
                  f"Solar: {t.panel_v:4.2f}V {t.panel_ma:5.1f}mA {t.panel_mw:5.0f}mW",
                  end="", flush=True)

    def on_spectrum(self, s: SpectrumData):
        self.last_spectrum = s

    def on_connection(self, connected: bool, details: str):
        self.connected = connected
        print(f"\n[BLE EVENT] {'CONNECTED' if connected else 'DISCONNECTED'}: {details}")
        print("tracker> ", end="", flush=True)

    def print_status(self):
        t = self.last_telemetry
        if not t:
            print("[STATUS] No telemetry received yet. Waiting for BLE connection...")
            return

        print("\n" + "=" * 65)
        print("          SOLAR TRACKER TELEMETRY SNAPSHOT")
        print("=" * 65)
        print(f" Timestamp:      {t.timestamp_ms} ms (Received: {t.received_at})")
        print(f" Tracking Mode:  {t.mode_name} (ID: {t.mode_id})")
        print("-" * 65)
        print(f" Servos Current: Pan = {t.pan_deg:6.2f}° | Tilt = {t.tilt_deg:5.2f}°")
        print(f" Solar Ephemeris: Az = {t.sun_azimuth_deg:6.2f}° | El   = {t.sun_elevation_deg:5.2f}°")
        print(f" IMU Panel Att.: Pitch = {t.imu_pitch_deg:4.2f}° | Roll = {t.imu_roll_deg:5.2f}°")
        print("-" * 65)
        print(f" Temperature:    {t.panel_temp_c:5.2f} °C (Derate Threshold: 25.0 °C)")
        print(f" Ambient Light:  {t.ambient_lux:7.1f} Lux")
        print(f" Battery Rail:   {t.battery_v:5.2f} V (Charging: {t.is_charging})")
        print(f" Panel Power:    {t.panel_v:5.2f} V | {t.panel_ma:6.1f} mA | {t.panel_mw:7.1f} mW")
        print("-" * 65)
        print(f" ML Environment: {t.ml_class_name} ({t.ml_confidence*100:.1f}%) [Valid: {t.is_ml_valid}]")
        print(f"   Scores -> Sun: {t.ml_sun:.2f} | Overcast: {t.ml_overcast:.2f} | NoLight: {t.ml_no_light:.2f} | Indoor: {t.ml_indoor:.2f} | Artif: {t.ml_artificial_light:.2f}")
        print("-" * 65)
        if t.error_flags == 0:
            print(" System Alerts:  [OK] Normal Operation (No faults active)")
        else:
            print(f" System Alerts:  [0x{t.error_flags:03X}] {', '.join(t.error_messages)}")
        print("=" * 65)

    def print_spectrum(self):
        s = self.last_spectrum
        if not s:
            print("[SPECTRUM] No spectral frame received yet.")
            return

        print("\n" + "=" * 65)
        print("       AS7343 14-CHANNEL SPECTRAL SENSOR DATA")
        print("=" * 65)
        print(f" Gain Setting:  Index {s.gain_index} | Saturation: {'YES' if s.is_saturated else 'NO'} | Flicker: {s.flicker_hz} Hz")
        print("-" * 65)
        for i in range(0, 14, 2):
            n1, v1 = SPECTRUM_CHANNEL_NAMES[i], s.raw_counts[i]
            n2, v2 = SPECTRUM_CHANNEL_NAMES[i+1], s.raw_counts[i+1]
            print(f"  {n1:10s}: {v1:6d} counts   |   {n2:10s}: {v2:6d} counts")
        print("=" * 65)

    def print_help(self):
        print("""
Available Commands:
  status               - Print complete formatted system telemetry snapshot
  spectrum             - Print AS7343 14-channel spectral readings
  stream <on|off>      - Toggle live one-line telemetry streaming
  mode <0-6|name>      - Switch tracking mode:
                         0=INIT, 1=STANDBY, 2=ASTRONOMICAL, 3=HYBRID,
                         4=THERMAL_DERATE, 5=PARKED_NIGHT, 6=MANUAL
  angles <pan> <tilt>  - Send manual pan & tilt angles (e.g. 'angles 90 45')
  cal                  - Zero-calibrate IMU attitude
  optical <on|off>     - Toggle optical fine-tuning trim
  thermal <on|off>     - Toggle thermal derating control
  step_hold <on|off>   - Toggle Phase 9 step-and-hold low-power sleep mode
  demo <on|off>        - Toggle Phase 11 fixed-path & 3-singularity demonstration mode
  home                 - Trigger Phase 9b Step 5 safe 2.5 deg tilt probe & compass homing
  set_rtc <YYYY-MM-DD> <HH:MM:SS> - Set custom date & time on MCU RTC
  reset_i2c            - Force I2C hardware bus recovery
  sync_rtc             - Immediately push Raspberry Pi local clock to MCU RTC
  restart_ble          - Reconnect BLE connection
  help                 - Show this help message
  quit / exit          - Terminate CLI and exit
""")

    def execute_command(self, cmd_line: str):
        parts = cmd_line.strip().split()
        if not parts:
            return

        cmd = parts[0].lower()

        if cmd in ("quit", "exit"):
            self.running = False
            ble_relay.stop()
            print("[EXIT] Exiting Tracker CLI.")
            sys.exit(0)

        elif cmd == "help":
            self.print_help()

        elif cmd == "status":
            self.print_status()

        elif cmd == "spectrum":
            self.print_spectrum()

        elif cmd == "stream":
            if len(parts) > 1 and parts[1].lower() in ("1", "on", "true"):
                self.live_stream = True
                print("\n[STREAM] Live telemetry streaming ON (type 'stream off' to stop):")
            else:
                self.live_stream = False
                print("\n[STREAM] Live telemetry streaming OFF.")

        elif cmd == "mode":
            if len(parts) < 2:
                print("[ERROR] Usage: mode <0-6 | name>")
                return
            arg = parts[1].upper()
            mode_map = {m.name: m.value for m in TrackingMode}
            if arg in mode_map:
                mode_id = mode_map[arg]
            else:
                try:
                    mode_id = int(arg)
                except ValueError:
                    print(f"[ERROR] Invalid mode: {arg}")
                    return

            ble_relay.set_mode(mode_id)
            print(f"[CMD SENT] Switched mode to {TrackingMode(mode_id).name}")

        elif cmd == "angles":
            if len(parts) < 3:
                print("[ERROR] Usage: angles <pan_deg> <tilt_deg>")
                return
            try:
                pan = float(parts[1])
                tilt = float(parts[2])
                ble_relay.set_manual_angles(pan, tilt)
                print(f"[CMD SENT] Target manual angles: Pan={pan:.1f}°, Tilt={tilt:.1f}°")
            except ValueError:
                print("[ERROR] Invalid numeric angles.")

        elif cmd == "cal":
            ble_relay.calibrate_imu()
            print("[CMD SENT] Zero-calibrate IMU requested.")

        elif cmd == "optical":
            enable = len(parts) > 1 and parts[1].lower() in ("on", "1", "true")
            ble_relay.toggle_optical_trim(enable)
            print(f"[CMD SENT] Optical trim {'ENABLED' if enable else 'DISABLED'}")

        elif cmd == "thermal":
            enable = len(parts) > 1 and parts[1].lower() in ("on", "1", "true")
            ble_relay.toggle_thermal_derate(enable)
            print(f"[CMD SENT] Thermal derating {'ENABLED' if enable else 'DISABLED'}")

        elif cmd == "step_hold":
            enable = len(parts) > 1 and parts[1].lower() in ("on", "1", "true")
            ble_relay.toggle_step_hold(enable)
            print(f"[CMD SENT] Step-and-Hold mode {'ENABLED' if enable else 'DISABLED'}")

        elif cmd == "demo":
            enable = len(parts) < 2 or parts[1].lower() in ("on", "1", "true", "start")
            ble_relay.toggle_demo_mode(enable)
            print(f"[CMD SENT] Phase 11 Demo Mode {'STARTED' if enable else 'STOPPED (Normal Tracking)'}")

        elif cmd == "home":
            ble_relay.run_homing()
            print("[CMD SENT] Safe 2.5 deg tilt probe & compass homing triggered.")

        elif cmd == "set_rtc":
            if len(parts) < 3:
                print("[ERROR] Usage: set_rtc YYYY-MM-DD HH:MM:SS")
                return
            try:
                dt = datetime.datetime.fromisoformat(f"{parts[1]}T{parts[2]}")
                ble_relay.set_custom_rtc_time(dt)
                print(f"[CMD SENT] Custom RTC time sent: {dt.strftime('%Y-%m-%d %H:%M:%S')}")
            except ValueError as e:
                print(f"[ERROR] Invalid date/time: {e}")

        elif cmd == "reset_i2c":
            ble_relay.recover_i2c_bus()
            print("[CMD SENT] I2C Bus recovery triggered.")

        elif cmd == "sync_rtc":
            asyncio.run_coroutine_threadsafe(ble_relay.sync_rtc_time(force=True), ble_relay._loop)
            print("[CMD SENT] RTC time synchronization sent.")

        elif cmd == "restart_ble":
            ble_relay.trigger_restart()
            print("[CMD SENT] Triggering BLE reconnection...")

        else:
            print(f"[ERROR] Unknown command: '{cmd}'. Type 'help' for commands.")


def run_input_loop(cli: TrackerCLI):
    print("================================================================")
    print("      Solar Tracker Interactive Control & Diagnostic Console    ")
    print("================================================================")
    print("Type 'help' for available commands, or 'quit' to exit.\n")

    while cli.running:
        try:
            line = input("tracker> ")
            cli.execute_command(line)
        except (EOFError, KeyboardInterrupt):
            cli.running = False
            ble_relay.stop()
            break


async def main_cli():
    cli = TrackerCLI()
    ble_relay.add_telemetry_callback(cli.on_telemetry)
    ble_relay.add_spectrum_callback(cli.on_spectrum)
    ble_relay.add_connection_callback(cli.on_connection)

    # Run user input reader in background thread
    input_thread = threading.Thread(target=run_input_loop, args=(cli,), daemon=True)
    input_thread.start()

    await ble_relay.run()


if __name__ == "__main__":
    try:
        asyncio.run(main_cli())
    except KeyboardInterrupt:
        pass
