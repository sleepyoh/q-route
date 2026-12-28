#!/usr/bin/env bash
# Every test at the same time, after ./build.sh. No game, no window. Usage: tests/run.sh [GAME_DIR]
set -uo pipefail
cd "$(dirname "$0")/.."
out="$(mktemp -d)"; trap 'rm -rf "$out"' EXIT
native() { g++ -std=c++20 -O2 -Wall -Wextra "tests/$1.cpp" -o "build/$1" && "build/$1" build/qroute.idx build/qroute.nav; }
declare -A job
run() { local name="$1"; shift; "$@" > "$out/$name" 2>&1 & job[$name]=$!; }
for t in navtest trailtest farmtest; do run "$t" native "$t"; done
run chains python3 tests/chaintest.py build/qroute.idx
run app python3 tests/apptest.py
run window python3 tests/windowtest.py
run wine tests/wine.sh "$@"
rc=0
for name in "${!job[@]}"; do
  if wait "${job[$name]}"; then echo "ok    $name ($(grep -c '^PASS' "$out/$name") passed)"; else rc=1; echo "FAIL  $name"; cat "$out/$name"; fi
done
exit $rc
