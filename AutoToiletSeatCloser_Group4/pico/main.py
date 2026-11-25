"""Pico W entry point (runs at power-up): sensor, servos, auto-close and MQTT.
Auto-close works offline; MQTT reconnects by itself and network events go to net.log on flash."""
import os
import socket
import sys
import time

import machine
import network
import ntptime

import config
import seat_topics as T
from clock import Clock
from mqtt_service import MqttService
from net_watch import FlashLog, NetWatch, mem_free, or_none, read_rssi
from pico_hardware import PicoPusher, PicoSensor
from seat_controller import SeatController
from settings_store import SettingsStore

LOOP_MS = 20
BOOT_WIFI_WAIT_MS = 15000
WDT_TIMEOUT_MS = 8000           # the rp2 maximum is about 8.3 s
MQTT_IO_TIMEOUT_S = 3           # capped here with the watchdog on: a connect waits twice per feed
NTP_HOST = "pool.ntp.org"
NTP_PORT = 123
PM_NONE = 0xa11140              # "power save off", for firmware without network.WLAN.PM_NONE
LOOP_ERROR_PAUSE_MS = 1000      # after a failed loop pass, so a repeating error can't spin
REPORTED_LOOP_ERRORS = 3        # per run of failing passes, so they can't flush older history
RESET_AFTER_FAILED_PASSES = 30  # with the watchdog on: ~30 s of solid failure -> reset
RESET_CAUSES = (("PWRON_RESET", "power-on"), ("WDT_RESET", "watchdog"),
                ("HARD_RESET", "hard"), ("SOFT_RESET", "soft"),
                ("DEEPSLEEP_RESET", "deep sleep"))


def resolve_ntp_host(host):
    """The NTP server's IP, or None. Done once at boot: DNS has no timeout and could outlast the watchdog."""
    try:
        return socket.getaddrinfo(host, NTP_PORT)[0][-1][0]
    except (OSError, IndexError) as e:
        print("Could not look up NTP server %s: %r" % (host, e))
        return None


def sync_time():
    """Set the clock from NTP so messages carry timestamps."""
    try:
        ntptime.settime()
        print("Clock set from NTP")
        return True
    except Exception as e:
        print("NTP failed:", repr(e))
        return False


def set_wifi_country(code):
    # Must be set before the radio starts. Older firmware only has rp2.country().
    if hasattr(network, "country"):
        network.country(code)
    else:
        import rp2
        rp2.country(code)


def wifi_power_save_off(wlan):
    """Turn WiFi power save off (a known cause of Pico W drops); returns the pm value or None."""
    try:
        wlan.config(pm=getattr(network.WLAN, "PM_NONE", PM_NONE))
    except Exception as e:
        print("Could not turn WiFi power save off:", repr(e))
        return None
    try:
        pm = wlan.config("pm")
    except Exception:
        return None                # set worked; this firmware just can't read it back
    print("WiFi power save: %s" % hex(pm))
    return pm


def start_wifi(clock):
    """Start WiFi and wait up to 15 s. Returns (wlan, pm)."""
    set_wifi_country(getattr(config, "WIFI_COUNTRY", "CA"))
    wlan = network.WLAN(network.STA_IF)
    wlan.active(True)
    pm = wifi_power_save_off(wlan)
    wlan.connect(config.WIFI_SSID, config.WIFI_PASSWORD)
    print("Connecting to WiFi", config.WIFI_SSID)
    start = clock.now_ms()
    while not wlan.isconnected() and clock.since_ms(start) < BOOT_WIFI_WAIT_MS:
        time.sleep_ms(200)
    print("WiFi connected" if wlan.isconnected() else "No WiFi yet; running offline")
    return wlan, pm


def start_watchdog(clock):
    """Start the hardware watchdog if config.WATCHDOG is True (it can't be stopped once started)."""
    if not getattr(config, "WATCHDOG", False):
        return None
    wdt = machine.WDT(timeout=WDT_TIMEOUT_MS)
    clock.watchdog_feed = wdt.feed
    return wdt


def reset_cause_text():
    """Why the Pico last reset, e.g. "3 (watchdog)"."""
    cause = machine.reset_cause()
    for name, text in RESET_CAUSES:
        if getattr(machine, name, None) == cause:
            return "%d (%s)" % (cause, text)
    return "%d" % cause


def report_loop_error(e, controller, flash_log):
    """Report an unexpected error to the console, net.log and the Pi."""
    sys.print_exception(e)
    flash_log.write("loop error", e)
    try:
        controller.log(T.ERROR, "loop_error", repr(e))
    except Exception as log_error:
        print("Could not log the loop error:", repr(log_error))


def run_loop(steps, controller, flash_log, clock, reset_after=None):
    """Run the loop steps forever; an error in one step is reported and the loop goes on.
    reset_after: reset after this many failed passes in a row (the loop still feeds the watchdog)."""
    failed_passes = 0
    while True:
        clock.feed()
        failed = False
        for step in steps:
            try:
                step()
            except Exception as e:
                failed = True
                if failed_passes < REPORTED_LOOP_ERRORS:
                    report_loop_error(e, controller, flash_log)
                else:
                    sys.print_exception(e)
        failed_passes = failed_passes + 1 if failed else 0
        if reset_after is not None and failed_passes >= reset_after:
            flash_log.write("resetting after %d failed loop passes" % failed_passes)
            machine.reset()            # boot parks the pushers: a safe state
        clock.sleep_ms(LOOP_ERROR_PAUSE_MS if failed else LOOP_MS)


def main():
    clock = Clock()
    flash_log = FlashLog(clock)
    wlan, pm = start_wifi(clock)
    ntp_ip = resolve_ntp_host(getattr(config, "NTP_HOST", NTP_HOST)) if wlan.isconnected() else None
    if ntp_ip is not None:
        ntptime.host = ntp_ip      # retries then skip DNS
    time_set = ntp_ip is not None and sync_time()

    pusher = PicoPusher(config.SERVO_L_PIN, config.SERVO_R_PIN,
                        config.SERVO_L_BACK_US, config.SERVO_L_FRONT_US,
                        config.SERVO_R_BACK_US, config.SERVO_R_FRONT_US,
                        ramp_ms=config.CLOSE_RAMP_MS, hold_ms=config.CLOSE_HOLD_MS)
    pusher.park()
    # Started only now: the boot WiFi wait, DNS and park() take longer than 8 s.
    watchdog = start_watchdog(clock)
    io_timeout_s = getattr(config, "MQTT_IO_TIMEOUT_S", MQTT_IO_TIMEOUT_S)
    if watchdog is not None:
        io_timeout_s = min(io_timeout_s, MQTT_IO_TIMEOUT_S)
    mqtt = MqttService(config.CLIENT_ID, config.MQTT_HOST, config.MQTT_PORT,
                       keepalive=30, status_topic=T.STATUS,
                       io_timeout_s=io_timeout_s, feed=clock.feed)
    store = SettingsStore("settings.json",
                          {"auto_close_s": config.DEFAULT_AUTO_CLOSE_S})
    boot_msg = ("Seat controller started; reset_cause=%s watchdog=%s fw=%s rssi=%s pm=%s "
                "mem_free=%s" % (reset_cause_text(), "on" if watchdog else "off",
                                 os.uname().release, or_none(read_rssi(wlan)),
                                 "none" if pm is None else hex(pm), or_none(mem_free())))
    flash_log.write("boot " + boot_msg)
    controller = SeatController(PicoSensor(config.IR_PIN), pusher, mqtt,
                                clock, store, boot_msg=boot_msg)
    controller.start()
    # With the watchdog on, only retry NTP with an address resolved at boot (no DNS in the loop).
    net = NetWatch(wlan, mqtt, controller, clock, flash_log,
                   config.WIFI_SSID, config.WIFI_PASSWORD, sync_time, time_set,
                   ntp_retry=watchdog is None or ntp_ip is not None)

    try:
        run_loop((net.step, controller.update), controller, flash_log, clock,
                 reset_after=None if watchdog is None else RESET_AFTER_FAILED_PASSES)
    finally:
        pusher.off()
        mqtt.close()


main()
