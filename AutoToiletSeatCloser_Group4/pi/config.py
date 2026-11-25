# Pi settings. Set your own password and secret before running.

MQTT_HOST = "127.0.0.1"   # the broker (Mosquitto) runs on the Pi itself
MQTT_PORT = 1883

DB_PATH = "seat.db"       # created automatically on first run

WEB_PORT = 8080
WEB_PASSWORD = "YOUR_WEB_PASSWORD"        # the login password for the web page
STORAGE_SECRET = "YOUR_RANDOM_SECRET"     # any random text; NiceGUI uses it to sign logins

DEFAULT_AUTO_CLOSE_S = 30

# Only needed if Mosquitto is set up with a password file:
MQTT_USER = None
MQTT_PASSWORD = None
