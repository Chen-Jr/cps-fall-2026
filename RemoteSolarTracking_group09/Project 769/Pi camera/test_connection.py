#!/usr/bin/env python3
"""
Diagnostic & Connection Test Utility for Solar Tracker BLE.
Scans for "SolarTracker-MCU", prints signal strength (RSSI),
queries GATT services/characteristics, and performs a test handshake.
"""

import asyncio
import sys
from solar_tracker.config import config

try:
    from bleak import BleakClient, BleakScanner
    HAS_BLEAK = True
except ImportError:
    HAS_BLEAK = False


async def run_diagnostics():
    print("=" * 70)
    print("      Solar Tracker BLE Communication Diagnostic Tool")
    print("=" * 70)

    if not HAS_BLEAK:
        print("[FAIL] 'bleak' is not installed in the current Python environment.")
        print("       Install with: pip install bleak (or run ./install.sh on the Pi 4)")
        return

    device_name = config["ble"]["device_name"]
    service_uuid = config["ble"]["service_uuid"]

    print(f"[*] Target device name: '{device_name}'")
    print(f"[*] Target service UUID: {service_uuid}")
    print("[*] Scanning for Bluetooth LE devices (10 seconds)...")

    discovered = await BleakScanner.discover(timeout=10.0, return_adv=True)

    print(f"\n[*] Total BLE devices found nearby: {len(discovered)}")
    target_device = None

    for addr, (dev, adv) in discovered.items():
        name = dev.name or adv.local_name or "Unknown"
        rssi = adv.rssi
        services = adv.service_uuids or []
        print(f"    - [{addr}] RSSI: {rssi:3d} dBm | Name: {name}")

        clean_target_svc = service_uuid.lower().replace("-", "")
        has_svc = any(clean_target_svc in s.lower().replace("-", "") for s in services)

        if (device_name.lower() in name.lower()) or has_svc:
            target_device = dev
            print(f"      ==> [MATCH FOUND!] Matches target '{device_name}'")

    if not target_device:
        print(f"\n[ERROR] Target '{device_name}' was not detected.")
        print("Troubleshooting checklist:")
        print(" 1. Is the Arduino Nano 33 BLE Sense powered on?")
        print(" 2. Has the SolarTracker sketch finished setup() and called BLE.advertise()?")
        print(" 3. Is another central device (phone, laptop) already connected to it?")
        print(" 4. On Pi 4: verify Bluetooth is unblocked: sudo rfkill unblock bluetooth")
        print("    and adapter is up: sudo hciconfig hci0 up")
        return

    print(f"\n[*] Connecting to target: {target_device.name} ({target_device.address})...")
    async with BleakClient(target_device) as client:
        print(f"[SUCCESS] Connected successfully!")
        print(f"[*] MTU size: {client.mtu_size}")

        print("\n[*] Enumerating GATT Services & Characteristics:")
        for service in client.services:
            print(f"\n  Service: {service.uuid} ({service.description})")
            for char in service.characteristics:
                props = ", ".join(char.properties)
                print(f"    - Char: {char.uuid} [{props}] ({char.description})")

        print("\n" + "=" * 70)
        print("[PASS] BLE Communication with Arduino Nano 33 BLE Sense Verified!")
        print("=" * 70)


if __name__ == "__main__":
    try:
        asyncio.run(run_diagnostics())
    except KeyboardInterrupt:
        print("\nAborted by user.")
