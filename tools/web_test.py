"""Run the web pages' browser tests (web/test/*_test.html) in headless Edge or Chrome, and print each result.

    py -3 tools/web_test.py                 # every test page
    py -3 tools/web_test.py phone_test      # pages whose name contains "phone_test"

Serves web/ on localhost, opens each page in a headless browser through the DevTools protocol and waits, in real time,
for its #result to stop saying "running". Real time, not --virtual-time-budget: under virtual time the browser never
finishes decoding sound, which the phone page's Sounds tab does. Plain Python, no packages: the WebSocket client the
DevTools protocol needs is the small one below. Exit status 1 if any page did not say PASS.
"""
from __future__ import annotations

import base64
import functools
import http.server
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WEB = ROOT / "web"
BROWSERS = [r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe", r"C:\Program Files\Microsoft\Edge\Application\msedge.exe",
            r"C:\Program Files\Google\Chrome\Application\chrome.exe", "msedge", "google-chrome", "chromium", "chrome"]


class WebSocket:
    """Just enough of RFC 6455 for the DevTools protocol: text frames, masked from the client, no extensions."""

    def __init__(self, url: str):
        assert url.startswith("ws://")
        host, _, path = url[5:].partition("/")
        h, _, p = host.partition(":")
        self.s = socket.create_connection((h, int(p or 80)), timeout=60)
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall((f"GET /{path} HTTP/1.1\r\nHost: {host}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                        f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n").encode())
        head = b""
        while b"\r\n\r\n" not in head:
            head += self.s.recv(1)
        if b" 101 " not in head.split(b"\r\n")[0]:
            raise OSError(f"WebSocket refused: {head[:80]!r}")

    def _read(self, n: int) -> bytes:
        out = b""
        while len(out) < n:
            got = self.s.recv(n - len(out))
            if not got:
                raise OSError("WebSocket closed")
            out += got
        return out

    def send(self, text: str):
        data = text.encode()
        n = len(data)
        head = bytes([0x81]) + (bytes([0x80 | n]) if n < 126 else bytes([0xFE]) + struct.pack(">H", n) if n < 65536
                                else bytes([0xFF]) + struct.pack(">Q", n))
        mask = os.urandom(4)
        self.s.sendall(head + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))

    def recv(self) -> str:
        parts = b""
        while True:
            b0, b1 = self._read(2)
            n = b1 & 0x7F
            if n == 126:
                n = struct.unpack(">H", self._read(2))[0]
            elif n == 127:
                n = struct.unpack(">Q", self._read(8))[0]
            data = self._read(n)
            op = b0 & 0x0F
            if op == 0x9:  # ping: answer, then keep reading
                continue
            parts += data
            if b0 & 0x80 and op in (0x0, 0x1):
                return parts.decode()


def find_browser() -> str:
    for b in BROWSERS:
        if os.path.exists(b) or shutil.which(b):
            return b if os.path.exists(b) else shutil.which(b)  # type: ignore[return-value]
    sys.exit("web_test: no Edge or Chrome found")


class Quiet(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *a):  # noqa: D401 - no request log
        pass


def serve() -> int:
    handler = functools.partial(Quiet, directory=str(WEB))
    httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    threading.Thread(target=httpd.serve_forever, daemon=True).start()
    return httpd.server_address[1]


def run_page(browser: str, url: str, limit: float) -> tuple[str, float]:
    prof = tempfile.mkdtemp(prefix="web_test_")
    sock = socket.socket()
    sock.bind(("127.0.0.1", 0))
    port = sock.getsockname()[1]
    sock.close()
    p = subprocess.Popen([browser, "--headless=new", "--disable-gpu", f"--remote-debugging-port={port}", f"--user-data-dir={prof}",
                          "--autoplay-policy=no-user-gesture-required", "--no-first-run", "about:blank"],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    t0 = time.time()
    try:
        page = None
        for _ in range(100):
            try:
                page = next(t for t in json.load(urllib.request.urlopen(f"http://127.0.0.1:{port}/json")) if t.get("type") == "page")
                break
            except Exception:  # noqa: BLE001 - not up yet
                time.sleep(0.2)
        if not page:
            return "the browser did not start", time.time() - t0
        ws = WebSocket(page["webSocketDebuggerUrl"])
        seq = [0]

        errors: list[str] = []  # uncaught errors in the test page itself (a syntax error means no result, ever)

        def call(method: str, **params):
            seq[0] += 1
            ws.send(json.dumps({"id": seq[0], "method": method, "params": params}))
            while True:
                m = json.loads(ws.recv())
                if m.get("method") == "Runtime.exceptionThrown":
                    d = m["params"]["exceptionDetails"]
                    if "/test/" in d.get("url", ""):
                        errors.append(f"{d.get('exception', {}).get('description') or d.get('text')} (line {d.get('lineNumber', 0) + 1})")
                if m.get("id") == seq[0]:
                    return m

        call("Runtime.enable")
        call("Page.navigate", url=url)
        t0 = time.time()
        last = ""
        while time.time() - t0 < limit:
            time.sleep(1)
            r = call("Runtime.evaluate", expression="(document.getElementById('result') || {}).textContent || ''", returnByValue=True)
            last = r.get("result", {}).get("result", {}).get("value", "")
            if last and not last.startswith("running"):
                break
            if errors and last.strip() == "running" and time.time() - t0 > 5:
                return "the test page failed: " + "; ".join(errors[:3]), time.time() - t0
        else:
            last = f"timed out after {limit:.0f} s: {last}"
        return last, time.time() - t0
    finally:
        p.kill()
        p.wait()
        shutil.rmtree(prof, ignore_errors=True)


def main() -> int:
    sys.stdout.reconfigure(errors="replace")  # results may hold characters the console cannot show
    want = sys.argv[1:]
    pages = sorted(p.name for p in (WEB / "test").glob("*_test.html") if not want or any(w in p.name for w in want))
    if not pages:
        sys.exit("web_test: no test pages match")
    browser, port = find_browser(), serve()
    bad = 0
    for name in pages:
        result, secs = run_page(browser, f"http://127.0.0.1:{port}/test/{name}", 300)
        ok = result.startswith("PASS")
        bad += not ok
        print(f"{name}: {result.strip()} ({secs:.0f} s)")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
