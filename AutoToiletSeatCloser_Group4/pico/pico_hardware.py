"""Pico hardware: the IR sensor (GP16) and the two pusher servos (GP14/GP15)."""
import time
from machine import Pin, PWM
from micropython import const

FRAME_MS = const(20)       # one servo frame at 50 Hz: the ramp updates once per frame
SETTLE_MS = const(200)     # after the last ramp step, let both servos reach the mark
PARK_MOVE_MS = const(800)  # a full-speed move from anywhere to the back mark


class PicoSensor:
    """IR obstacle module. Its output goes LOW when it sees the raised lid."""

    def __init__(self, pin=16):
        self._pin = Pin(pin, Pin.IN, Pin.PULL_UP)

    def is_up(self):
        return self._pin.value() == 0


class Servo:
    """One servo limited to its own calibrated back..front pulse widths."""

    def __init__(self, pin, back_us, front_us):
        # Catch config typos before park() sends them.
        for us in (back_us, front_us):
            if not 500 <= us <= 2500:
                raise ValueError("servo GP{}: {} us is outside 500..2500".format(pin, us))
        self.back_us = back_us
        self.front_us = front_us
        # Outside back..front the crank jams, so this range is the real limit.
        self._low_us = min(back_us, front_us)
        self._high_us = max(back_us, front_us)
        self.us = None             # last commanded pulse width; None until the first command
        self.pwm = PWM(Pin(pin))
        self.pwm.freq(50)
        self.off()

    def set_us(self, us):
        us = max(self._low_us, min(self._high_us, int(us)))
        self.us = us
        self.pwm.duty_ns(us * 1000)

    def off(self):
        self.pwm.duty_ns(0)        # no pulses; these servos still hold their last target


class PicoPusher:
    """Both Scotch-yoke pushers: close() ramps out, holds, ramps back, then stops the PWM."""

    def __init__(self, left_pin, right_pin, l_back_us, l_front_us, r_back_us, r_front_us,
                 ramp_ms=600, hold_ms=300, stagger_ms=300):
        self.left = Servo(left_pin, l_back_us, l_front_us)
        self.right = Servo(right_pin, r_back_us, r_front_us)
        self.ramp_ms = ramp_ms
        self.hold_ms = hold_ms
        self.stagger_ms = stagger_ms   # park() only: its moves are full speed

    def _ramp(self, to_front):
        # Integer steps from the last command; the final step lands exactly on the mark.
        left, right = self.left, self.right
        l0, r0 = left.us, right.us
        l1 = left.front_us if to_front else left.back_us
        r1 = right.front_us if to_front else right.back_us
        steps = max(1, self.ramp_ms // FRAME_MS)
        for i in range(1, steps + 1):
            left.set_us(l0 + (l1 - l0) * i // steps)
            right.set_us(r0 + (r1 - r0) * i // steps)
            time.sleep_ms(FRAME_MS)
        time.sleep_ms(SETTLE_MS)

    def close(self):
        """Ramp out to the front marks, hold, ramp back. Parks first if needed."""
        if self.left.us is None or self.right.us is None:
            self.park()
        try:
            self._ramp(True)
            time.sleep_ms(self.hold_ms)
            self._ramp(False)
        finally:
            self.off()

    def park(self):
        """Send both pushers to the back marks (start-up, position unknown)."""
        # Staggered starts spare the battery and the small slide switch.
        try:
            self.left.set_us(self.left.back_us)
            time.sleep_ms(self.stagger_ms)
            self.right.set_us(self.right.back_us)
            time.sleep_ms(PARK_MOVE_MS)
        finally:
            self.off()

    def off(self):
        """Stop the pulses on both pins."""
        self.left.off()
        self.right.off()
