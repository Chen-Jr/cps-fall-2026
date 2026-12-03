#!/usr/bin/env python3
"""
Raspberry Pi 4 - BLE GATT Client for Dual-Axis Solar Tracker
Uses bleak: pip install bleak
"""

import asyncio
import struct
import datetime
from bleak import BleakClient, BleakScanner

# Must match MCU UUID definitions in BLEComm.cpp
SERVICE_UUID        = "19b10000-e8f2-537e-4f6c-d104768a1214"
CHAR_TELEMETRY_UUID = "19b10001-e8f2-537e-4f6c-d104768a1214"
CHAR_CONTROL_UUID   = "19b10002-e8f2-537e-4f6c-d104768a1214"
CHAR_TIMESYNC_UUID  = "19b10003-e8f2-537e-4f6c-d104768a1214"
CHAR_SPECTRUM_UUID  = "19b10004-e8f2-537e-4f6c-d104768a1214"

# Telemetry struct unpack format:
# Rev 3 (79 bytes): <I9fBI3fBB5f (appends uint8 mlPredictedClass + 5 float mlScores)
# Rev 2 (58 bytes): <IfffffffffBIfffB
TELEMETRY_REV3_FORMAT = "<I9fBI3fBB5f"
TELEMETRY_FORMAT      = "<IfffffffffBIfffB"

ML_CLASS_NAMES = ["Artificial light", "Indoor", "No light", "Overcast", "Sun"]

# Spectrum packet (AS7343): 14x uint16 counts, gain index, flags, flickerHz -> 32 bytes (or 30 bytes Rev 1)
SPECTRUM_REV2_FORMAT = "<14HBBH"
SPECTRUM_FORMAT      = "<14HBB"
SPECTRUM_CHANNEL_NAMES = [
    "F1-405", "F2-425", "F3-475", "F4-515", "F5-550", "F6-640", "F7-690",
    "F8-745", "FZ-450", "FY-555", "FXL-600", "NIR-855", "CLEAR-A", "CLEAR-B"
]

# statusBits layout (must match BLE_STATUS_* in BLEComm.h)
STATUS_POWER_VALID      = 1 << 0
STATUS_CHARGING         = 1 << 1
STATUS_BATTERY_LOW      = 1 << 2
STATUS_BATTERY_CRITICAL = 1 << 3
STATUS_SPECTRAL_VALID   = 1 << 4
STATUS_ML_VALID         = 1 << 5

MODE_NAMES = {
    0: "INIT",
    1: "STANDBY",
    2: "ASTRONOMICAL",
    3: "HYBRID",
    4: "THERMAL_DERATE",
    5: "PARKED_NIGHT",
    6: "MANUAL",
    7: "STEP_HOLD"
}

def telemetry_callback(sender, data: bytearray):
    if len(data) < struct.calcsize(TELEMETRY_FORMAT):
        print(f"[WARN] Incomplete packet received: {len(data)} bytes")
        return

    unpacked = struct.unpack(TELEMETRY_FORMAT, data[:struct.calcsize(TELEMETRY_FORMAT)])
    (timestamp_ms, pan, tilt, sun_az, sun_el,
     imu_pitch, imu_roll, temp_c, lux, batt_v, mode_id, err_flags,
     panel_v, panel_ma, panel_mw, status_bits) = unpacked

    ml_str = ""
    if len(data) >= struct.calcsize(TELEMETRY_REV3_FORMAT):
        rev3 = struct.unpack(TELEMETRY_REV3_FORMAT, data[:struct.calcsize(TELEMETRY_REV3_FORMAT)])
        ml_cls = rev3[16]
        scores = rev3[17:22]
        cls_name = ML_CLASS_NAMES[ml_cls] if 0 <= ml_cls < 5 else "Unknown"
        conf = scores[ml_cls] if 0 <= ml_cls < 5 else 0.0
        ml_str = f" | ML: {cls_name}({conf*100:.0f}%)[Sun={scores[4]:.2f},Ovc={scores[3]:.2f}]"

    mode_str = MODE_NAMES.get(mode_id, f"UNKNOWN({mode_id})")
    charging = "CHG" if status_bits & STATUS_CHARGING else "---"
    print(f"[{timestamp_ms/1000.0:8.1f}s] Mode: {mode_str:14s} | "
          f"Panel(Pan/Tilt): {pan:5.1f}°/{tilt:4.1f}° | "
          f"Sun(Az/El): {sun_az:5.1f}°/{sun_el:4.1f}° | "
          f"IMU(P/R): {imu_pitch:5.1f}°/{imu_roll:4.1f}° | "
          f"Temp: {temp_c:4.1f}°C | Lux: {lux:6.0f} | Batt: {batt_v:.2f}V {charging} | "
          f"Solar: {panel_v:4.2f}V {panel_ma:6.1f}mA {panel_mw:6.0f}mW{ml_str} | Alerts: 0x{err_flags:03X}")

def spectrum_callback(sender, data: bytearray):
    """Prints the 14 raw AS7343 channel counts (no analysis, raw data only)"""
    size = struct.calcsize(SPECTRUM_FORMAT)
    if len(data) < size:
        print(f"[WARN] Incomplete spectrum packet: {len(data)} bytes")
        return

    values = struct.unpack(SPECTRUM_FORMAT, data[:size])
    channels, gain_index, flags = values[:14], values[14], values[15]
    pairs = " ".join(f"{name}={count}" for name, count in zip(SPECTRUM_CHANNEL_NAMES, channels))
    sat = " SATURATED" if flags & 0x01 else ""
    print(f"[SPECTRUM] gain_idx={gain_index}{sat} | {pairs}")

async def sync_rtc_time(client: BleakClient):
    """Sends current Raspberry Pi local system time to DS3231 RTC on MCU"""
    now = datetime.datetime.now()
    year = now.year
    payload = bytearray([
        (year >> 8) & 0xFF,
        year & 0xFF,
        now.month,
        now.day,
        now.hour,
        now.minute,
        now.second
    ])
    await client.write_gatt_char(CHAR_TIMESYNC_UUID, payload, response=True)
    print(f"[SYNC] RTC synchronized to Pi time: {now.strftime('%Y-%m-%d %H:%M:%S')}")

async def send_manual_angles(client: BleakClient, pan_deg: float, tilt_deg: float):
    """Overrides tracker with direct manual pan and tilt angles"""
    cmd = 0x02
    payload = bytearray([cmd]) + bytearray(struct.pack("<ff", pan_deg, tilt_deg))
    await client.write_gatt_char(CHAR_CONTROL_UUID, payload, response=True)
    print(f"[CMD] Manual angles sent: Pan={pan_deg:.1f}°, Tilt={tilt_deg:.1f}°")

async def send_mode(client: BleakClient, mode_id: int):
    """Changes tracking mode (e.g. 1=Standby, 2=Auto, 5=Park, 6=Manual)"""
    cmd = 0x01
    payload = bytearray([cmd, mode_id])
    await client.write_gatt_char(CHAR_CONTROL_UUID, payload, response=True)
    print(f"[CMD] Mode switch sent: {MODE_NAMES.get(mode_id, mode_id)}")

async def main():
    print("==================================================")
    print("    Solar Tracker BLE Client for Raspberry Pi     ")
    print("==================================================")
    print("[SCAN] Scanning for 'SolarTracker-MCU'...")

    device = await BleakScanner.find_device_by_name("SolarTracker-MCU", timeout=10.0)
    if not device:
        print("[ERROR] Could not find 'SolarTracker-MCU'. Ensure MCU is powered and advertising.")
        return

    print(f"[CONNECT] Connecting to {device.name} ({device.address})...")
    async with BleakClient(device) as client:
        print("[CONNECTED] Connected to Solar Tracker GATT Server!")

        # Sync RTC clock on initial connection
        await sync_rtc_time(client)

        # Subscribe to real-time telemetry stream
        print("[NOTIFY] Subscribing to telemetry notifications...\n")
        await client.start_notify(CHAR_TELEMETRY_UUID, telemetry_callback)
        await client.start_notify(CHAR_SPECTRUM_UUID, spectrum_callback)

        # Run listener loop (press Ctrl+C to stop)
        try:
            while True:
                await asyncio.sleep(1.0)
        except asyncio.CancelledError:
            pass
        finally:
            await client.stop_notify(CHAR_TELEMETRY_UUID)
            await client.stop_notify(CHAR_SPECTRUM_UUID)
            print("\n[DISCONNECT] Disconnected gracefully.")

if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        print("\n[EXIT] Program terminated by user.")
