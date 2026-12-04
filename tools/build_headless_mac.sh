#!/usr/bin/env bash
# Build the headless bring-up runner for macOS (Apple clang, arm64) in base-offset guest memory
# (FF7_FLAT_MEMORY=OFF: the guest's 2 GB live in one window above 4 GB). The local regression
# build for engine changes; run it with tools/run_headless_mac.sh. Safe to re-run (Ninja only
# rebuilds what changed; the ~830 generated files compile once per variant).
# usage: bash tools/build_headless_mac.sh [--ffnx] [--trace] [--clean]
#   --ffnx   separate build (build/headless-mac-ffnx) with FFNx linked in (FF7_HEADLESS_FFNX=ON),
#            in the Switch's configuration: Noop-only bgfx, null SoLoud, FFmpeg stub, no
#            companion, no framegen (the Mac defaults of cmake/ffnx.cmake, ffnx_audio.cmake,
#            bgfx.cmake). FFNx's pointer casts are warnings here; tools/ffnx_cast_census.sh counts them.
#   --trace  separate build (build/headless-mac-trace, or -ffnx-trace) with the lifted-function
#            entry ring on, so crashes and STOPs print the path that led there
#   --clean  delete the build directory first (a from-scratch, reproducible build)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$(dirname "${BASH_SOURCE[0]}")/env.sh"
TRACE=OFF
FFNX=OFF
FFMPEG=OFF
CLEAN=0
for a in "$@"; do
  case "$a" in
    --ffnx) FFNX=ON ;;
    --ffmpeg) FFNX=ON; FFMPEG=ON ;;   # --ffnx with the FFmpeg movie player (needs bash tools/build_ffmpeg_switch2.sh --mac)
    --trace) TRACE=ON ;;
    --clean) CLEAN=1 ;;
    *) echo "usage: $0 [--ffnx | --ffmpeg] [--trace] [--clean]" >&2; exit 64 ;;
  esac
done
OUT="$ROOT/build/headless-mac"
[ "$FFNX" = ON ] && OUT="$OUT-ffnx"
[ "$FFMPEG" = ON ] && OUT="$OUT-ffmpeg"
[ "$FFMPEG" = ON ] && [ ! -f "$ROOT/build/ffmpeg-mac/lib/libavcodec.a" ] && { echo "error: build/ffmpeg-mac missing (bash tools/build_ffmpeg_switch2.sh --mac)" >&2; exit 1; }
[ "$TRACE" = ON ] && OUT="$OUT-trace"
[ "$(uname -s)" = Darwin ] || { echo "error: macOS only (the Android headless build lives upstream)" >&2; exit 1; }
command -v cmake >/dev/null && command -v ninja >/dev/null || { echo "error: needs cmake and ninja (brew install cmake ninja)" >&2; exit 1; }
[ "$CLEAN" = 1 ] && rm -rf "$OUT"

# Always (re)configure: the options below are the build's definition, whatever an older cache says.
cmake -S "$ROOT/tests/headless" -B "$OUT" -G Ninja \
  -DCMAKE_C_COMPILER="$HOST_CC" -DCMAKE_CXX_COMPILER="$HOST_CXX" \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo -DFF7_FLAT_MEMORY=OFF -DFF7_TRACE=$TRACE -DFF7_HEADLESS_FFNX=$FFNX -DFF7_MAC_FFMPEG=$FFMPEG
cmake --build "$OUT" -- -j "$FF7NX_JOBS"
ls -la "$OUT/ff7_headless"
