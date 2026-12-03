#!/usr/bin/env python3
"""
Project 769 — Local PC Web View Server (`D:\\Program\\GA program\\Project 769\\Web view\\pc_server.py`)
Zero external dependencies required (uses Python 3 standard library `http.server`).

Features:
  1. Automatically searches for an open localhost port/address on the PC (matching Data Collection:
     tries friendly ports `(5050, 8769, 8090, 8080)` first, then falls back to `0` so the OS picks
     any guaranteed free port on the PC).
  2. Hosts the PC Web View UI (`index.html`, `client.js`) at `http://127.0.0.1:<open_port>`.
  3. Saves telemetry CSVs, 14-channel AS7343 spectral CSVs, full session JSONs (with Box Plot &
     Histogram stats), camera snapshots, and chart PNGs directly into:
     `D:\\Program\\GA program\\Project 769\\Web view\\saved_data\\`
  4. Automatically opens the PC's default web browser to the selected open URL on startup.
"""

import argparse
import base64
import json
import os
import sys
import webbrowser
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
SAVE_DIR = os.path.join(BASE_DIR, "saved_data")
os.makedirs(SAVE_DIR, exist_ok=True)


class PCWebViewHandler(SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=BASE_DIR, **kwargs)

    def log_message(self, format, *args):
        pass  # Keep console clean

    def end_headers(self):
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type")
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def do_OPTIONS(self):
        self.send_response(204)
        self.end_headers()

    def do_GET(self):
        if self.path.startswith("/pc/ping"):
            self._send_json({
                "status": "ok",
                "save_dir": SAVE_DIR,
                "server_addr": f"{self.server.server_address[0]}:{self.server.server_address[1]}",
                "files": sorted(os.listdir(SAVE_DIR)),
            })
            return
        super().do_GET()

    def do_POST(self):
        if self.path.startswith("/pc/save_file"):
            try:
                length = int(self.headers.get("Content-Length", "0"))
                raw = self.rfile.read(length)
                data = json.loads(raw.decode("utf-8"))

                filename = os.path.basename(data.get("filename", "export.dat"))
                content = data.get("content", "")
                encoding = data.get("encoding", "utf-8")

                out_path = os.path.join(SAVE_DIR, filename)
                if encoding == "base64":
                    with open(out_path, "wb") as f:
                        f.write(base64.b64decode(content))
                else:
                    with open(out_path, "w", encoding="utf-8", newline="") as f:
                        f.write(content)

                print(f"[SAVED] {out_path}")
                self._send_json({
                    "status": "ok",
                    "filename": filename,
                    "saved_path": out_path,
                })
            except Exception as e:
                self._send_json({"status": "error", "message": str(e)}, status=500)
            return

        self._send_json({"status": "error", "message": f"Unknown endpoint: {self.path}"}, status=404)

    def _send_json(self, obj: dict, status: int = 200):
        body = json.dumps(obj).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def bind_first_available_server(preferred_host: str, preferred_port: int):
    """
    Same auto-discovery pattern as Data Collection (`edge_impulse_collector.py`):
    Tries the preferred port first, then friendly candidate ports `(5050, 8769, 8090, 8080)`,
    and finally port `0` (where the OS automatically assigns any guaranteed open port on the PC).
    Also falls back across candidate local bind addresses if needed.
    """
    candidate_hosts = []
    for h in (preferred_host, "127.0.0.1", "localhost", "0.0.0.0"):
        if h and h not in candidate_hosts:
            candidate_hosts.append(h)

    candidate_ports = []
    for p in (preferred_port, 5050, 8769, 8090, 8080, 0):
        if p is not None and p not in candidate_ports:
            candidate_ports.append(p)

    for host in candidate_hosts:
        for port in candidate_ports:
            try:
                srv = ThreadingHTTPServer((host, port), PCWebViewHandler)
                return srv, host
            except OSError:
                continue

    # Final fallback: OS-assigned ephemeral port on loopback
    srv = ThreadingHTTPServer(("127.0.0.1", 0), PCWebViewHandler)
    return srv, "127.0.0.1"


def main():
    parser = argparse.ArgumentParser(description="Project 769 Local PC Web View Server")
    parser.add_argument("--host", default="127.0.0.1", help="Preferred bind address (default: 127.0.0.1)")
    parser.add_argument("--port", type=int, default=5050, help="Preferred port (default: 5050; auto-searches if busy)")
    parser.add_argument("--no-browser", action="store_true", help="Do not auto-open browser on start")
    args = parser.parse_args()

    server, bound_host = bind_first_available_server(args.host, args.port)
    actual_port = server.server_address[1]
    display_host = "127.0.0.1" if bound_host in ("0.0.0.0", "") else bound_host
    url = f"http://{display_host}:{actual_port}"

    print("=" * 72)
    print("  Project 769 — PC Web View Console Running!")
    print(f"  Local Web UI URL : {url}")
    print(f"  Local Save Dir   : {SAVE_DIR}")
    print("  Press Ctrl+C to stop server.")
    print("=" * 72)

    if not args.no_browser:
        try:
            webbrowser.open(url)
        except Exception:
            pass

    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nShutting down PC Web View Server...")
        server.server_close()
        sys.exit(0)


if __name__ == "__main__":
    main()
