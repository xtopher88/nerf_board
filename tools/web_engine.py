"""Build the engine for the web page: firmware/components/engine (and leds/core.cpp) to web/engine.js.

    python tools/web_engine.py          # build web/engine.js
    python tools/web_engine.py --test   # build, then run web/engine/smoke_test.js with Node

Needs Emscripten: emcc on PATH, or the emsdk at C:\\emsdk (or EMSDK set). The output is one JavaScript file with the
WebAssembly inside it (SINGLE_FILE), so the page still opens straight from disk, with no server. It is committed, so
the page works without building; rebuild it after changing the engine.
"""
from __future__ import annotations

import glob
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FW = ROOT / "firmware" / "components"
OUT = ROOT / "web" / "engine.js"

SRCS = [ROOT / "web" / "engine" / "wasm_api.cpp",
        *(FW / "engine" / f for f in ("value.cpp", "profile.cpp", "motion.cpp", "lights.cpp", "buttons.cpp", "engine.cpp", "trace.cpp")),
        FW / "leds" / "core.cpp"]

EXPORTS = ["bfx_load", "bfx_seed", "bfx_button", "bfx_power", "bfx_motion", "bfx_battery", "bfx_usb", "bfx_advance",
           "bfx_render", "bfx_led_count", "bfx_state", "bfx_drain", "bfx_cal_start", "bfx_cal_cancel",
           "bfx_mount_from_axes", "bfx_version", "bfx_start_page", "bfx_sound_done", "bfx_motion_view",
           "bfx_inject", "bfx_fire_start", "bfx_set_var", "bfx_stop_page", "bfx_trace"]


def emsdk_dir() -> Path | None:
    for d in (os.environ.get("EMSDK"), r"C:\emsdk", str(Path.home() / "emsdk")):
        if d and (Path(d) / "upstream" / "emscripten").exists():
            return Path(d)
    return None


def emcc_cmd() -> tuple[list[str], dict]:
    env = dict(os.environ)
    p = shutil.which("em++")
    if p:
        return [p], env
    d = emsdk_dir()
    if not d:
        sys.exit("web_engine: Emscripten not found. Install it: git clone https://github.com/emscripten-core/emsdk "
                 "C:\\emsdk, then emsdk install latest and emsdk activate latest.")
    em = d / "upstream" / "emscripten"
    # emsdk's Node: node/<version>/node.exe on Windows, node/<version>/bin/node elsewhere.
    node = sorted(glob.glob(str(d / "node" / "*" / "node.exe")) + glob.glob(str(d / "node" / "*" / "bin" / "node")))
    py = sorted(glob.glob(str(d / "python" / "*")))
    env["EMSDK"] = str(d)
    env["PATH"] = os.pathsep.join([str(em), *(str(Path(n).parent) for n in node[-1:]), *(py[-1:]), env.get("PATH", "")])
    if node:
        env["EM_NODE_JS"] = node[-1]
    for name in (("em++.exe", "em++.bat") if os.name == "nt" else ("em++",)):
        if (em / name).exists():
            return [str(em / name)], env
    return [sys.executable, str(em / "em++.py")], env


def node_cmd(env: dict) -> str | None:
    if env.get("EM_NODE_JS"):
        return env["EM_NODE_JS"]
    return shutil.which("node")


def main() -> int:
    emcc, env = emcc_cmd()
    args = [*emcc, *map(str, SRCS),
            "-I", str(FW / "engine" / "include"), "-I", str(FW / "leds" / "include"),
            "-std=c++17", "-Os", "-fno-exceptions",
            "-sSINGLE_FILE=1", "-sMODULARIZE=1", "-sEXPORT_NAME=BlasterEngine", "-sALLOW_MEMORY_GROWTH=1",
            "-sENVIRONMENT=web,node", "-sFILESYSTEM=0",
            "-sEXPORTED_FUNCTIONS=" + ",".join("_" + e for e in EXPORTS),
            "-sEXPORTED_RUNTIME_METHODS=ccall,cwrap,UTF8ToString,HEAPU8,HEAPF32",
            "-o", str(OUT)]
    r = subprocess.run(args, env=env)
    if r.returncode:
        return r.returncode
    print(f"wrote {OUT.relative_to(ROOT)} ({OUT.stat().st_size // 1024} KB)")
    if "--test" in sys.argv:
        node = node_cmd(env)
        if not node:
            sys.exit("web_engine: node not found for --test")
        return subprocess.run([node, str(ROOT / "web" / "engine" / "smoke_test.js")]).returncode
    return 0


if __name__ == "__main__":
    sys.exit(main())
