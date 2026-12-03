#!/usr/bin/env python3
"""
Pi Camera & Board Diagnostic Script (Project 769)
Supports Raspberry Pi Zero 2 W, Pi 4, Pi 5 and Camera Module 3 (IMX708),
HQ Camera (IMX477), Camera v2 (IMX219), Camera v1 (OV5647), and Global Shutter (IMX296).
Usage: python3 camera_diag.py
"""
import sys
import subprocess
import time
from solar_tracker.camera import detect_pi_board, CAMERA_PROFILES

print("=" * 65)
print("       Project 769 — Raspberry Pi & Camera Diagnostic")
print("=" * 65)

# 0. Check Raspberry Pi Board & RAM
board = detect_pi_board()
print(f"\n[0] Board Model: {board['model']}")
print(f"    Board Code:  {board['board_code']} | RAM: {board['ram_mb']} MB | Recommended DMA Buffers: {board['buffer_count']}")

# 1. Check rpicam / libcamera
print("\n[1] Checking rpicam-hello / libcamera-hello --list-cameras ...")
try:
    result = subprocess.run(["rpicam-hello", "--list-cameras"], capture_output=True, text=True, timeout=10)
    print(result.stdout)
    if result.stderr:
        print("stderr:", result.stderr[:500])
except FileNotFoundError:
    print("rpicam-hello not found, trying libcamera-hello...")
    try:
        result = subprocess.run(["libcamera-hello", "--list-cameras"], capture_output=True, text=True, timeout=10)
        print(result.stdout)
    except FileNotFoundError:
        print("Neither rpicam-hello nor libcamera-hello found!")
except Exception as e:
    print(f"Error: {e}")

# 2. Check Picamera2 import
print("\n[2] Checking Picamera2 import ...")
try:
    from picamera2 import Picamera2
    print(f"OK - Picamera2 imported from: {Picamera2.__module__}")
except ImportError as e:
    print(f"FAIL - Cannot import Picamera2: {e}")
    print("Install with: sudo apt install -y python3-picamera2")
    sys.exit(1)

# 3. Try to create Picamera2 instance & identify camera version
print("\n[3] Creating Picamera2 instance & identifying camera sensor ...")
try:
    picam = Picamera2()
    props = picam.camera_properties
    controls = set(picam.camera_controls.keys())
    model_raw = str(props.get("Model", "unknown")).lower()
    print(f"OK - Raw Camera Properties: {props}")

    matched = None
    for k, prof in CAMERA_PROFILES.items():
        if k in model_raw:
            matched = prof
            break

    if matched:
        print(f"==> Detected Official Camera: {matched['friendly_name']}")
        print(f"    Max Still Resolution:     {matched['max_still'][0]}x{matched['max_still'][1]}")
    else:
        print(f"==> Detected CSI Camera Sensor: {model_raw}")

    print(f"    Hardware Autofocus (AfMode): {'YES (Camera Module 3)' if 'AfMode' in controls else 'NO (Fixed/Manual Focus)'}")
    print(f"    Digital Zoom (ScalerCrop):   {'YES' if 'ScalerCrop' in controls else 'NO'}")
except Exception as e:
    print(f"FAIL - {type(e).__name__}: {e}")
    sys.exit(1)

# 4. List available sensor modes
print("\n[4] Available sensor modes:")
try:
    modes = picam.sensor_modes
    for i, mode in enumerate(modes):
        print(f"  Mode {i}: {mode}")
except Exception as e:
    print(f"  Error listing modes: {e}")

# 5. Try video configuration (1280x720 @ 30fps baseline)
print("\n[5] Trying create_video_configuration (1280x720, buffer_count=%d) ..." % board["buffer_count"])
try:
    cfg = picam.create_video_configuration(
        main={"size": (1280, 720)},
        buffer_count=board["buffer_count"],
    )
    print(f"OK - Config: {cfg}")
except Exception as e:
    print(f"FAIL - {type(e).__name__}: {e}")

# 6. Try configure + start
print("\n[6] Configuring and starting camera ...")
try:
    picam.configure(cfg)
    picam.start()
    print("OK - Camera started!")
except Exception as e:
    print(f"FAIL - {type(e).__name__}: {e}")
    sys.exit(1)

# 7. Try capture
print("\n[7] Capturing test frame ...")
try:
    time.sleep(0.5)
    arr = picam.capture_array()
    print(f"OK - Frame shape: {arr.shape}, dtype: {arr.dtype}")
    print(f"     Channels: {arr.shape[2] if arr.ndim == 3 else 1}")
    print(f"     Sample pixel [0,0]: {arr[0,0]}")
except Exception as e:
    print(f"FAIL - {type(e).__name__}: {e}")

# 8. Cleanup
print("\n[8] Stopping camera ...")
try:
    picam.stop()
    picam.close()
    print("OK - Camera stopped and closed.")
except Exception as e:
    print(f"Warning: {e}")

print("\n" + "=" * 65)
print("Diagnostic complete!")
print("=" * 65)

