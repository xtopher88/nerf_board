"""Build and run the firmware's host unit tests (firmware/test/host) on this PC.

    python tools/host_test.py            # configure if needed, build, run every test
    python tools/host_test.py engine     # only tests whose name contains "engine"
    python tools/host_test.py --clean    # start from an empty build folder

Needs a C++17 compiler for the PC (clang++ or g++), CMake and Ninja. Each is taken from PATH, or else from the usual
Windows install places: LLVM-MinGW from winget, and CMake and Ninja from the ESP-IDF tools folder. The build goes to
firmware/build_host/ (not committed).
"""
from __future__ import annotations

import glob
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "firmware" / "test" / "host"
BUILD = ROOT / "firmware" / "build_host"


def find(exe: str, patterns: list[str]) -> str | None:
    p = shutil.which(exe)
    if p:
        return p
    for pat in patterns:
        hits = sorted(glob.glob(os.path.expandvars(pat)))
        if hits:
            return hits[-1]
    return None


def tools() -> tuple[str, str, str]:
    local = os.environ.get("LOCALAPPDATA", "")
    cxx = find("clang++", [local + r"\Microsoft\WinGet\Packages\MartinStorsjo.LLVM-MinGW*\*\bin\clang++.exe",
                           r"C:\llvm-mingw*\bin\clang++.exe"]) or shutil.which("g++")
    cmake = find("cmake", [r"C:\Espressif\tools\cmake\*\bin\cmake.exe"])
    ninja = find("ninja", [r"C:\Espressif\tools\ninja\*\ninja.exe"])
    missing = [n for n, v in (("a C++ compiler (clang++ or g++)", cxx), ("cmake", cmake), ("ninja", ninja)) if not v]
    if missing:
        sys.exit("host_test: not found: " + ", ".join(missing) +
                 ". On Windows: winget install MartinStorsjo.LLVM-MinGW.UCRT; CMake and Ninja come with ESP-IDF.")
    return cxx, cmake, ninja  # type: ignore[return-value]


def main() -> int:
    args = sys.argv[1:]
    if "--clean" in args:
        args.remove("--clean")
        shutil.rmtree(BUILD, ignore_errors=True)
    cxx, cmake, ninja = tools()
    env = dict(os.environ)
    # The compiler's own folder first, so its runtime DLLs are found when the tests run.
    env["PATH"] = os.pathsep.join([str(Path(cxx).parent), str(Path(ninja).parent), env.get("PATH", "")])
    if not (BUILD / "build.ninja").exists():
        r = subprocess.run([cmake, "-S", str(SRC), "-B", str(BUILD), "-G", "Ninja",
                            f"-DCMAKE_CXX_COMPILER={cxx}", f"-DCMAKE_MAKE_PROGRAM={ninja}",
                            "-DCMAKE_BUILD_TYPE=Debug"], env=env)
        if r.returncode:
            return r.returncode
    r = subprocess.run([cmake, "--build", str(BUILD)], env=env)
    if r.returncode:
        return r.returncode
    exe = BUILD / ("host_tests.exe" if os.name == "nt" else "host_tests")
    return subprocess.run([str(exe), *args], env=env).returncode


if __name__ == "__main__":
    sys.exit(main())
