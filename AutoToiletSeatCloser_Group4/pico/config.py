# Pico settings. Fill in your own WiFi before uploading.

WIFI_SSID = "YOUR_WIFI_SSID"
WIFI_PASSWORD = "YOUR_WIFI_PASSWORD"

MQTT_HOST = "10.0.0.40"     # the Raspberry Pi's IP address (runs Mosquitto)
MQTT_PORT = 1883
CLIENT_ID = "seat-pico"

# Hardware watchdog: resets the Pico if the main loop hangs
WATCHDOG = True

# Pins
IR_PIN = 16
SERVO_L_PIN = 14
SERVO_R_PIN = 15

# Calibrated servo endpoints in microseconds (back = retracted, front = extended).
# Never use a value outside a servo's own back..front range: the crank jams there.
SERVO_L_BACK_US = 2500
SERVO_L_FRONT_US = 700
SERVO_R_BACK_US = 500
SERVO_R_FRONT_US = 2500
CLOSE_RAMP_MS = 600     # back -> front (and front -> back) ramp time, both servos together
CLOSE_HOLD_MS = 300     # pause at the front before pulling back

DEFAULT_AUTO_CLOSE_S = 30       # 0 = off, otherwise 5-600 s
