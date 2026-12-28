#!/usr/bin/env bash
# Host build + run of tools/directions_golden.cpp (apple_directions.cpp parity with the Java port's golden fixtures).
# Usage: tools/directions_golden.sh <nlohmann json single_include dir> <dirport dir> [out dir]. Exit 0 = all passed.
set -euo pipefail
HERE="$(cd -- "$(dirname -- "$0")" && pwd)"; APP="$HERE/../app/src/main/cpp"; OUT="${3:-${TMPDIR:-/tmp}/dirgolden}"; mkdir -p "$OUT"
g++ -std=c++17 -O2 -Wall -Wextra -I "$APP" -I "$1" "$HERE/directions_golden.cpp" "$APP/apple_directions.cpp" -o "$OUT/directions_golden"
"$OUT/directions_golden" "$APP/data/directions_schema.json" "$2"
