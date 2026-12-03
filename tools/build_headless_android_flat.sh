#!/usr/bin/env bash
# Build the headless runner for Android arm64 in flat guest memory (FF7_FLAT_MEMORY=ON: guest
# VA == host address), from the Mac, with the Android NDK. A link check: the result does not
# run here (tools/build_headless.sh + adb is the Windows/device path). It proves the flat
# model -- what the Android app ships -- still configures, compiles and links after engine
# changes made for the base-offset (Switch, macOS) model.
# usage: bash tools/build_headless_android_flat.sh [--clean]
#   --clean  delete the build directory first
# Environment:
#   FF7_FLAT_NDK  NDK directory (default: the newest under ~/Library/Android/sdk/ndk/)
# Output: build/headless-android-flat/ff7_headless (aarch64, API 29).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
. "$ROOT/tools/caps.sh"   # FF7NX_JOBS, background QoS
OUT="$ROOT/build/headless-android-flat"
CLEAN=0
for a in "$@"; do
  case "$a" in
    --clean) CLEAN=1 ;;
    *) echo "usage: $0 [--clean]" >&2; exit 64 ;;
  esac
done
command -v cmake >/dev/null && command -v ninja >/dev/null || { echo "error: needs cmake and ninja (brew install cmake ninja)" >&2; exit 1; }
NDK_DIR="${FF7_FLAT_NDK:-}"
if [ -z "$NDK_DIR" ]; then
  NDK_DIR="$(ls -d "$HOME/Library/Android/sdk/ndk/"*/ 2>/dev/null | sed 's:/$::' | sort -V | tail -n 1 || true)"
fi
TC="$NDK_DIR/build/cmake/android.toolchain.cmake"
[ -n "$NDK_DIR" ] && [ -f "$TC" ] || { echo "error: no Android NDK (looked in ~/Library/Android/sdk/ndk/; set FF7_FLAT_NDK)" >&2; exit 1; }
echo "[build_headless_android_flat] NDK $NDK_DIR"
[ "$CLEAN" = 1 ] && rm -rf "$OUT"

# Always (re)configure: the options below are the build's definition.
cmake -S "$ROOT/tests/headless" -B "$OUT" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$TC" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo -DFF7_FLAT_MEMORY=ON -DFF7_TRACE=OFF
cmake --build "$OUT" -- -j "$FF7NX_JOBS"
file "$OUT/ff7_headless"
