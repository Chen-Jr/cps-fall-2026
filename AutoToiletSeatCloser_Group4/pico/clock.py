"""Millisecond timing and UTC timestamps. The Pico's ms counter wraps, so use since_ms(), not subtraction."""
import time

try:
    from time import ticks_ms, ticks_diff, sleep_ms    # MicroPython
except ImportError:                                    # normal Python fallback
    def ticks_ms():
        return int(time.monotonic() * 1000)

    def ticks_diff(a, b):
        return a - b

    def sleep_ms(ms):
        time.sleep(ms / 1000)

# Before NTP the Pico's clock starts in 2021; anything before Nov 2023 means "not set yet".
_CLOCK_SET_AFTER = 1700000000
SLEEP_SLICE_MS = 1000    # long sleeps feed the watchdog at least this often


class Clock:
    def __init__(self, feed=None):
        """feed: optional watchdog feed function (or set watchdog_feed later)."""
        self.watchdog_feed = feed

    def now_ms(self):
        return ticks_ms()

    def since_ms(self, start_ms):
        """Milliseconds since start_ms (a value from now_ms())."""
        return ticks_diff(ticks_ms(), start_ms)

    def feed(self):
        """Feed the watchdog, if there is one."""
        if self.watchdog_feed is not None:
            self.watchdog_feed()

    def sleep_ms(self, ms):
        while ms > SLEEP_SLICE_MS:
            self.feed()
            sleep_ms(SLEEP_SLICE_MS)
            ms -= SLEEP_SLICE_MS
        self.feed()
        sleep_ms(ms)

    def iso_utc(self):
        """Current UTC time as "2026-11-17T19:03:22Z", or None if not set."""
        now = time.time()
        if now < _CLOCK_SET_AFTER:
            return None
        t = time.gmtime(int(now))
        return "%04d-%02d-%02dT%02d:%02d:%02dZ" % (t[0], t[1], t[2], t[3], t[4], t[5])
