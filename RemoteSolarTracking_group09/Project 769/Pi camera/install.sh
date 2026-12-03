#!/bin/bash
set -e

echo "================================================================="
echo "   Solar Tracker Pi BLE Gateway & WebRTC Camera Installer        "
echo "   Supports: Pi Zero 2 W, Pi 4, Pi 5                             "
echo "   Cameras:  Camera Module 3, HQ, v2, v1, Global Shutter         "
echo "================================================================="

# 1. Update package lists
echo "[1/6] Updating APT package repositories..."
sudo apt update

# 2. Install Bluetooth, Picamera2, OpenCV, FFmpeg/WebRTC & Python system dependencies
echo "[2/6] Installing Bluetooth, Picamera2, WebRTC (aiortc/PyAV) and Python prerequisites..."
sudo apt install -y python3-picamera2 python3-opencv python3-pip python3-venv \
    bluetooth bluez libbluetooth-dev libglib2.0-dev rfkill i2c-tools \
    libavformat-dev libavcodec-dev libavdevice-dev libavutil-dev \
    libswscale-dev libswresample-dev libavfilter-dev \
    libopus-dev libvpx-dev pkg-config libsrtp2-dev

# 3. Configure Bluetooth adapter & Camera auto-detect
echo "[3/6] Configuring onboard Bluetooth adapter & CSI camera auto-detect..."
CFG_FILE="/boot/firmware/config.txt"
[ ! -f "$CFG_FILE" ] && CFG_FILE="/boot/config.txt"

if [ -f "$CFG_FILE" ]; then
    # Remove any overlays that disable Bluetooth
    sudo sed -i '/dtoverlay=disable-bt/d' "$CFG_FILE"
    sudo sed -i '/dtoverlay=pi3-disable-bt/d' "$CFG_FILE"

    # Ensure camera_auto_detect=1 is enabled so Camera Module 3 (IMX708) and older
    # cameras (v1 OV5647, v2 IMX219, HQ IMX477, GS IMX296) are automatically detected
    if ! grep -q "^camera_auto_detect=1" "$CFG_FILE"; then
        echo "camera_auto_detect=1" | sudo tee -a "$CFG_FILE"
    fi
fi

# Ensure bluetooth is not blocked by rfkill
sudo rfkill unblock bluetooth || true

# Start and enable Bluetooth daemon
sudo systemctl enable bluetooth
sudo systemctl restart bluetooth
sleep 1

# Power on bluetooth controller (retry once if adapter is still initializing)
sudo bluetoothctl power on || true
sudo hciconfig hci0 up 2>/dev/null || { sleep 2 && sudo hciconfig hci0 up 2>/dev/null; } || true
echo "Bluetooth adapter ready."

# 4. Create Python Virtual Environment (--system-site-packages required for python3-picamera2 & python3-opencv)
echo "[4/6] Setting up Python virtual environment with system-site-packages..."
python3 -m venv --system-site-packages venv
source venv/bin/activate

# 5. Install Python libraries
echo "[5/6] Installing Python packages (aiortc, av, bleak, aiohttp, PyYAML, numpy)..."
pip install --upgrade pip
pip install -r requirements.txt

# 6. Install Systemd Background Service (auto-starts on boot)
echo "[6/6] Installing and enabling systemd background service..."
CURRENT_DIR="$(pwd)"
CURRENT_USER="$(whoami)"

sudo cp systemd/solar_tracker_ble.service /etc/systemd/system/
sudo sed -i "s|WorkingDirectory=.*|WorkingDirectory=${CURRENT_DIR}|g" /etc/systemd/system/solar_tracker_ble.service
sudo sed -i "s|ExecStart=.*|ExecStart=${CURRENT_DIR}/venv/bin/python3 ${CURRENT_DIR}/main.py|g" /etc/systemd/system/solar_tracker_ble.service
sudo sed -i "s|User=.*|User=${CURRENT_USER}|g" /etc/systemd/system/solar_tracker_ble.service

sudo systemctl daemon-reload
sudo systemctl enable solar_tracker_ble.service
sudo systemctl restart solar_tracker_ble.service

echo ""
echo "================================================================="
echo " Installation Complete! Service is enabled and running."
echo "================================================================="
echo " Hardware & Camera Diagnostics:"
echo "   source venv/bin/activate"
echo "   python camera_diag.py"
echo "   python test_connection.py"
echo "   python cli.py"
echo ""
echo " Service Status & Logs:"
echo "   sudo systemctl status solar_tracker_ble.service"
echo "   journalctl -u solar_tracker_ble.service -f"
echo "================================================================="
