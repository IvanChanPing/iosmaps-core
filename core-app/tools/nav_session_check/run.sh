#!/usr/bin/env bash
# nav_session host check: drives nav_session.cpp (C++ trip session) with the golden Apple routes as the route source and a
# scripted clock + GPS, and checks phases, retries, reroute, prompts and text. Usage: NAVCAM_LIB=<libnavcam.a built for this machine> run.sh <json include dir> <dirport fx> [out]
set -euo pipefail
HERE="$(cd -- "$(dirname -- "$0")" && pwd)"; APP="$HERE/../../app/src/main/cpp"; OUT="${3:-${TMPDIR:-/tmp}/navsession}"
mkdir -p "$OUT"
g++ -std=c++17 -O1 -g -Wall -Wextra -pthread -I "$APP" -I "$1" "$HERE/nav_session_check.cpp" "$APP/nav_session.cpp" "$APP/nav_engine.cpp" "$APP/nav_matcher.cpp" "$NAVCAM_LIB" \
    -o "$OUT/nav_session_check"
"$OUT/nav_session_check" "$2"
