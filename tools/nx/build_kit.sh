#!/usr/bin/env bash
# Build and pack the Switch 2 engine kit: the game NRO's engine without the lift (tools/nx/make_kit.py has the layout).
# Needs no game files, and the kit holds none (tools/nx/kit_gate.py checks it before the zip is written).
#   1. configure build/nx-kit as tools/nx/build_switch2.sh --game does, with -DFF7NX_KIT=ON (FF7_NO_GUEST: no lift)
#   2. build what the game ELF links (the --game target list, plus nx_thread_detach, which --game's link builds)
#   3. make_kit.py build/nx-kit build/kit: build/kit/kit-switch2-<VERSION>.zip
# usage: bash tools/nx/build_kit.sh [--allow-dirty]
#   --allow-dirty  pack a tree with uncommitted changes (make_kit.py logs it; refused without it, exit 2)
# Needs $DEVKITPRO (default /opt/devkitpro) with libounce, build/ffmpeg-switch2 (tools/build_ffmpeg_switch2.sh) and
# build/shaders (tools/compile_shaders.sh).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
. "$ROOT/tools/env.sh"   # caps (FF7NX_JOBS, background QoS) and $PY
ALLOW=()
for a in "$@"; do
  case "$a" in
    --allow-dirty) ALLOW=(--allow-dirty) ;;
    *) echo "usage: $0 [--allow-dirty]" >&2; exit 64 ;;
  esac
done
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
TC="$DEVKITPRO/libounce/cmake/Switch2.cmake"
[ -f "$TC" ] || { echo "error: $TC not found (install devkitPro with libounce; set DEVKITPRO)" >&2; exit 1; }
command -v cmake >/dev/null && command -v ninja >/dev/null || { echo "error: needs cmake and ninja" >&2; exit 1; }
OUT="$ROOT/build/nx-kit"
mkdir -p "$OUT"
# the NRO's icon (sd/icon.jpg in the kit; the builder's elf2nro takes it), made as build_switch2.sh --game makes it
if command -v sips >/dev/null && [ -f "$ROOT/docs/images/icon.svg" ] \
   && sips -s format jpeg -z 256 256 "$ROOT/docs/images/icon.svg" --out "$OUT/icon.jpg" >/dev/null 2>&1; then
  :
else
  cp "$DEVKITPRO/libounce/default_icon.jpg" "$OUT/icon.jpg"
  echo "note: no sips (macOS), no docs/images/icon.svg, or sips failed: the kit carries libounce's default icon" >&2
fi
cmake -S "$ROOT/src/nx" -B "$OUT" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release \
  -DFF7NX_KIT=ON -DFF7_BGFX_RENDERERS=nx -DFF7_AUDIO_OUT=audren
cmake --build "$OUT" --target ff7_core ffnx nx_game_platform nx_platform nx_entry nx_game_main nx_thread_detach bgfx \
  -- -k 0 || { echo "error: the kit build failed" >&2; exit 1; }
"$PY" -I "$ROOT/tools/nx/make_kit.py" "$OUT" "$ROOT/build/kit" ${ALLOW[@]+"${ALLOW[@]}"}
