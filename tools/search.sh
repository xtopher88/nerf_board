#!/bin/bash
# Search, build and route in this copy: tools/search.sh <seed> [runs] [million moves]. Takes about half an hour.
# Never run it in the real project folder: `build` replaces the board.
cd "$(dirname "$0")/.." || exit 1
case "$PWD" in */build/*) ;; *) echo "only in a copy under build/"; exit 1 ;; esac
PY=/c/Projects/AI_Design/kicad_builder/.venv/Scripts/python.exe
"$PY" -B tools/pack.py --reuse --runs "${2:-120}" --steps "${3:-80}" --seed "$1" > build/pack_log.txt 2>&1 || exit 1
"$PY" -B tools/explore.py --apply 0 > build/explore_log.txt 2>&1 || exit 1
(cd /c/Projects/AI_Design/kicad_builder && "$PY" -m kicad_builder "$(cygpath -m "$OLDPWD")" build) > build/build_log.txt 2>&1 || exit 1
"$PY" -B tools/explore.py --top 60 --keep 12 --tries 6 --iters 200 --in2 5 > build/explore_log.txt 2>&1
