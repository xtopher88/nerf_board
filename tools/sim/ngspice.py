"""Thin ctypes driver for KiCad's ngspice.dll (no separate ngspice install needed).

Copied from kiln_controller/tools/sim/ngspice.py (2026-11-28), with an option to return every named vector of a .tran or
.op run.
"""
from __future__ import annotations

import ctypes as C
import os
from pathlib import Path

import numpy as np

KICAD_BIN = Path(os.environ.get("KICAD_BIN", r"C:\Program Files\KiCad\10.0\bin"))


class _VecInfo(C.Structure):
    _fields_ = [("name", C.c_char_p), ("type", C.c_int), ("flags", C.c_short),
                ("real", C.POINTER(C.c_double)), ("comp", C.c_void_p), ("length", C.c_int)]


_PRINT = C.CFUNCTYPE(C.c_int, C.c_char_p, C.c_int, C.c_void_p)
_STAT = C.CFUNCTYPE(C.c_int, C.c_char_p, C.c_int, C.c_void_p)
_EXIT = C.CFUNCTYPE(C.c_int, C.c_int, C.c_bool, C.c_bool, C.c_int, C.c_void_p)


class SimError(RuntimeError):
    pass


class NgSpice:
    """One loaded engine. ngspice is a process-wide singleton, so use `engine()`."""

    def __init__(self):
        os.add_dll_directory(str(KICAD_BIN))
        self.lib = C.CDLL(str(KICAD_BIN / "ngspice.dll"))
        self.lib.ngGet_Vec_Info.restype = C.POINTER(_VecInfo)
        self.lib.ngSpice_Command.argtypes = [C.c_char_p]
        self.log: list[str] = []
        self._cb = (_PRINT(self._on_print), _STAT(lambda *_: 0), _EXIT(lambda *_: 0))
        self.lib.ngSpice_Init(self._cb[0], self._cb[1], self._cb[2], None, None, None, None)

    def _on_print(self, text, _id, _user):
        self.log.append(text.decode(errors="replace"))
        return 0

    def cmd(self, command: str) -> None:
        self.lib.ngSpice_Command(command.encode())

    def run(self, netlist: str, analysis: str, vectors: list[str]) -> dict[str, np.ndarray]:
        """Load a netlist, run one analysis line, return the named vectors (lower-case net names)."""
        self.log.clear()
        lines = [ln.encode() for ln in netlist.splitlines() if ln.strip()]
        array = (C.c_char_p * (len(lines) + 1))(*lines, None)
        if self.lib.ngSpice_Circ(array) != 0:
            raise SimError("netlist rejected:\n" + self.errors())
        try:
            self.cmd(analysis)
            bad = self.errors()
            if bad:
                raise SimError(f"{analysis}: {bad}")
            out = {}
            for name in vectors:
                info = self.lib.ngGet_Vec_Info(name.encode())
                if not info or not info.contents.real:
                    raise SimError(f"no vector {name!r} after {analysis}: {''.join(self.log)[-600:]}")
                v = info.contents
                out[name] = np.ctypeslib.as_array(v.real, shape=(v.length,)).copy()
            return out
        finally:
            self.cmd("destroy all")
            self.cmd("remcirc")

    def errors(self) -> str:
        keys = ("error", "singular", "timestep too small", "no convergence", "doanalyses")
        hits = [ln for ln in self.log if any(k in ln.lower() for k in keys) and "warning" not in ln.lower()]
        return "".join(hits)[:1500]


_engine: NgSpice | None = None


def engine() -> NgSpice:
    global _engine
    if _engine is None:
        _engine = NgSpice()
    return _engine
