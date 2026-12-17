"""The board's config protocol from a PC, over Bluetooth LE (firmware-plan.md section 10).

    py -3 tools/nerf_link.py scan                         list boards advertising nearby
    py -3 tools/nerf_link.py hello                        connect to the first NERF-xxxx board and print its hello
    py -3 tools/nerf_link.py status                       every module's status
    py -3 tools/nerf_link.py exec "led.fill 0 0 40"       run a hardware test command, print its text
    py -3 tools/nerf_link.py ls [path]                    list a folder on the drive
    py -3 tools/nerf_link.py get <path> [local]           copy a file from the board
    py -3 tools/nerf_link.py put <local> <path>           copy a file to the board (atomic: .part, then commit)
    py -3 tools/nerf_link.py rm <path>
    py -3 tools/nerf_link.py mv <path> <to>               rename a file or folder on the board (file.rename)
    py -3 tools/nerf_link.py stat <path>                  a file's size and CRC-32 (file.stat)
    py -3 tools/nerf_link.py imu [seconds] [hz] [file]    stream the motion sensor as CSV (imu.stream), default 5 s at 200 Hz
    py -3 tools/nerf_link.py sense [seconds]              print the buttons, battery, USB and charger on each change (sense.stream)
    py -3 tools/nerf_link.py engine state                 the profile running on the board: pages, threads, variables
    py -3 tools/nerf_link.py engine run <page>            start a page (engine.run); stop [page|all], event <name> [ms],
                                                          fire <n> (start block n), set <var> <value>, reload
    py -3 tools/nerf_link.py off                          turn the board off (power.off): the profile's shutdown blocks, then off
    py -3 tools/nerf_link.py trace [seconds]              print what the profile does as it runs (trace.stream), default 10 s
    py -3 tools/nerf_link.py test [--report FILE]         run the link test suite against a board and write a report
    py -3 tools/nerf_link.py --vectors                    rewrite firmware/test/host/link_vectors.json
    py -3 tools/nerf_link.py --selftest                   check this file's codec against the shared vectors

--name NERF-1A2B picks one board. Needs bleak (pip install bleak) for everything that talks to a board. The codec is
plain Python with no dependencies, and is a third implementation next to the firmware's (components/link) and the
web page's (web/link.js); --selftest and the vectors keep the three in agreement.

Frame: COBS([type][seq][MessagePack body][crc16 BE]) 0x00, type 1 request, 2 reply, 3 event; CRC-16/CCITT-FALSE.
"""
from __future__ import annotations

import argparse
import asyncio
import json
import math
import os
import struct
import sys
import time
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VECTORS = ROOT / "firmware" / "test" / "host" / "link_vectors.json"

SERVICE = "b1a57e40-0001-4f58-9a2b-6e6572660001"
RX_CHAR = "b1a57e40-0002-4f58-9a2b-6e6572660001"  # we write requests here
TX_CHAR = "b1a57e40-0003-4f58-9a2b-6e6572660001"  # the board notifies replies and events here
NAME_PREFIX = "NERF-"

REQUEST, REPLY, EVENT = 1, 2, 3


# ---------------------------------------------------------------- codec


def crc16(data: bytes, crc: int = 0xFFFF) -> int:
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def crc32(data: bytes, crc: int = 0) -> int:
    return zlib.crc32(data, crc) & 0xFFFFFFFF


def cobs_encode(data: bytes) -> bytes:
    out = bytearray([0])
    code_at, code = 0, 1
    for b in data:
        if b == 0:
            out[code_at] = code
            code_at, code = len(out), 1
            out.append(0)
            continue
        out.append(b)
        code += 1
        if code == 0xFF:
            out[code_at] = code
            code_at, code = len(out), 1
            out.append(0)
    out[code_at] = code
    return bytes(out)


def cobs_decode(data: bytes) -> bytes:
    out = bytearray()
    i = 0
    while i < len(data):
        code = data[i]
        i += 1
        if code == 0:
            raise ValueError("bad COBS")
        for _ in range(code - 1):
            if i >= len(data) or data[i] == 0:
                raise ValueError("bad COBS")
            out.append(data[i])
            i += 1
        if code != 0xFF and i < len(data):
            out.append(0)
    return bytes(out)


def mp_pack(v) -> bytes:
    """MessagePack as the firmware writes it: whole numbers as integers, bytes as bin, str as str."""
    o = bytearray()

    def w(x):
        nonlocal o
        if x is None:
            o.append(0xC0)
        elif x is True:
            o.append(0xC3)
        elif x is False:
            o.append(0xC2)
        elif isinstance(x, float) and not (math.isfinite(x) and x == math.floor(x) and abs(x) <= 2**53):
            o.append(0xCB)
            o += struct.pack(">d", x)
        elif isinstance(x, (int, float)):
            n = int(x)
            if 0 <= n < 128:
                o.append(n)
            elif n >= 0:
                for lim, t, f in ((0xFF, 0xCC, ">B"), (0xFFFF, 0xCD, ">H"), (0xFFFFFFFF, 0xCE, ">I"), (2**64 - 1, 0xCF, ">Q")):
                    if n <= lim:
                        o.append(t)
                        o += struct.pack(f, n)
                        break
            elif n >= -32:
                o += struct.pack(">b", n)
            else:
                for lim, t, f in ((-128, 0xD0, ">b"), (-32768, 0xD1, ">h"), (-(2**31), 0xD2, ">i"), (-(2**63), 0xD3, ">q")):
                    if n >= lim:
                        o.append(t)
                        o += struct.pack(f, n)
                        break
        elif isinstance(x, str):
            b = x.encode("utf-8")
            n = len(b)
            if n < 32:
                o.append(0xA0 | n)
            elif n <= 0xFF:
                o += bytes([0xD9, n])
            elif n <= 0xFFFF:
                o.append(0xDA)
                o += struct.pack(">H", n)
            else:
                o.append(0xDB)
                o += struct.pack(">I", n)
            o += b
        elif isinstance(x, (bytes, bytearray, memoryview)):
            b = bytes(x)
            n = len(b)
            if n <= 0xFF:
                o += bytes([0xC4, n])
            elif n <= 0xFFFF:
                o.append(0xC5)
                o += struct.pack(">H", n)
            else:
                o.append(0xC6)
                o += struct.pack(">I", n)
            o += b
        elif isinstance(x, (list, tuple)):
            n = len(x)
            if n < 16:
                o.append(0x90 | n)
            elif n <= 0xFFFF:
                o.append(0xDC)
                o += struct.pack(">H", n)
            else:
                o.append(0xDD)
                o += struct.pack(">I", n)
            for it in x:
                w(it)
        elif isinstance(x, dict):
            n = len(x)
            if n < 16:
                o.append(0x80 | n)
            elif n <= 0xFFFF:
                o.append(0xDE)
                o += struct.pack(">H", n)
            else:
                o.append(0xDF)
                o += struct.pack(">I", n)
            for k, it in x.items():
                w(str(k))
                w(it)
        else:
            raise TypeError(f"cannot pack {type(x).__name__}")

    w(v)
    return bytes(o)


def mp_unpack(data: bytes):
    pos = 0

    def take(n):
        nonlocal pos
        if pos + n > len(data):
            raise ValueError("MessagePack ends early")
        b = data[pos:pos + n]
        pos += n
        return b

    def r():
        t = take(1)[0]
        if t <= 0x7F:
            return t
        if t >= 0xE0:
            return t - 256
        if t & 0xF0 == 0x80:
            return {r(): r() for _ in range(t & 0x0F)}
        if t & 0xF0 == 0x90:
            return [r() for _ in range(t & 0x0F)]
        if t & 0xE0 == 0xA0:
            return take(t & 0x1F).decode("utf-8", "replace")
        simple = {0xC0: None, 0xC2: False, 0xC3: True}
        if t in simple:
            return simple[t]
        if t in (0xC4, 0xC5, 0xC6):
            n = int.from_bytes(take({0xC4: 1, 0xC5: 2, 0xC6: 4}[t]), "big")
            return bytes(take(n))
        if t == 0xCA:
            return struct.unpack(">f", take(4))[0]
        if t == 0xCB:
            return struct.unpack(">d", take(8))[0]
        if t in (0xCC, 0xCD, 0xCE, 0xCF):
            return int.from_bytes(take({0xCC: 1, 0xCD: 2, 0xCE: 4, 0xCF: 8}[t]), "big")
        if t in (0xD0, 0xD1, 0xD2, 0xD3):
            return int.from_bytes(take({0xD0: 1, 0xD1: 2, 0xD2: 4, 0xD3: 8}[t]), "big", signed=True)
        if t in (0xD9, 0xDA, 0xDB):
            n = int.from_bytes(take({0xD9: 1, 0xDA: 2, 0xDB: 4}[t]), "big")
            return take(n).decode("utf-8", "replace")
        if t in (0xDC, 0xDD):
            n = int.from_bytes(take(2 if t == 0xDC else 4), "big")
            return [r() for _ in range(n)]
        if t in (0xDE, 0xDF):
            n = int.from_bytes(take(2 if t == 0xDE else 4), "big")
            return {r(): r() for _ in range(n)}
        raise ValueError(f"unsupported MessagePack type 0x{t:02x}")

    v = r()
    if pos != len(data):
        raise ValueError("extra bytes after the value")
    return v


def frame_encode(ftype: int, seq: int, body: bytes) -> bytes:
    raw = bytes([ftype, seq & 0xFF]) + body
    raw += struct.pack(">H", crc16(raw))
    return cobs_encode(raw) + b"\x00"


class FrameReader:
    """Splits a byte stream at 0x00 and yields (type, seq, body) for each good frame."""

    def __init__(self):
        self.buf = bytearray()
        self.bad = 0

    def feed(self, data: bytes):
        out = []
        for b in data:
            if b != 0:
                self.buf.append(b)
                continue
            if not self.buf:
                continue
            raw, self.buf = bytes(self.buf), bytearray()
            try:
                dec = cobs_decode(raw)
            except ValueError:
                self.bad += 1
                continue
            if len(dec) < 4 or crc16(dec[:-2]) != int.from_bytes(dec[-2:], "big"):
                self.bad += 1
                continue
            out.append((dec[0], dec[1], dec[2:-2]))
        return out


# ---------------------------------------------------------------- shared vectors

VECTOR_INPUTS = [
    ("hello", 1, '{"op":"hello"}'),
    ("file_read", 2, '{"op":"file.read","path":"profiles/rifle/profile.json","at":0,"len":3072}'),
    ("numbers", 3, '{"op":"x","neg":-1,"neg2":-200,"big":70000,"huge":5000000000,"half":0.5,"t":true,"f":false,"n":null}'),
    ("nested", 4, '{"op":"x","list":[1,"two",[3,{"a":[]}]],"empty":{}}'),
    ("long_string", 5, '{"op":"exec","line":"' + "led.fill 0 0 40 " * 4 + '"}'),
    ("seq_255_zero_rich", 255, '{"op":"\\u0000\\u0000","z":0}'),
    ("sense_stream", 6, '{"op":"sense.stream","on":true}'),
    ("file_stat", 7, '{"op":"file.stat","path":"sounds/fire1.wav"}'),
    ("engine_event", 8, '{"op":"engine.event","name":"trigger.held 1200"}'),
    ("engine_set", 9, '{"op":"engine.set","var":"ammo","value":-3}'),
    ("trace_stream", 10, '{"op":"trace.stream","on":true}'),
    ("engine_button", 11, '{"op":"engine.button","button":"trigger","down":true}'),
    # An event, as the board sends it (type 3, seq 0): test_link.cpp builds the same bytes with write_sense().
    ("sense_event", 0, '{"ev":"sense","t":123456,"trigger":true,"side":false,"mv":3880,"pct":68,"usb":true,'
                       '"charge":"charging"}', EVENT),
]


def make_vectors() -> dict:
    vs = []
    for name, seq, text, *rest in VECTOR_INPUTS:
        ftype = rest[0] if rest else REQUEST
        mp = mp_pack(json.loads(text))
        v = {"name": name, "json": text, "seq": seq, "msgpack": mp.hex(), "frame": frame_encode(ftype, seq, mp).hex()}
        if ftype != REQUEST:
            v["type"] = ftype
        vs.append(v)
    return {"about": "Written by tools/nerf_link.py --vectors. Checked by the host tests (test_link.cpp), "
                     "web/test/link_test.js and nerf_link.py --selftest. type: 1 request (when left out), 3 event.",
            "vectors": vs}


def selftest() -> int:
    fails = 0

    def check(cond, msg):
        nonlocal fails
        if not cond:
            fails += 1
            print("  FAIL", msg)

    check(crc16(b"123456789") == 0x29B1, "crc16 check value")
    check(crc32(b"123456789") == 0xCBF43926, "crc32 check value")
    for raw, enc in (("00", "0101"), ("0000", "010101"), ("001100", "01021101"), ("11220033", "0311220233"), ("", "01")):
        check(cobs_encode(bytes.fromhex(raw)).hex() == enc, f"cobs {raw}")
    for n in (1, 253, 254, 255, 508, 1000):
        d = bytes((i % 7) and i & 0xFF for i in range(n))
        check(cobs_decode(cobs_encode(d)) == d, f"cobs round trip {n}")
    doc = json.loads(VECTORS.read_text(encoding="utf-8"))
    for v in doc["vectors"]:
        mp = mp_pack(json.loads(v["json"]))
        check(mp.hex() == v["msgpack"], f"msgpack {v['name']}")
        ftype = v.get("type", REQUEST)
        check(frame_encode(ftype, v["seq"], mp).hex() == v["frame"], f"frame {v['name']}")
        frames = FrameReader().feed(bytes.fromhex(v["frame"]))
        check(len(frames) == 1 and frames[0][0] == ftype and mp_unpack(frames[0][2]) == json.loads(v["json"]),
              f"decode {v['name']}")
    # Cut a stream of all frames at every byte.
    stream = b"".join(bytes.fromhex(v["frame"]) for v in doc["vectors"])
    for cut in range(1, len(stream) + 1, 3):
        r, got = FrameReader(), []
        for i in range(0, len(stream), cut):
            got += r.feed(stream[i:i + cut])
        check(len(got) == len(doc["vectors"]) and r.bad == 0, f"stream cut {cut}")
    print(f"selftest: {'ok' if not fails else f'{fails} failed'} ({len(doc['vectors'])} vectors)")
    return 1 if fails else 0


# ---------------------------------------------------------------- Bluetooth client


class LinkError(Exception):
    pass


class Link:
    """One connection to a board. request() sends one request and waits for its reply (the protocol's flow control)."""

    def __init__(self, client, rx_char, write_size=20):
        self.client = client
        self.rx_char = rx_char
        self.write_size = write_size
        self.reader = FrameReader()
        self.seq = 0
        self.pending: dict[int, asyncio.Future] = {}
        self.events: list[dict] = []
        self.on_event = None  # called with each event instead of keeping it in events
        self.bytes_in = 0
        self.notifications = 0

    def on_notify(self, _sender, data: bytearray):
        self.bytes_in += len(data)
        self.notifications += 1
        for ftype, seq, body in self.reader.feed(bytes(data)):
            try:
                msg = mp_unpack(body)
            except ValueError as e:
                print(f"  (undecodable frame: {e})", file=sys.stderr)
                continue
            if ftype == REPLY and seq in self.pending and not self.pending[seq].done():
                self.pending[seq].set_result(msg)
            elif ftype == EVENT:
                if self.on_event:
                    self.on_event(msg)
                else:
                    self.events.append(msg)

    async def send_raw(self, data: bytes, response=False):
        # Without response: a write with response waits a few connection intervals for each piece. Nothing is lost
        # (the link layer retransmits), and the client sends one request at a time, so the board's buffer holds it.
        for i in range(0, len(data), self.write_size):
            await self.client.write_gatt_char(self.rx_char, data[i:i + self.write_size], response=response)

    async def send_request(self, op: str, **kw) -> tuple[int, asyncio.Future]:
        """Sends a whole request and returns (seq, future of its reply), without waiting for the reply."""
        self.seq = (self.seq % 255) + 1
        seq = self.seq
        fut = asyncio.get_running_loop().create_future()
        self.pending[seq] = fut
        try:
            await self.send_raw(frame_encode(REQUEST, seq, mp_pack({"op": op, **kw})))
        except Exception:
            self.pending.pop(seq, None)
            raise
        return seq, fut

    async def wait_reply(self, op: str, seq: int, fut: asyncio.Future, timeout: float = 10.0, check: bool = True) -> dict:
        try:
            reply = await asyncio.wait_for(fut, timeout)
        except asyncio.TimeoutError:
            raise LinkError(f"{op}: no reply in {timeout} s") from None
        finally:
            self.pending.pop(seq, None)
        if check and not reply.get("ok"):
            raise LinkError(f"{op}: {reply.get('error')}")
        return reply

    async def request(self, op: str, timeout: float = 10.0, check: bool = True, **kw) -> dict:
        seq, fut = await self.send_request(op, **kw)
        return await self.wait_reply(op, seq, fut, timeout, check)

    # ---- files ----

    async def put(self, data: bytes, path: str, progress=None, depth: int = 1) -> dict:
        """Chunks to <path>.part, then a commit with the size and CRC-32. depth 2 sends the next chunk before the last
        reply comes back: the board handles requests in order from its 20 KB receive buffer, which holds two."""
        chunk = int(self.hello.get("chunk", 512)) if hasattr(self, "hello") else 512
        depth = max(1, min(2, depth))
        waiting: list[tuple[int, asyncio.Future]] = []
        at = 0
        error = None
        while True:
            piece = data[at:at + chunk]
            waiting.append(await self.send_request("file.write", path=path, at=at, data=piece))
            at += len(piece)
            while len(waiting) >= depth or (at >= len(data) and waiting):
                seq, fut = waiting.pop(0)
                r = await self.wait_reply("file.write", seq, fut, check=False)
                if not r.get("ok") and error is None:
                    error = r.get("error")
                if progress:
                    progress(min(at, len(data)), len(data))
            if error is not None or at >= len(data):
                break
        for seq, fut in waiting:  # after an error: let the replies to chunks already sent come in
            await self.wait_reply("file.write", seq, fut, check=False)
        if error is not None:
            raise LinkError(f"file.write: {error}")
        return await self.request("file.commit", path=path, size=len(data), crc32=crc32(data))

    async def stat(self, path: str) -> dict | None:
        """{size, crc32[, dir]}, or None when there is no such file."""
        r = await self.request("file.stat", path=path, timeout=20, check=False)
        if r.get("ok"):
            return r
        if "no such file" in str(r.get("error")):
            return None
        raise LinkError(f"file.stat: {r.get('error')}")

    async def get(self, path: str) -> bytes:
        chunk = int(self.hello.get("chunk", 512)) if hasattr(self, "hello") else 512
        out = bytearray()
        while True:
            r = await self.request("file.read", path=path, at=len(out), len=chunk)
            out += r.get("data", b"")
            if r.get("eof") or not r.get("data"):
                return bytes(out)


async def imu_stream(L: Link, seconds: float, hz: int = 200) -> tuple[list[tuple], int]:
    """Samples from imu.stream for a while: [(t_ms, ax, ay, az in g, gx, gy, gz in deg/s)] in sensor axes, and lost."""
    rows: list[tuple] = []
    lost = [0]

    def on_event(ev):
        if ev.get("ev") != "imu":
            return
        t, a, g = ev["t"], ev["a"], ev["g"]
        for i, tu in enumerate(t):
            rows.append((tu / 1000, *(v / 1000 for v in a[3 * i:3 * i + 3]), *(v / 10 for v in g[3 * i:3 * i + 3])))
        lost[0] = ev.get("lost", 0)

    L.on_event = on_event
    try:
        await L.request("imu.stream", hz=hz)
        await asyncio.sleep(seconds)
    finally:
        await L.request("imu.stream", hz=0, check=False)
        await asyncio.sleep(0.1)  # an event already on its way
        L.on_event = None
    return rows, lost[0]


async def sense_stream(L: Link, seconds: float, on_state=None) -> list[dict]:
    """sense.stream for a while: the reply's state, then each "sense" event. Returns them all, the reply first."""
    got: list[dict] = []

    def on_event(ev):
        if ev.get("ev") == "sense":
            got.append(ev)
            if on_state:
                on_state(ev)

    L.on_event = on_event
    try:
        r = await L.request("sense.stream", on=True)
        got.insert(0, r)
        if on_state:
            on_state(r)
        await asyncio.sleep(seconds)
    finally:
        await L.request("sense.stream", on=False, check=False)
        await asyncio.sleep(0.1)
        L.on_event = None
    return got


async def trace_stream(L: Link, seconds: float, on_event=None) -> list[dict]:
    """trace.stream for a while: the reply (with the first snapshot), then each "trace" event."""
    got: list[dict] = []

    def on_ev(ev):
        if ev.get("ev") == "trace":
            got.append(ev)
            if on_event:
                on_event(ev)

    L.on_event = on_ev
    try:
        r = await L.request("trace.stream", on=True)
        got.insert(0, r)
        if on_event:
            on_event(r)
        await asyncio.sleep(seconds)
    finally:
        await L.request("trace.stream", on=False, check=False)
        await asyncio.sleep(0.15)
        L.on_event = None
    return got


def snap_lines(snap: dict | None) -> list[str]:
    """A trace snapshot as text: each thread, then the variables and the LEDs."""
    if not snap:
        return []
    out = []
    for th in snap.get("threads", []):
        w = th.get("wait", "")
        if "left" in th:
            w += f" {th['left']} ms"
        if th.get("sound"):
            w += f" sound {th['sound']}"
        if th.get("event"):
            w += f" {th['event']}"
        out.append(f"    [{th.get('n')}] {th.get('page')} at {th.get('path')}: {w}")
    v = snap.get("vars") or {}
    if v:
        out.append("    " + "  ".join(f"{k}={x}" for k, x in v.items()))
    if snap.get("leds"):
        out.append(f"    leds {snap['leds'][:48]}{'...' if len(snap['leds']) > 48 else ''}")
    return out


def trace_lines(ev: dict) -> list[str]:
    out = []
    for r in ev.get("rec", []):
        k = r.get("k")
        rest = ", ".join(f"{a}={b}" for a, b in r.items() if a not in ("k", "t"))
        out.append(f"{r.get('t', 0) / 1000:9.3f} s  {k:6} {rest}")
    if ev.get("drop"):
        out.append(f"          ({ev['drop']} records dropped)")
    if "snap" in ev and ev["snap"]:
        out.append(f"{ev.get('t', 0) / 1000:9.3f} s  snapshot")
        out += snap_lines(ev["snap"])
    return out


def sense_line(s: dict) -> str:
    return (f"{s.get('t', 0) / 1000:9.2f} s  trigger {'DOWN' if s.get('trigger') else 'up  '}  side {'DOWN' if s.get('side') else 'up  '}"
            f"  battery {s.get('mv', 0)} mV {s.get('pct', 0)} %  USB {'yes' if s.get('usb') else 'no '}  {s.get('charge')}")


async def find_board(name: str | None, timeout: float = 8.0):
    from bleak import BleakScanner

    def match(d, adv):
        n = adv.local_name or d.name or ""
        if name:
            return n == name
        return n.startswith(NAME_PREFIX) or SERVICE in [u.lower() for u in adv.service_uuids]

    dev = await BleakScanner.find_device_by_filter(match, timeout=timeout)
    if not dev:
        raise LinkError(f"no board found ({name or NAME_PREFIX + '*'}) in {timeout} s: is it on, and not connected elsewhere?")
    return dev


class connect:
    """async with connect(name) as link: ..."""

    def __init__(self, name=None):
        self.name = name

    async def __aenter__(self) -> Link:
        from bleak import BleakClient

        dev = await find_board(self.name)
        # Windows keeps a board's services from an earlier connection, and after a firmware change the copy can lack the
        # config service: read them from the board each time. (2026-12-15: seen once, after an update.)
        extra = {"winrt": {"use_cached_services": False}} if sys.platform == "win32" else {}
        self.client = BleakClient(dev, timeout=15.0, **extra)
        t0 = time.monotonic()
        await self.client.connect()
        svc = self.client.services.get_service(SERVICE)
        if not svc:
            await self.client.disconnect()
            raise LinkError("connected, but the board has no config service")
        rx = svc.get_characteristic(RX_CHAR)
        # The board asks for a large MTU as it connects; give the exchange a moment before sizing our writes.
        for _ in range(15):
            if (getattr(self.client, "mtu_size", 23) or 23) > 23:
                break
            await asyncio.sleep(0.1)
        mtu = getattr(self.client, "mtu_size", 23) or 23
        link = Link(self.client, rx, write_size=max(20, min(mtu - 3, 512)))
        link.device = dev
        link.connect_s = time.monotonic() - t0
        await self.client.start_notify(TX_CHAR, link.on_notify)
        link.hello = await link.request("hello")
        return link

    async def __aexit__(self, *exc):
        try:
            await self.client.disconnect()
        except Exception:
            pass


# ---------------------------------------------------------------- the test suite


async def run_tests(name: str | None, report: Path) -> int:
    results: list[tuple[str, str, str]] = []

    def rec(test, ok, detail=""):
        results.append((test, "PASS" if ok else "FAIL", detail))
        print(f"  {'PASS' if ok else 'FAIL'}  {test}  {detail}")

    t_start = time.monotonic()
    try:
        async with connect(name) as L:
            h = L.hello
            rec("connect + hello", h.get("ok") is True and h.get("proto") == 1,
                f"{L.device.name} fw {h.get('fw')} board MTU {h.get('mtu')}, PC writes {L.write_size} B, "
                f"chunk {h.get('chunk')}, connected in {L.connect_s:.1f} s")

            # Round trip time.
            ts = []
            for _ in range(10):
                t0 = time.monotonic()
                await L.request("hello")
                ts.append(time.monotonic() - t0)
            ts.sort()
            rec("10 x hello round trip", True, f"median {ts[5] * 1000:.0f} ms, max {ts[-1] * 1000:.0f} ms")

            st = await L.request("status")
            s = st.get("status", {})
            rec("status", isinstance(s, dict) and "init" in s and "link" in s, "modules: " + ", ".join(s.keys()))
            bad = [k for k, v in s.get("init", {}).items() if v != "ok"]
            rec("every module started", not bad, ("failed: " + ", ".join(bad)) if bad else "")

            r = await L.request("nope", check=False)
            rec("unknown op is an error", r.get("ok") is False and "unknown op" in str(r.get("error")), str(r.get("error")))

            r = await L.request("exec", line="sys.info")
            rec("exec sys.info", r.get("result") == "PASS", r.get("text", "").strip().splitlines()[0] if r.get("text") else "")
            r = await L.request("exec", line="led.selfcheck", check=False)
            rec("exec led.selfcheck", r.get("ok") is True, f"result {r.get('result')}")

            # Bad frames are dropped and counted, and the link still works after them.
            before = (await L.request("status"))["status"]["link"]["bad_frames"]
            raw = bytearray(frame_encode(REQUEST, 200, mp_pack({"op": "hello"})))
            raw[2] ^= 0x40
            await L.send_raw(bytes(raw))
            await L.send_raw(b"\x01\x02\x03\x00")
            r = await L.request("hello")
            after = (await L.request("status"))["status"]["link"]["bad_frames"]
            rec("damaged frames dropped, link recovers", r.get("ok") and after >= before + 2, f"bad_frames {before} -> {after}")

            # The motion stream: every sample at 200 Hz, then quiet after hz 0.
            rows, lost = await imu_stream(L, 2.0, 200)
            gaps = [b[0] - a[0] for a, b in zip(rows, rows[1:])]
            mag = sum(math.sqrt(r[1] ** 2 + r[2] ** 2 + r[3] ** 2) for r in rows) / max(1, len(rows))
            rate = (len(rows) - 1) * 1000 / (rows[-1][0] - rows[0][0]) if len(rows) > 1 else 0
            rec("imu.stream 2 s at 200 Hz", len(rows) > 300 and not lost and max(gaps, default=99) < 15 and 0.9 < mag < 1.1,
                f"{len(rows)} samples, {rate:.0f} Hz, largest gap {max(gaps, default=0):.1f} ms, lost {lost}, mean |a| {mag:.3f} g")
            rows, _ = await imu_stream(L, 1.0, 50)
            rate = (len(rows) - 1) * 1000 / (rows[-1][0] - rows[0][0]) if len(rows) > 1 else 0
            rec("imu.stream at 50 Hz", 40 <= len(rows) <= 60 and 45 < rate < 55, f"{len(rows)} samples, {rate:.0f} Hz")
            got = []
            L.on_event = got.append
            await asyncio.sleep(0.3)
            L.on_event = None
            rec("imu.stream stops at hz 0", not got, f"{len(got)} events after stopping")
            r = await L.request("imu.stream", hz=500, check=False)
            rec("imu.stream refuses hz 500", r.get("ok") is False, str(r.get("error")))

            # The sensors stream: the reply has every member; then quiet, as nothing changes on the bench.
            got = await sense_stream(L, 1.0)
            r = got[0] if got else {}
            keys = ("on", "t", "trigger", "side", "mv", "pct", "usb", "charge")
            rec("sense.stream replies with the state", r.get("ok") is True and all(k in r for k in keys) and r.get("on") is True,
                sense_line(r) if r else "no reply")
            rec("sense events only on a change", len(got) - 1 <= 2, f"{len(got) - 1} events in 1 s with nothing pressed")
            extra = []
            L.on_event = extra.append
            await asyncio.sleep(0.3)
            L.on_event = None
            rec("sense.stream stops", not [e for e in extra if e.get("ev") == "sense"], f"{len(extra)} events after stopping")

            # Files: a folder, a write in chunks, read back, commit checks, delete.
            folder = "linktest"
            r = await L.request("file.list", path="/")
            rec("file.list /", r.get("ok"), ", ".join(e["name"] for e in r.get("entries", [])))
            payload = os.urandom(20000) + b"\x00" * 300 + b"end"
            t0 = time.monotonic()
            await L.put(payload, f"{folder}/blob.bin")
            dt = time.monotonic() - t0
            rec("file.write + commit 20 KB", True, f"{len(payload) / dt / 1024:.1f} KB/s up")
            t0 = time.monotonic()
            back = await L.get(f"{folder}/blob.bin")
            dt = time.monotonic() - t0
            rec("file.read back matches", back == payload, f"{len(back)} bytes, {len(back) / dt / 1024:.1f} KB/s down")
            r = await L.request("file.list", path=folder)
            names = {e["name"]: e for e in r.get("entries", [])}
            st = await L.stat(f"{folder}/blob.bin")
            rec("file.stat gives size and CRC-32", st is not None and st.get("size") == len(payload)
                and st.get("crc32") == crc32(payload), str(st))
            st = await L.stat(f"{folder}/nope.bin")
            rec("file.stat of a missing file", st is None, str(st))
            rec("file.list shows it, no .part left", "blob.bin" in names and "blob.bin.part" not in names
                and names["blob.bin"]["size"] == len(payload), str(list(names)))

            # Two chunks in flight: the same file, faster, and nothing dropped by the board's receive buffer.
            big = os.urandom(96 * 1024 + 123)
            before = (await L.request("status"))["status"]["link"]
            times = {}
            for depth in (1, 2):
                t0 = time.monotonic()
                await L.put(big, f"{folder}/big{depth}.bin", depth=depth)
                times[depth] = time.monotonic() - t0
            after = (await L.request("status"))["status"]["link"]
            back = await L.get(f"{folder}/big2.bin")
            rec("file.write with 2 chunks in flight", back == big and after["rx_dropped"] == before["rx_dropped"],
                f"{len(big) // 1024} KB: {len(big) / times[1] / 1024:.1f} KB/s one at a time, "
                f"{len(big) / times[2] / 1024:.1f} KB/s with 2 in flight; rx_dropped {before['rx_dropped']} -> {after['rx_dropped']}")

            # Rename: to a new name in a new folder, never over a file that is there.
            r = await L.request("file.rename", path=f"{folder}/big1.bin", to=f"{folder}/sub/moved.bin", check=False)
            r2 = await L.request("file.list", path=f"{folder}/sub")
            rec("file.rename into a new folder", r.get("ok") is True and [e["name"] for e in r2.get("entries", [])] == ["moved.bin"],
                str(r.get("error") or [e["name"] for e in r2.get("entries", [])]))
            r = await L.request("file.rename", path=f"{folder}/big2.bin", to=f"{folder}/sub/moved.bin", check=False)
            rec("file.rename refuses to replace a file", r.get("ok") is False and "exists" in str(r.get("error")), str(r.get("error")))
            r = await L.request("file.rename", path=f"{folder}/nope.bin", to=f"{folder}/x.bin", check=False)
            rec("file.rename of a missing file fails", r.get("ok") is False, str(r.get("error")))

            await L.request("file.write", path=f"{folder}/bad.txt", at=0, data=b"hello")
            r = await L.request("file.commit", path=f"{folder}/bad.txt", size=5, crc32=1234, check=False)
            rec("commit with a wrong CRC is refused", r.get("ok") is False, str(r.get("error")))
            r = await L.request("file.write", path=f"{folder}/bad.txt", at=99, data=b"x", check=False)
            rec("write at the wrong offset is refused", r.get("ok") is False, str(r.get("error")))
            r = await L.request("file.read", path=f"{folder}/bad.txt", at=0, len=10, check=False)
            rec("an uncommitted file does not exist", r.get("ok") is False, str(r.get("error")))
            r = await L.request("file.read", path="../etc/passwd", at=0, len=10, check=False)
            rec("paths outside the drive are refused", r.get("ok") is False, str(r.get("error")))

            for p in (f"{folder}/blob.bin", f"{folder}/bad.txt.part", f"{folder}/big2.bin", f"{folder}/sub/moved.bin",
                      f"{folder}/sub", folder):
                await L.request("file.delete", path=p, check=False)
            r = await L.request("file.list", path="/")
            rec("cleaned up", folder not in [e["name"] for e in r.get("entries", [])])

            # The engine: read only, nothing is started.
            r = await L.request("engine.state", check=False)
            rec("engine.state", r.get("ok") is True and "on" in r and "snap" in r,
                str(r.get("error") or {k: r.get(k) for k in ("on", "profile", "state")}))
            r = await L.request("engine.event", name="no.such.event", check=False)
            rec("engine.event refuses an unknown event", r.get("ok") is False, str(r.get("error")))
            got = await trace_stream(L, 0.5)
            rec("trace.stream on and off", got and got[0].get("ok") is True and "snap" in got[0], f"{len(got) - 1} event(s)")

            # A frame as large as the board allows.
            big = await L.request("exec", line="help")
            rec("large reply (help)", big.get("ok") and len(big.get("text", "")) > 500, f"{len(big.get('text', ''))} chars")

            st = (await L.request("status"))["status"]["link"]
            rec("link status after the run", True, json.dumps(st))
    except Exception as e:  # noqa: BLE001 - reported, not hidden
        rec("run", False, f"{type(e).__name__}: {e}")

    passed = sum(1 for _, r, _ in results if r == "PASS")
    lines = [f"# Bluetooth link test, {time.strftime('%Y-%m-%d %H:%M')}", "",
             f"{passed} of {len(results)} passed, {time.monotonic() - t_start:.0f} s.", "",
             "| Test | Result | Detail |", "|---|---|---|"]
    lines += [f"| {t} | {r} | {d.replace('|', '/')} |" for t, r, d in results]
    report.parent.mkdir(parents=True, exist_ok=True)
    report.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"{passed}/{len(results)} passed; report: {report}")
    return 0 if passed == len(results) else 1


# ---------------------------------------------------------------- command line


async def amain(a) -> int:
    if a.cmd == "scan":
        from bleak import BleakScanner

        found = await BleakScanner.discover(timeout=6.0, return_adv=True)
        n = 0
        for d, adv in found.values():
            nm = adv.local_name or d.name or ""
            if nm.startswith(NAME_PREFIX) or SERVICE in [u.lower() for u in adv.service_uuids]:
                print(f"{nm:12} {d.address}  RSSI {adv.rssi} dBm")
                n += 1
        if not n:
            print("no boards found")
        return 0 if n else 1
    if a.cmd == "test":
        return await run_tests(a.name, Path(a.report))
    async with connect(a.name) as L:
        if a.cmd == "sense":
            secs = float(a.args[0]) if a.args else 30.0
            print(f"press the buttons, plug USB in and out ({secs:.0f} s)")
            await sense_stream(L, secs, on_state=lambda s: print(sense_line(s), flush=True))
        elif a.cmd == "hello":
            print(json.dumps(L.hello, indent=2))
        elif a.cmd == "status":
            print(json.dumps((await L.request("status"))["status"], indent=2))
        elif a.cmd == "exec":
            r = await L.request("exec", line=" ".join(a.args), timeout=120, check=False)
            sys.stdout.write(r.get("text", ""))
            print(f"=> {r.get('result') or r.get('error')}")
            return 0 if r.get("result") in ("PASS", "INFO") else 1
        elif a.cmd == "ls":
            r = await L.request("file.list", path=a.args[0] if a.args else "/")
            for e in r["entries"]:
                print(f"{'<dir>' if e.get('dir') else e.get('size', 0):>10}  {e['name']}")
        elif a.cmd == "get":
            data = await L.get(a.args[0])
            out = Path(a.args[1] if len(a.args) > 1 else Path(a.args[0]).name)
            out.write_bytes(data)
            print(f"{len(data)} bytes -> {out}")
        elif a.cmd == "put":
            data = Path(a.args[0]).read_bytes()
            t0 = time.monotonic()
            await L.put(data, a.args[1], progress=lambda d, n: print(f"\r{d}/{n}", end="", flush=True), depth=a.depth)
            print(f"\n{len(data)} bytes in {time.monotonic() - t0:.1f} s")
        elif a.cmd == "rm":
            await L.request("file.delete", path=a.args[0])
        elif a.cmd == "mv":
            await L.request("file.rename", path=a.args[0], to=a.args[1])
        elif a.cmd == "stat":
            st = await L.stat(a.args[0])
            print("no such file" if st is None else f"{st.get('size')} bytes, crc32 {st.get('crc32', 0):08x}"
                  + (" (folder)" if st.get("dir") else ""))
            return 0 if st is not None else 1
        elif a.cmd == "engine":
            sub = a.args[0] if a.args else "state"
            rest = a.args[1:]
            if sub == "state":
                r = await L.request("engine.state")
            elif sub == "run":
                r = await L.request("engine.run", page=" ".join(rest))
            elif sub == "stop":
                r = await L.request("engine.stop", page=" ".join(rest) or "all")
            elif sub == "event":
                r = await L.request("engine.event", name=" ".join(rest))
            elif sub == "fire":
                r = await L.request("engine.fire", start=int(rest[0]))
            elif sub == "set":
                r = await L.request("engine.set", var=rest[0], value=float(rest[1]))
            elif sub == "reload":
                r = await L.request("engine.reload", timeout=30)
                print(r.get("summary", ""))
                for i in r.get("issues", []):
                    print(f"  {i.get('level')} {i.get('where')}: {i.get('msg')}")
            else:
                print(f"engine: state, run, stop, event, fire, set or reload, not {sub}", file=sys.stderr)
                return 2
            print(f"profile {r.get('profile') or '(none)'}, engine {'on' if r.get('on') else 'off'}, page {r.get('state') or '-'}")
            print("\n".join(snap_lines(r.get("snap"))))
        elif a.cmd == "off":
            r = await L.request("power.off")
            print(f"turning off in {r.get('after_ms', 0)} ms" + (", after the profile's shutdown blocks" if r.get("profile") else "")
                  + (" (on USB: standby until it is unplugged or the trigger is pressed)" if r.get("usb") else ""))
        elif a.cmd == "trace":
            secs = float(a.args[0]) if a.args else 10.0
            got = await trace_stream(L, secs, on_event=lambda ev: print("\n".join(trace_lines(ev)), flush=True)
                                     if ev.get("ev") else print("\n".join(["first snapshot"] + snap_lines(ev.get("snap"))), flush=True))
            print(f"{len(got) - 1} trace event(s) in {secs:.0f} s", file=sys.stderr)
        elif a.cmd == "imu":
            secs = float(a.args[0]) if a.args else 5.0
            hz = int(a.args[1]) if len(a.args) > 1 else 200
            rows, lost = await imu_stream(L, secs, hz)
            lines = ["t_ms,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps"]
            lines += [f"{r[0]:.1f},{r[1]:.3f},{r[2]:.3f},{r[3]:.3f},{r[4]:.1f},{r[5]:.1f},{r[6]:.1f}" for r in rows]
            if len(a.args) > 2:
                Path(a.args[2]).write_text("\n".join(lines) + "\n", encoding="utf-8")
            else:
                print("\n".join(lines))
            rate = (len(rows) - 1) * 1000 / (rows[-1][0] - rows[0][0]) if len(rows) > 1 else 0
            print(f"{len(rows)} samples, {rate:.0f} Hz, lost {lost}", file=sys.stderr)
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("cmd", nargs="?", choices=["scan", "hello", "status", "exec", "ls", "get", "put", "rm", "mv", "stat", "imu", "sense", "engine", "off",
                                            "trace", "test"])
    ap.add_argument("args", nargs="*")
    ap.add_argument("--name", help="the board's Bluetooth name, e.g. NERF-1A2B (default: the first one found)")
    ap.add_argument("--report", default=str(ROOT / "build" / "link_test_report.md"))
    ap.add_argument("--depth", type=int, default=1, help="put: file.write chunks in flight, 1 or 2")
    ap.add_argument("--vectors", action="store_true", help="rewrite the shared test vectors")
    ap.add_argument("--selftest", action="store_true", help="check the codec against the shared vectors")
    a = ap.parse_args()
    if a.vectors:
        VECTORS.write_text(json.dumps(make_vectors(), indent=2) + "\n", encoding="utf-8")
        print(f"wrote {VECTORS}")
        return 0
    if a.selftest:
        return selftest()
    if not a.cmd:
        ap.print_help()
        return 2
    try:
        return asyncio.run(amain(a))
    except LinkError as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    except ImportError:
        print("error: bleak is missing: py -3 -m pip install bleak", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
