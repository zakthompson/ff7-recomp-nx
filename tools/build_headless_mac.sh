#!/usr/bin/env bash
# Build the headless bring-up runner for macOS (Apple clang, arm64) in base-offset guest memory
# (FF7_FLAT_MEMORY=OFF: the guest's 2 GB live in one window above 4 GB). The local regression
# build for engine changes; run it with tools/run_headless_mac.sh. Safe to re-run (Ninja only
# rebuilds what changed; the ~830 generated files compile once per variant).
# usage: bash tools/build_headless_mac.sh [--trace] [--clean]
#   --trace  separate build (build/headless-mac-trace) with the lifted-function entry ring on,
#            so crashes and STOPs print the path that led there
#   --clean  delete the build directory first (a from-scratch, reproducible build)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$(dirname "${BASH_SOURCE[0]}")/env.sh"
OUT="$ROOT/build/headless-mac"
TRACE=OFF
CLEAN=0
for a in "$@"; do
  case "$a" in
    --trace) OUT="$ROOT/build/headless-mac-trace"; TRACE=ON ;;
    --clean) CLEAN=1 ;;
    *) echo "usage: $0 [--trace] [--clean]" >&2; exit 64 ;;
  esac
done
[ "$(uname -s)" = Darwin ] || { echo "error: macOS only (Android: tools/build_headless.sh)" >&2; exit 1; }
command -v cmake >/dev/null && command -v ninja >/dev/null || { echo "error: needs cmake and ninja (brew install cmake ninja)" >&2; exit 1; }
[ "$CLEAN" = 1 ] && rm -rf "$OUT"

# Always (re)configure: the options below are the build's definition, whatever an older cache says.
cmake -S "$ROOT/tests/headless" -B "$OUT" -G Ninja \
  -DCMAKE_C_COMPILER="$HOST_CC" -DCMAKE_CXX_COMPILER="$HOST_CXX" \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo -DFF7_FLAT_MEMORY=OFF -DFF7_TRACE=$TRACE
cmake --build "$OUT" -- -j "$(sysctl -n hw.ncpu)"
ls -la "$OUT/ff7_headless"
