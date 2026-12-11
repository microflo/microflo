#!/bin/bash
# Native build/test helper for MicroFlo 2.0 (Termux, no working cmake).
# Builds a Unity test executable and runs it.
# Usage: ./tools/build_test.sh <test-dir-name> [extra .cpp files...]
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
NAME="$1"; shift
EXTRA_SRC="$*"
TEST_DIR="$ROOT/test/$NAME"
OUT="$ROOT/build/$NAME"
mkdir -p "$ROOT/build"

SRC=""
for f in "$TEST_DIR"/*.cpp; do
    [ -f "$f" ] && SRC="$SRC $f"
done
if [ -n "$EXTRA_SRC" ]; then
    SRC="$SRC $EXTRA_SRC"
fi

c++ -std=gnu++17 -fexceptions -include stdint.h \
    -I"$ROOT/src" -I"$ROOT/src/components" -I"$TEST_DIR" \
    -I"$ROOT/build/unity/src" -I"$ROOT/build/arduinojson/src" \
    -DPIO_UNIT_TESTING \
    "$ROOT/build/unity/src/unity.c" \
    "$ROOT/src/microflo/microflo.cpp" \
    "$ROOT/src/microflo/component.cpp" \
    "$ROOT/src/microflo/packet.cpp" \
    "$ROOT/src/microflo/graphloader.cpp" \
    "$ROOT/src/components/components.cpp" \
    $SRC \
    -o "$OUT" 2>&1
"$OUT"
