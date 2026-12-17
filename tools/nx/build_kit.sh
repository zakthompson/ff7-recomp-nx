#!/usr/bin/env bash
# Build and pack the Switch 2 engine kit: the game NRO's engine without the lift (tools/nx/make_kit.py has the layout).
# Needs no game files, and the kit holds none (tools/nx/kit_gate.py checks it before the zip is written).
#   1. configure build/nx-kit as tools/nx/build_switch2.sh --game does, with -DFF7NX_KIT=ON (FF7_NO_GUEST: no lift) and
#      -DFF7NX_PREFIX_MAP (tools/env.sh FF7_PREFIX_MAP: the repo root mapped to "ff7recomp" in every object)
#   2. build what the game ELF links (the --game target list, plus nx_thread_detach, which --game's link builds)
#   3. make_kit.py build/nx-kit build/kit: build/kit/kit-switch2-<VERSION>.zip (kit format 2: the runtime block, made in
#      build/nx-kit/runtime-block by tools/nx/make_runtime_block.py; clang compile args; the NACP and romfs image)
# usage: bash tools/nx/build_kit.sh [--allow-dirty] [--release]
#   --allow-dirty  pack a tree with uncommitted changes (make_kit.py logs it; refused without it, exit 2)
#   --release      a release kit: the gate refuses a licenses/TODO-Task14 too (an unfinished list: make_kit.py has
#                  written the whole list, tools/release/THIRD-PARTY-NOTICES.md's, since Task 14)
#   FF7NX_KIT_DEFAULT_ICON=1  libounce's default icon when docs/images/icon.svg cannot be made one (tools/nx/kit_icon.sh)
# Needs $DEVKITPRO (default /opt/devkitpro) with libounce, switch-curl, switch-zlib (PL1: libcurl, libminizip, libz) and switch-tools (nacptool, build_romfs), build/ffmpeg-switch2 (tools/build_ffmpeg_switch2.sh) and
# build/shaders (tools/compile_shaders.sh).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
. "$ROOT/tools/env.sh"   # caps (FF7NX_JOBS, background QoS) and $PY
FLAGS=()
for a in "$@"; do
  case "$a" in
    --allow-dirty|--release) FLAGS+=("$a") ;;
    *) echo "usage: $0 [--allow-dirty] [--release]" >&2; exit 64 ;;
  esac
done
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
TC="$DEVKITPRO/libounce/cmake/Switch2.cmake"
[ -f "$TC" ] || { echo "error: $TC not found (install devkitPro with libounce; set DEVKITPRO)" >&2; exit 1; }
command -v cmake >/dev/null && command -v ninja >/dev/null || { echo "error: needs cmake and ninja" >&2; exit 1; }
OUT="$ROOT/build/nx-kit"
mkdir -p "$OUT"
# the NRO's icon (sd/icon.jpg in the kit; the builder's elf2nro takes it): refused without sips unless
# FF7NX_KIT_DEFAULT_ICON=1 (libounce's default icon, logged)
bash "$ROOT/tools/nx/kit_icon.sh" "$ROOT/docs/images/icon.svg" "$OUT/icon.jpg" || { echo "error: no kit icon" >&2; exit 1; }
# the repo root out of the kit's objects (__FILE__ in bx/bgfx asserts, FFNx traces): tools/env.sh FF7_PREFIX_MAP;
# kit_gate.py refuses a kit that still holds the root or $HOME. Two space-separated options: a root with a space (or a
# ';', CMake's list separator) cannot be passed whole, so it is refused here rather than half-mapped.
case "$ROOT" in *[[:space:]\;]*) echo "error: the repo root $ROOT holds a space or ';': the kit's path strip (FF7_PREFIX_MAP) cannot name it; move the checkout" >&2; exit 1 ;; esac
echo "build_kit: path strip $FF7_PREFIX_MAP"
# the kit's launcher is borealis (FF7NX_LAUNCHER=brls, the default: M4b-R2): its objects, borealis, SDL3 and the core
# (curl and minizip from PL1) go into rt/, and build/nx-kit/romfs into the kit's romfs/ (M4b-R29, R30)
cmake -S "$ROOT/src/nx" -B "$OUT" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release \
  -DFF7NX_KIT=ON -DFF7_BGFX_RENDERERS=nx -DFF7_AUDIO_OUT=audren -DFF7NX_PREFIX_MAP="$FF7_PREFIX_MAP" \
  -DFF7NX_LAUNCHER=brls   # given on every configure: a build dir configured with =stub keeps that in its cache
# the launcher's targets are also listed, per console, in tools/nx/build_nx.sh's --game (UI=...): a change to one list
# changes the other (S1b P21: the two lists predate S1b and stay two)
cmake --build "$OUT" --target ff7_core ffnx nx_game_platform nx_platform nx_entry nx_game_main nx_thread_detach bgfx \
  ff7_launcher_core ff7_launcher_ui borealis SDL3-static \
  -- -k 0 || { echo "error: the kit build failed" >&2; exit 1; }
"$PY" -I "$ROOT/tools/nx/make_kit.py" "$OUT" "$ROOT/build/kit" ${FLAGS[@]+"${FLAGS[@]}"}
