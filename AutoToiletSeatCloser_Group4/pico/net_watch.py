"""Keeps WiFi joined and MQTT polled, and logs why each outage happened (to the Pi and net.log)."""
import gc
import os
import sys

import seat_topics as T

WIFI_RETRY_MS = 10000
WIFI_JOIN_STUCK_MS = 20000      # a join still unfinished this long after connect() is restarted
WIFI_JOINING = (1, 2)           # wlan.status(): joining, joined but no IP yet
NTP_RETRY_MS = 60000            # each NTP try blocks the loop for up to a second
RSSI_SAMPLE_MS = 10000          # RSSI can't be read once the link is gone, so keep a recent one
NET_LOG = "net.log"
NET_LOG_OLD = "net.log.1"
NET_LOG_MAX_BYTES = 8192        # then net.log becomes net.log.1: about 16 KB on flash at most
ST_SIZE = 6                     # index of the file size in os.stat()


def or_none(value):
    """value for a log line, with "none" for a missing reading."""
    return "none" if value is None else value


def read_rssi(wlan):
    """WiFi signal strength in dBm, or None if there is no link."""
    if not wlan.isconnected():
        return None
    try:
        return wlan.status("rssi")
    except (OSError, ValueError):
        return None


def mem_free():
    """Free heap in bytes, or None where gc can't tell."""
    reader = getattr(gc, "mem_free", None)
    return None if reader is None else reader()


def join_should_restart(status, since_try_ms):
    """True if wlan.connect() should be called now. A running join is left alone unless stuck,
    because calling connect() again restarts it and can keep the Pico offline."""
    if since_try_ms < WIFI_RETRY_MS:
        return False
    return status not in WIFI_JOINING or since_try_ms >= WIFI_JOIN_STUCK_MS


def ntp_retry_due(time_set, retry_allowed, since_last_try_ms):
    """True if NTP should be tried now (since_last_try_ms is None if never tried)."""
    if time_set or not retry_allowed:
        return False
    return since_last_try_ms is None or since_last_try_ms >= NTP_RETRY_MS


def format_net_restored(outage, offline_ms, attempts, rssi_now, uptime_s,
                        free_bytes, dropped_total):
    """The key=value text of a net_restored log."""
    return ('cause=%s reason="%s" wifi_status=%d offline_s=%.1f attempts=%d '
            'rssi_before=%s rssi_now=%s since_close_ms=%s uptime_s=%d '
            'mem_free=%s dropped=%d dropped_total=%d') % (
        "wifi" if outage["wifi"] else "mqtt", outage["reason"], outage["status"],
        (offline_ms or 0) / 1000, attempts, or_none(outage["rssi"]), or_none(rssi_now),
        or_none(outage["since_close_ms"]), uptime_s, or_none(free_bytes),
        dropped_total - outage["dropped"], dropped_total)


def _print_exception(exc, f):
    if hasattr(sys, "print_exception"):        # MicroPython
        sys.print_exception(exc, f)
    else:
        import traceback
        traceback.print_exception(type(exc), exc, exc.__traceback__, file=f)


class FlashLog:
    """Appends event lines to net.log on flash, keeping one older file."""

    def __init__(self, clock, path=NET_LOG, old_path=NET_LOG_OLD,
                 max_bytes=NET_LOG_MAX_BYTES):
        self.clock = clock
        self.path = path
        self.old_path = old_path
        self.max_bytes = max_bytes

    def write(self, text, exc=None):
        """Append one line (plus exc's traceback). Never raises OSError: flash trouble must not stop the loop."""
        try:
            self._rotate_if_full()
            with open(self.path, "a") as f:
                f.write("%s up=%ds %s\n" % (self.clock.iso_utc() or "no-clock",
                                            self.clock.now_ms() // 1000, text))
                if exc is not None:
                    _print_exception(exc, f)
        except OSError as e:
            print("Writing %s failed: %r" % (self.path, e))

    def _rotate_if_full(self):
        try:
            size = os.stat(self.path)[ST_SIZE]
        except OSError:
            return                     # no log yet
        if size < self.max_bytes:
            return
        try:
            os.remove(self.old_path)
        except OSError:
            pass                       # there was no older log
        os.rename(self.path, self.old_path)


class NetWatch:
    """Keeps WiFi joined and MQTT polled, and explains every outage."""

    def __init__(self, wlan, mqtt, controller, clock, flash_log, ssid, password,
                 sync_time, time_set, ntp_retry=True):
        """sync_time() sets the clock from NTP; time_set: boot already did; ntp_retry: False = never retry."""
        self.wlan = wlan
        self.mqtt = mqtt
        self.controller = controller
        self.clock = clock
        self.flash_log = flash_log
        self.ssid = ssid
        self.password = password
        self.sync_time = sync_time
        self.time_set = time_set
        self.ntp_retry = ntp_retry
        self.had_wifi = wlan.isconnected()
        now = clock.now_ms()
        self.last_wifi_try_ms = now
        # Boot already tried NTP if WiFi was up; otherwise try as soon as it is.
        self.last_ntp_try_ms = now if self.had_wifi else None
        self.last_rssi_ms = now
        self.rssi = read_rssi(wlan)
        self.outage = None             # facts about the current outage, or None
        self._seen_lost_at_ms = None   # mqtt.lost_at_ms of the last outage noticed
        mqtt.on_connected(self.on_connected)

    def step(self):
        """One pass of the main loop for the network side."""
        if self.wlan.isconnected():
            self._wifi_up()
        else:
            self._wifi_down()
        if (self.mqtt.lost_at_ms is not None
                and self.mqtt.lost_at_ms != self._seen_lost_at_ms):
            self._seen_lost_at_ms = self.mqtt.lost_at_ms
            self._start_outage()

    def _wifi_up(self):
        if not self.had_wifi:
            print("WiFi back")
            self.had_wifi = True
            self.mqtt.retry_now()      # skip the backoff built up while WiFi was gone
        since_ntp_ms = (None if self.last_ntp_try_ms is None
                        else self.clock.since_ms(self.last_ntp_try_ms))
        if ntp_retry_due(self.time_set, self.ntp_retry, since_ntp_ms):
            self.last_ntp_try_ms = self.clock.now_ms()
            self.clock.feed()
            self.time_set = self.sync_time()
        if self.clock.since_ms(self.last_rssi_ms) >= RSSI_SAMPLE_MS:
            self.last_rssi_ms = self.clock.now_ms()
            self.rssi = read_rssi(self.wlan)
        self.mqtt.poll()

    def _wifi_down(self):
        if self.had_wifi:
            print("WiFi lost")
            self.had_wifi = False
            self.mqtt.reset("WiFi lost (status %d)" % self.wlan.status())
        if self.outage is not None:
            self.outage["wifi"] = True
        if join_should_restart(self.wlan.status(),
                               self.clock.since_ms(self.last_wifi_try_ms)):
            self.last_wifi_try_ms = self.clock.now_ms()
            self.wlan.connect(self.ssid, self.password)

    def _start_outage(self):
        wifi_up = self.wlan.isconnected()
        last_close_ms = self.controller.last_close_ms
        # Snapshot now: a later failed publish may replace the reason before the report goes out.
        self.outage = {
            "wifi": not wifi_up,
            "reason": self.mqtt.last_lost_reason,
            "status": self.wlan.status(),
            "rssi": read_rssi(self.wlan) if wifi_up else self.rssi,
            "since_close_ms": (None if last_close_ms is None
                               else self.clock.since_ms(last_close_ms)),
            "dropped": self.mqtt.outbox_dropped,
        }
        self.flash_log.write('lost reason="%s" wifi=%s wifi_status=%d rssi=%s since_close_ms=%s'
                             % (self.outage["reason"], "up" if wifi_up else "down",
                                self.outage["status"], or_none(self.outage["rssi"]),
                                or_none(self.outage["since_close_ms"])))

    def on_connected(self):
        """After a reconnect (not the first connect): report the outage."""
        outage = self.outage
        if outage is None:
            return
        self.outage = None
        text = format_net_restored(outage, self.mqtt.offline_ms, self.mqtt.connect_attempts,
                                   read_rssi(self.wlan), self.clock.now_ms() // 1000,
                                   mem_free(), self.mqtt.outbox_dropped)
        self.flash_log.write("restored " + text)
        self.controller.log(T.WARN, "net_restored", text)
