#!/usr/bin/env bash
# NavEngine parity replay: Java NavEngine.java (test app) vs C++ nav_engine.cpp on the same scripted drives.
# Usage: run.sh <NavEngine.java> <dirport fx folder> [out]. Exit 0 = every status field equal (doubles: rel 1e-9 / abs 1e-7).
set -euo pipefail
HERE="$(cd -- "$(dirname -- "$0")" && pwd)"; APP="$HERE/../../app/src/main/cpp"; OUT="${3:-${TMPDIR:-/tmp}/navreplay}"
mkdir -p "$OUT/java/com/iosmaps/renderer/demo" "$OUT/classes" "$OUT/drives"
cp "$1" "$HERE/NavEngineReplay.java" "$OUT/java/com/iosmaps/renderer/demo/"
javac -J-Djava.io.tmpdir="$OUT" -d "$OUT/classes" "$OUT"/java/com/iosmaps/renderer/demo/*.java
g++ -std=c++17 -O2 -Wall -Wextra -I "$APP" "$HERE/nav_engine_replay.cpp" "$APP/nav_engine.cpp" -o "$OUT/nav_engine_replay"
python3 -B "$HERE/gen.py" "$2" "$OUT/drives" > "$OUT/names.txt"
python3 -B "$HERE/compare.py" "$OUT" $(cat "$OUT/names.txt")
