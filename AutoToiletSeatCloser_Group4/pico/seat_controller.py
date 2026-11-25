"""The seat state machine: DOWN -> UP -> CLOSING -> DOWN, or CLOSING -> FAULT.
Hardware, MQTT, clock and settings are passed in, so this file never touches them directly."""
import os

import seat_topics as T

DEBOUNCE_MS = 500      # a sensor change must hold this long to count
SETTLE_MS = 1000       # wait after the push before checking it worked
VERIFY_READS = 5       # sensor reads used for that check (majority wins)


def new_boot_id():
    """A random 32-bit number that identifies this power-up."""
    return int.from_bytes(os.urandom(4), "big")


class SeatController:
    def __init__(self, sensor, pusher, mqtt, clock, store,
                 debounce_ms=DEBOUNCE_MS, settle_ms=SETTLE_MS,
                 boot_id=None, boot_msg="Seat controller started"):
        self.sensor = sensor
        self.pusher = pusher
        self.mqtt = mqtt
        self.clock = clock
        self.store = store
        self.debounce_ms = debounce_ms
        self.settle_ms = settle_ms
        # seq restarts at every boot, so the Pi tells messages apart by (boot, seq).
        self.boot = new_boot_id() if boot_id is None else boot_id
        self.boot_msg = boot_msg
        self.last_close_ms = None      # when the last close started (for diagnostics)

        settings = store.load()
        timer = settings.get("auto_close_s")
        self.timer_s = timer if T.valid_timer(timer) else 30

        self.state = T.DOWN
        self.up_since_ms = None        # when the seat went up
        self.timer_start_ms = None     # when the auto-close countdown started
        self.pending_close = None      # "manual" when the web page asked
        self.seq = 0
        self._stable = False           # debounced sensor reading
        self._candidate = False        # newest raw reading
        self._candidate_since_ms = 0
        self._announced = False        # has the boot state been published?

        mqtt.subscribe(T.CMD, self.handle_command)
        mqtt.on_connected(self.on_connected)

    def start(self):
        """Read the sensor once so we start in the right state."""
        up = self._read_majority()
        now = self.clock.now_ms()
        self._stable = self._candidate = up
        self._candidate_since_ms = now
        if up:
            self.state = T.UP
            self.up_since_ms = now
            self._start_timer()
        print("Seat controller started: seat %s, auto-close %s"
              % (self.state, self._timer_text()))

    def update(self):
        """One pass of the main loop: sensor, timer, and any close request."""
        self._read_sensor()
        reason = self.pending_close
        self.pending_close = None
        if (reason is None and self.state == T.UP
                and self.timer_start_ms is not None
                and self.clock.since_ms(self.timer_start_ms) >= self.timer_s * 1000):
            reason = T.REASON_AUTO
        if reason is not None and self.state in (T.UP, T.FAULT):
            self._close(reason)      # (someone may have lowered it meanwhile)

    def on_connected(self):
        """After every (re)connect: send the current config and state (not queued; they are snapshots)."""
        self._publish_config()
        if not self._announced:
            self._announced = True
            self._publish_state(None, T.REASON_BOOT, queue=False)
            self.log(T.INFO, "boot", self.boot_msg, queue=False)
        else:
            self._publish_state(self.state, T.REASON_RECONNECT, queue=False)
            self.log(T.INFO, "reconnected", "MQTT connection restored", queue=False)

    def handle_command(self, topic, cmd):
        """A message on seat/cmd."""
        if not isinstance(cmd, dict):
            self.log(T.WARN, "cmd_rejected", "Command is not a JSON object")
            return
        name = cmd.get("cmd")
        cmd_id = cmd.get("id")
        if name == T.CMD_CLOSE:
            if self.state in (T.UP, T.FAULT):
                self.pending_close = T.REASON_MANUAL
                self.log(T.INFO, "cmd_received", "Manual close requested", cmd_id)
            else:
                self.log(T.INFO, "close_skipped",
                         "Close ignored: seat is %s" % self.state, cmd_id)
        elif name == T.CMD_SET_TIMER:
            seconds = cmd.get("seconds")
            if not T.valid_timer(seconds):
                self.log(T.WARN, "cmd_rejected",
                         "set_timer needs 0 or %d-%d seconds, got %s"
                         % (T.TIMER_MIN_S, T.TIMER_MAX_S, repr(seconds)), cmd_id)
                return
            self.timer_s = seconds
            self.store.save({"auto_close_s": seconds})
            if self.state == T.UP:
                self._start_timer()          # restart the countdown
            self._publish_config()
            self.log(T.INFO, "cmd_received",
                     "Auto-close set to %s" % self._timer_text(), cmd_id)
        else:
            self.log(T.WARN, "cmd_rejected",
                     "Unknown command %s" % repr(name), cmd_id)

    def log(self, level, event, msg, cmd_id=None, queue=True):
        """Print and send to seat/log; queue=True keeps it for the next reconnect if offline."""
        print("[%s] %s: %s" % (level, event, msg))
        self.seq += 1
        data = {"level": level, "event": event, "msg": msg,
                "ts": self.clock.iso_utc(), "seq": self.seq, "boot": self.boot}
        if cmd_id is not None:
            data["cmd_id"] = cmd_id
        self.mqtt.publish(T.LOG, data, queue=queue)

    # ---------- the state machine ----------
    def _read_sensor(self):
        raw = self.sensor.is_up()
        now = self.clock.now_ms()
        if raw != self._candidate:
            self._candidate = raw
            self._candidate_since_ms = now
        elif raw != self._stable and self.clock.since_ms(
                self._candidate_since_ms) >= self.debounce_ms:
            self._stable = raw
            self._sensor_changed(raw)

    def _sensor_changed(self, up):
        if up and self.state == T.DOWN:
            self._set_state(T.UP, T.REASON_SENSOR)
            self._start_timer()
        elif not up and self.state in (T.UP, T.FAULT):
            self.timer_start_ms = None
            self._set_state(T.DOWN, T.REASON_BY_HAND)

    def _start_timer(self):
        self.timer_start_ms = self.clock.now_ms() if self.timer_s > 0 else None

    def _close(self, reason):
        """Push the seat down, then check that it actually went down."""
        self.timer_start_ms = None
        self.last_close_ms = self.clock.now_ms()
        self._set_state(T.CLOSING, reason)
        self.log(T.INFO, "close_started", "Pushing the seat down (%s)" % reason)
        self.clock.feed()            # the move blocks ~2 s
        try:
            self.pusher.close()
        except Exception as e:
            self.log(T.ERROR, "pusher_error", "Pusher failed: %s" % repr(e))
        self.clock.sleep_ms(self.settle_ms)
        up = self._read_majority()
        self._stable = self._candidate = up
        self._candidate_since_ms = self.clock.now_ms()
        if up:
            self._set_state(T.FAULT, T.REASON_CLOSE_FAILED)
            self.log(T.ERROR, "close_failed",
                     "Seat still detected UP after closing; servos stopped")
        else:
            self._set_state(T.DOWN, reason)
            self.log(T.INFO, "close_done", "Seat closed (%s)" % reason)

    def _read_majority(self):
        ups = 0
        for i in range(VERIFY_READS):
            if self.sensor.is_up():
                ups += 1
            if i < VERIFY_READS - 1:
                self.clock.sleep_ms(20)
        return ups * 2 > VERIFY_READS

    def _set_state(self, new_state, reason):
        prev = self.state
        up_for_s = None
        now = self.clock.now_ms()
        if new_state == T.UP:
            self.up_since_ms = now
        elif new_state == T.DOWN and self.up_since_ms is not None:
            up_for_s = round(self.clock.since_ms(self.up_since_ms) / 1000, 1)
            self.up_since_ms = None
        self.state = new_state
        print("Seat %s -> %s (%s)" % (prev, new_state, reason))
        self._publish_state(prev, reason, up_for_s)

    def _publish_state(self, prev, reason, up_for_s=None, queue=True):
        self.seq += 1
        self.mqtt.publish(T.STATE, {
            "state": self.state, "prev": prev, "reason": reason,
            "up_for_s": up_for_s, "ts": self.clock.iso_utc(), "seq": self.seq,
            "boot": self.boot,
        }, retain=True, queue=queue)

    def _publish_config(self):
        self.mqtt.publish(T.CONFIG, {"auto_close_s": self.timer_s,
                                     "ts": self.clock.iso_utc()}, retain=True)

    def _timer_text(self):
        return "%d s" % self.timer_s if self.timer_s else "off"
