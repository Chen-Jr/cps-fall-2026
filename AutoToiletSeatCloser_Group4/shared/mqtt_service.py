"""MqttService: a small QoS 1 MQTT client that runs on both the Pico (MicroPython) and the Pi.
Reconnects by itself, queues chosen messages while offline and runs handlers only from poll().
Built on umqtt_simple (micropython-lib, MIT License)."""
import json
import sys
import time

import umqtt_simple

MICROPYTHON = sys.implementation.name == "micropython"
if not MICROPYTHON:
    import mp_socket                  # gives umqtt the socket methods it expects
    umqtt_simple.socket = mp_socket

try:
    from time import ticks_ms, ticks_diff, ticks_add     # MicroPython
except ImportError:
    def ticks_ms():
        return int(time.monotonic() * 1000)

    def ticks_diff(a, b):
        return a - b

    def ticks_add(a, b):
        return a + b

QOS = 1
IO_TIMEOUT_S = 5                   # never wait longer than this on the network
RETRY_DELAYS_S = (2, 5, 10, 30)    # wait between reconnect tries
OUTBOX_MAX = 50                    # queued messages kept while offline (~0.5 KB each)
ONLINE = "online"
OFFLINE_CLEAN = "offline:clean"
OFFLINE_UNEXPECTED = "offline:unexpected"


class _TimeoutSocket:
    """Wraps the client's socket so umqtt can never leave it fully blocking."""
    # umqtt's wait_msg() calls setblocking(True), which would otherwise wait forever for a lost PUBACK.

    def __init__(self, sock, timeout_s):
        self._sock = sock
        self._timeout_s = timeout_s

    def setblocking(self, flag):
        if flag:
            self._sock.settimeout(self._timeout_s)
        else:
            self._sock.setblocking(False)

    def settimeout(self, seconds):
        self._sock.settimeout(seconds)

    def read(self, n):
        return self._sock.read(n)

    def write(self, *args):
        return self._sock.write(*args)

    def close(self):
        self._sock.close()


class _NoLock:
    """Stands in for a thread lock when there are no threads (the Pico)."""
    def __enter__(self):
        return self

    def __exit__(self, *args):
        return False


def topic_matches(pattern, topic):
    """True if topic matches a subscription pattern with + and # wildcards."""
    if pattern == topic:
        return True
    p_parts = pattern.split("/")
    t_parts = topic.split("/")
    for i, p in enumerate(p_parts):
        if p == "#":
            return True
        if i >= len(t_parts):
            return False
        if p != "+" and p != t_parts[i]:
            return False
    return len(p_parts) == len(t_parts)


class MqttService:
    def __init__(self, client_id, host, port=1883, keepalive=30,
                 user=None, password=None, status_topic=None,
                 io_timeout_s=IO_TIMEOUT_S, feed=None, outbox_max=OUTBOX_MAX):
        """status_topic: gets "online" on connect, "offline:clean" on close() and
        "offline:unexpected" as the last will. feed: called before every network call (watchdog)."""
        self.client_id = client_id
        self.host = host
        self.port = port
        self.keepalive = keepalive
        self.user = user
        self.password = password
        self.status_topic = status_topic
        self.io_timeout_s = io_timeout_s
        self.outbox_max = outbox_max
        self.is_connected = False
        # About the last outage; read-only for callers.
        self.last_lost_reason = None   # why the last live connection was lost
        self.lost_at_ms = None         # ticks_ms() when that happened
        self.connect_attempts = 0      # failed connect tries since then
        self.offline_ms = None         # how long the last outage lasted (set on reconnect)
        self.outbox_dropped = 0        # queued messages thrown away because the outbox was full
        self._feed = feed
        self._client = None
        self._subs = []                # [(pattern, handler)]
        self._connected_handlers = []
        self._inbox = []               # [(topic, data)] waiting for poll()
        self._outbox = []              # [[topic, data, queued_at_ms]] waiting for a connection
        self._lock = _NoLock()
        self._failures = 0
        self._next_try_ms = ticks_ms()
        self._last_ping_ms = ticks_ms()
        self._just_connected = False
        self._thread_running = False

    # ---------- setting up ----------
    def subscribe(self, pattern, handler):
        """Call handler(topic, data) for every message matching pattern."""
        self._subs.append((pattern, handler))
        if self.is_connected:
            with self._lock:
                try:
                    self._client_call(self._client.subscribe, pattern.encode(), QOS)
                except Exception as e:
                    self._lost("subscribe failed: %s" % e)

    def on_connected(self, handler):
        """Call handler() after every successful (re)connect."""
        self._connected_handlers.append(handler)

    @property
    def outbox_len(self):
        """Number of queued messages waiting for a connection."""
        return len(self._outbox)

    # ---------- connecting ----------
    def connect(self):
        """Try to connect now. Returns True/False; never raises."""
        with self._lock:
            ok = self._connect()
        self._run_pending()
        return ok

    def _connect(self):
        self._drop_socket()
        client = umqtt_simple.MQTTClient(
            self.client_id, self.host, port=self.port,
            user=self.user, password=self.password, keepalive=self.keepalive)
        client.set_callback(self._on_raw_message)
        if self.status_topic:
            client.set_last_will(self.status_topic.encode(), OFFLINE_UNEXPECTED.encode(),
                                 retain=True, qos=QOS)
        self._client = client
        try:
            self._feed_watchdog()
            client.connect(timeout=self.io_timeout_s)
            client.sock = _TimeoutSocket(client.sock, self.io_timeout_s)
            self._restore_timeout()
            for pattern, _ in self._subs:
                self._client_call(client.subscribe, pattern.encode(), QOS)
            if self.status_topic:
                self._client_call(client.publish, self.status_topic.encode(),
                                  ONLINE.encode(), retain=True, qos=QOS)
        except Exception as e:
            self._lost("connect to %s:%s failed: %s" % (self.host, self.port, e))
            return False
        if not self._flush_outbox():
            return False
        self.is_connected = True
        self._failures = 0
        self._last_ping_ms = ticks_ms()
        self._just_connected = True
        if self.lost_at_ms is not None:
            self.offline_ms = ticks_diff(ticks_ms(), self.lost_at_ms)
        print("MQTT connected to %s:%s as %s" % (self.host, self.port, self.client_id))
        return True

    def _flush_outbox(self):
        # Oldest first; an entry is removed only after its publish succeeded.
        # Never retained, so an old replayed state can't become the broker's "current" one.
        while self._outbox:
            topic, data, queued_at_ms = self._outbox[0]
            data["queued_ms"] = ticks_diff(ticks_ms(), queued_at_ms)
            try:
                self._client_call(self._client.publish, topic.encode(),
                                  json.dumps(data).encode(), retain=False, qos=QOS)
            except Exception as e:
                self._lost("sending queued messages failed: %s" % e)
                return False
            self._outbox.pop(0)
        return True

    def _lost(self, why):
        was_connected = self.is_connected
        self.is_connected = False
        self._drop_socket()
        delay = RETRY_DELAYS_S[min(self._failures, len(RETRY_DELAYS_S) - 1)]
        self._failures += 1
        self._next_try_ms = ticks_add(ticks_ms(), delay * 1000)
        if was_connected:
            self.last_lost_reason = why
            self.lost_at_ms = ticks_ms()
            self.connect_attempts = 0
            print("MQTT connection lost (%s); retrying in %d s" % (why, delay))
        else:
            self.connect_attempts += 1
            print("MQTT %s; retrying in %d s" % (why, delay))

    def _client_call(self, method, *args, **kwargs):
        # Feed the watchdog first, then restore the timeout (check_msg() leaves the socket non-blocking).
        self._feed_watchdog()
        result = method(*args, **kwargs)
        self._restore_timeout()
        return result

    def _restore_timeout(self):
        self._client.sock.settimeout(self.io_timeout_s)

    def _feed_watchdog(self):
        if self._feed is not None:
            self._feed()

    def _drop_socket(self):
        if self._client is not None and self._client.sock is not None:
            try:
                self._client.sock.close()
            except Exception:
                pass
        self._client = None

    def reset(self, reason="reset"):
        """Forget the connection (e.g. WiFi lost) and any unhandled received messages."""
        with self._lock:
            if self.is_connected:
                self._lost(reason)
            # A "close" command run minutes later would be unsafe, so drop it.
            self._inbox = []

    def retry_now(self):
        """Let the next poll() reconnect straight away, skipping the backoff."""
        with self._lock:
            self._failures = 0
            self._next_try_ms = ticks_ms()

    # ---------- sending ----------
    def publish(self, topic, data, retain=False, queue=False):
        """Send data (dict/list -> JSON, else text). Returns True if sent now, False if not (never raises).
        queue=True (dicts only) keeps an unsent message and sends it after the next reconnect."""
        if queue and not isinstance(data, dict):
            raise ValueError("only dict payloads can be queued")
        # Taken before the send: a send that times out takes io_timeout_s.
        started_ms = ticks_ms()
        if isinstance(data, (dict, list)):
            payload = json.dumps(data)
        else:
            payload = str(data)
        with self._lock:
            if self.is_connected:
                try:
                    self._client_call(self._client.publish, topic.encode(),
                                      payload.encode(), retain=retain, qos=QOS)
                    return True
                except Exception as e:
                    self._lost("publish failed: %s" % e)
            if queue:
                self._enqueue(topic, data, started_ms)
            return False

    def _enqueue(self, topic, data, queued_at_ms):
        # A failed send may still have reached the broker, so receivers must dedup.
        if len(self._outbox) >= self.outbox_max:
            self._outbox.pop(0)
            self.outbox_dropped += 1
        self._outbox.append([topic, dict(data), queued_at_ms])

    # ---------- receiving ----------
    def _on_raw_message(self, topic, msg):
        # Called by umqtt, possibly in the middle of a publish(): only queue.
        try:
            topic = topic.decode()
            text = msg.decode()
        except Exception:
            return
        try:
            data = json.loads(text)
        except ValueError:
            data = text
        self._inbox.append((topic, data))

    def poll(self):
        """Call often (every 10-100 ms): reconnects, keeps alive and runs handlers."""
        with self._lock:
            if not self.is_connected:
                if ticks_diff(ticks_ms(), self._next_try_ms) >= 0:
                    self._connect()
            else:
                try:
                    for _ in range(20):            # read what's waiting, not forever
                        if self._client_call(self._client.check_msg) is None:
                            break
                    if self.keepalive and ticks_diff(
                            ticks_ms(), self._last_ping_ms) >= self.keepalive * 500:
                        self._client_call(self._client.ping)
                        self._last_ping_ms = ticks_ms()
                except Exception as e:
                    if isinstance(e, OSError) and e.args and e.args[0] == -1:
                        self._lost("the broker closed the connection")
                    else:
                        self._lost("read failed: %s" % e)
        self._run_pending()

    def _run_pending(self):
        if self._just_connected:
            self._just_connected = False
            for handler in self._connected_handlers:
                self._call(handler)
        with self._lock:
            messages = self._inbox
            self._inbox = []
        for topic, data in messages:
            for pattern, handler in self._subs:
                if topic_matches(pattern, topic):
                    self._call(handler, topic, data)

    def _call(self, handler, *args):
        try:
            handler(*args)
        except Exception as e:
            # A bug in one handler must not stop the whole program.
            print("MQTT handler error:", repr(e))
            if not MICROPYTHON:
                import traceback
                traceback.print_exc()

    # ---------- shutting down ----------
    def close(self):
        """Publish offline:clean and disconnect."""
        self._thread_running = False
        with self._lock:
            if self.is_connected:
                try:
                    if self.status_topic:
                        self._client_call(self._client.publish, self.status_topic.encode(),
                                          OFFLINE_CLEAN.encode(), retain=True, qos=QOS)
                    self._feed_watchdog()
                    self._client.disconnect()
                except Exception:
                    pass
            self.is_connected = False
            self._drop_socket()

    # ---------- normal Python only ----------
    def start_background(self, interval_s=0.05):
        """Normal Python only: call poll() from a background thread."""
        if MICROPYTHON:
            raise RuntimeError("start_background() is for normal Python; "
                               "call poll() in your loop on the Pico")
        import threading
        self._lock = threading.RLock()
        self._thread_running = True

        def run():
            while self._thread_running:
                self.poll()
                time.sleep(interval_s)

        threading.Thread(target=run, name="mqtt-poll", daemon=True).start()
