"""The MQTT contract: topic names and allowed values, shared by the Pico and the Pi."""

# Topics
STATE = "seat/state"      # Pico -> Pi, retained: seat position changes
CMD = "seat/cmd"          # Pi -> Pico, NOT retained: close / set_timer
LOG = "seat/log"          # Pico -> Pi: events and errors
STATUS = "seat/status"    # Pico -> Pi, retained, plain text: online / offline:...
CONFIG = "seat/config"    # Pico -> Pi, retained: the timer the Pico is using

# Seat states
DOWN = "DOWN"
UP = "UP"
CLOSING = "CLOSING"
FAULT = "FAULT"
STATES = (DOWN, UP, CLOSING, FAULT)

# Why a state changed ("reason" in seat/state)
REASON_BOOT = "boot"            # Pico just started
REASON_RECONNECT = "reconnect"  # Pico reconnected; repeats the current state
REASON_SENSOR = "sensor"        # someone lifted the seat
REASON_AUTO = "auto"            # auto-close timer
REASON_MANUAL = "manual"        # "Close seat" from the web page
REASON_BY_HAND = "by_hand"      # a person put the seat down
REASON_CLOSE_FAILED = "close_failed"

# seat/status values
ONLINE = "online"
OFFLINE_CLEAN = "offline:clean"
OFFLINE_UNEXPECTED = "offline:unexpected"

# Log levels
INFO = "INFO"
WARN = "WARN"
ERROR = "ERROR"

# Commands (the "cmd" field in seat/cmd)
CMD_CLOSE = "close"
CMD_SET_TIMER = "set_timer"

# Auto-close timer: 0 = off, otherwise TIMER_MIN_S to TIMER_MAX_S seconds
TIMER_MIN_S = 5
TIMER_MAX_S = 600


def valid_timer(seconds):
    """True if seconds is an allowed auto-close timer value."""
    if not isinstance(seconds, int) or isinstance(seconds, bool):
        return False
    return seconds == 0 or TIMER_MIN_S <= seconds <= TIMER_MAX_S
