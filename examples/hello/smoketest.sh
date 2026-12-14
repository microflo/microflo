#!/bin/sh
# Smoke test for the Node-free hello world chain (README):
# .fbp --(self-hosted fbpparse)--> FBP JSON --(GraphLoader)--> running network.
# Invoked by CTest (CMakeLists.txt) with the two binary paths as arguments.
set -e
cd "$(dirname "$0")/../.."
FBPPARSE="$1"
HELLO="$2"

graph="$(mktemp)"
trap 'rm -f "$graph"' EXIT

"$FBPPARSE" graphs/fbpparse.fbp.json examples/hello/hello.fbp > "$graph" 2>/dev/null

out=$("$HELLO" "$graph")
if ! printf '%s\n' "$out" | grep -qx 'Hello, World!'; then
    echo "hello chain smoke test failed: unexpected output: $out" >&2
    exit 1
fi
echo "hello chain smoke test passed: $out"
