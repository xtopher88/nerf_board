"""Run the firmware's hardware tests over a serial port and write a report.

The board's test commands live in the firmware (components/nerf_core/hwtest.h). This script talks to the same
commands over the UART0 test pads or the USB serial port:

    python tools/fw_test.py --port COM7                  status, then every automatic test (`all`)
    python tools/fw_test.py --port COM7 --interactive    then each interactive test, asking you what you saw or heard
    python tools/fw_test.py --port COM7 --only led,snd   interactive tests of these groups only
    python tools/fw_test.py --port COM7 --run "led.fill 0 0 40"   one command

Needs pyserial. The ESP-IDF Python has it:
    C:\\Espressif\\tools\\python\\v6.0.2\\venv\\Scripts\\python.exe tools/fw_test.py --port COM7

Every command ends with a line `@result <name> <PASS|FAIL|SKIP|INFO>`. An interactive test that needs a person's
judgement prints a line starting with `ask: ` and returns INFO; this script asks the question and records the answer.
Destructive commands (flag D) are never run by this script unless named with --run.
"""
import argparse
import datetime as dt
import json
import re
import sys
import time
from pathlib import Path

try:
    import serial
except ImportError:
    sys.exit("pyserial is missing: use the ESP-IDF Python (see the top of this file) or `pip install pyserial`")

ROOT = Path(__file__).resolve().parent.parent
RESULT_RE = re.compile(r"^@result (\S+) (PASS|FAIL|SKIP|INFO)\s*$")
HELP_RE = re.compile(r"^  ([A ])([I ])([D ]) (\S+)\s*(.*)$")


class Board:
    def __init__(self, port, baud, echo=True):
        self.ser = serial.Serial(port, baud, timeout=0.1)
        self.echo = echo
        time.sleep(0.3)
        self.ser.reset_input_buffer()

    def run(self, line, timeout=120.0):
        """Send one command; return (lines, result). Streams the output if echo is on."""
        self.ser.write(line.encode() + b"\r\n")
        lines, buf, deadline = [], b"", time.monotonic() + timeout
        while time.monotonic() < deadline:
            buf += self.ser.read(256)
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                text = raw.decode(errors="replace").rstrip("\r")
                text = re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", text)  # console colours
                if text.strip() == line.strip() or text.startswith("nerf>"):
                    continue  # echo and prompt
                m = RESULT_RE.match(text)
                if m and m.group(1) == line.split()[0]:
                    return lines, m.group(2)  # `all` prints one @result per test, then its own
                if self.echo:
                    print("   ", text)
                lines.append(text)
        return lines, "TIMEOUT"


def parse_help(lines):
    cmds = []
    for t in lines:
        m = HELP_RE.match(t)
        if m and "." in m.group(4):
            cmds.append({"name": m.group(4), "auto": m.group(1) == "A", "interactive": m.group(2) == "I",
                         "destructive": m.group(3) == "D", "rest": m.group(5)})
    return cmds


def ask(question):
    while True:
        a = input(f"  {question} [y/n/s=skip] ").strip().lower()
        if a in ("y", "yes"):
            return "PASS"
        if a in ("n", "no"):
            return "FAIL"
        if a in ("s", "skip"):
            return "SKIP"


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port", required=True)
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--interactive", action="store_true", help="also run the tests that need a person")
    ap.add_argument("--only", help="comma-separated groups for the interactive tests (led,snd,in,...)")
    ap.add_argument("--run", help="run one command and print its output")
    ap.add_argument("--report", default=str(ROOT / "build" / "fw_test_report.md"))
    args = ap.parse_args()

    b = Board(args.port, args.baud)
    if args.run:
        _, res = b.run(args.run)
        print(f"=> {res}")
        return 0 if res != "FAIL" else 1

    results = []  # (name, result, note)
    print("== status")
    st_lines, _ = b.run("status", timeout=10)
    status = None
    for t in st_lines:
        if t.startswith("{"):
            try:
                status = json.loads(t)
            except json.JSONDecodeError:
                pass
    if status:
        for mod, state in status.get("init", {}).items():
            results.append((f"init.{mod}", "PASS" if state == "ok" else "FAIL", state))

    print("== help")
    b.echo = False
    help_lines, _ = b.run("help", timeout=10)
    b.echo = True
    cmds = parse_help(help_lines)
    print(f"   {len(cmds)} commands")

    print("== all")
    all_lines, all_res = b.run("all", timeout=600)
    for t in all_lines:
        m = RESULT_RE.match(t)
        if m and m.group(1) != "all":
            results.append((m.group(1), m.group(2), ""))
    if all_res == "TIMEOUT":
        results.append(("all", "FAIL", "timed out"))

    if args.interactive:
        groups = set(args.only.split(",")) if args.only else None
        for c in cmds:
            if not c["interactive"] or c["destructive"]:
                continue
            if groups and c["name"].split(".")[0] not in groups:
                continue
            go = input(f"\n== {c['name']} {c['rest']}\n  run it? [Y/n/q] ").strip().lower()
            if go == "q":
                break
            if go == "n":
                results.append((c["name"], "SKIP", "skipped by the tester"))
                continue
            lines, res = b.run(c["name"], timeout=300)
            asks = [t[5:].strip() for t in lines if t.startswith("ask: ")]
            note = ""
            if res == "INFO" and asks:
                answers = [ask(q) for q in asks]
                res = "FAIL" if "FAIL" in answers else ("SKIP" if all(a == "SKIP" for a in answers) else "PASS")
                note = "; ".join(f"{q} -> {a}" for q, a in zip(asks, answers))
            results.append((c["name"], res, note))

    report = Path(args.report)
    report.parent.mkdir(parents=True, exist_ok=True)
    when = dt.datetime.now().strftime("%Y-%m-%d %H:%M")
    fw = (status or {}).get("sys", {})
    out = [f"# Hardware test report, {when}", "",
           f"Port {args.port}. Firmware {fw.get('version', '?')} ({fw.get('built', '?')}), hardware {fw.get('hardware', '?')}.", "",
           "| Test | Result | Note |", "|---|---|---|"]
    out += [f"| {n} | {r} | {note} |" for n, r, note in results]
    if status:
        out += ["", "## Status at the start", "", "```json", json.dumps(status, indent=2), "```"]
    report.write_text("\n".join(out) + "\n", encoding="utf-8")

    fails = [n for n, r, _ in results if r in ("FAIL", "TIMEOUT")]
    print(f"\n{len(results)} results, {len(fails)} failed" + (f": {', '.join(fails)}" if fails else ""))
    print(f"report: {report}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
