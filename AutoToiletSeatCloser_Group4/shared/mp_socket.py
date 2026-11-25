"""Makes a normal-Python socket look like a MicroPython one (read/write) for umqtt_simple.
Used on the Pi only; mqtt_service.py plugs it in automatically."""
import socket as _socket

getaddrinfo = _socket.getaddrinfo


class _MicroPythonStyleSocket:
    def __init__(self):
        self._s = _socket.socket()
        self._blocking = True

    def settimeout(self, seconds):
        self._blocking = seconds is None or seconds > 0
        self._s.settimeout(seconds)

    def setblocking(self, flag):
        self._blocking = flag
        self._s.setblocking(flag)

    def connect(self, address):
        self._s.connect(address)

    def write(self, buf, n=None):
        if isinstance(buf, str):
            buf = buf.encode()
        data = bytes(buf if n is None else memoryview(buf)[:n])
        self._s.sendall(data)
        return len(data)

    def read(self, n):
        if self._blocking:
            return self._read_exactly(n)
        # Non-blocking: return None straight away if nothing has arrived.
        try:
            first = self._s.recv(n)
        except (BlockingIOError, InterruptedError):
            return None
        if not first:
            return b""          # the other side closed the connection
        # Something arrived: wait (briefly) for the rest of it.
        self._s.settimeout(5)
        try:
            return first + self._read_exactly(n - len(first))
        finally:
            self._s.setblocking(False)

    def _read_exactly(self, n):
        out = b""
        while len(out) < n:
            chunk = self._s.recv(n - len(out))
            if not chunk:
                break
            out += chunk
        return out

    def close(self):
        self._s.close()


def socket():
    return _MicroPythonStyleSocket()
