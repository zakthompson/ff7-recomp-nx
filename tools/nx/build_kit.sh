#!/usr/bin/env bash
# Build and pack a console's engine kit: the game NRO's engine without the lift (tools/nx/make_kit.py has the layout).
# Needs no game files, and the kit holds none (tools/nx/kit_gate.py checks it before the zip is written).
#   1. configure the console's kit build as tools/nx/build_nx.sh --console <c> --game does, with -DFF7NX_KIT=ON
#      (FF7_NO_GUEST: no lift) and -DFF7NX_PREFIX_MAP (tools/env.sh FF7_PREFIX_MAP: the repo root mapped to "ff7recomp"
#      in every object):
#        switch2  libounce ($DEVKITPRO/libounce/cmake/Switch2.cmake), bgfx Vulkan (nx), build/nx-kit
#        switch1  libnx ($DEVKITPRO/cmake/Switch.cmake: the A57's flags), bgfx OpenGL ES (nx-gles), build/nx1-kit
#   2. build what the game ELF links (the --game target list, plus nx_thread_detach, which --game's link builds)
#   3. make_kit.py <build> build/kit --console <c>: build/kit/kit-<c>-<VERSION>.zip (kit format 2: the runtime block,
#      made in <build>/runtime-block by tools/nx/make_runtime_block.py, which refuses two versions of one C++ class
#      (vtable_sizes.py: 0.2.1's crash at Play); clang compile args; the NACP and romfs image)
# usage: bash tools/nx/build_kit.sh [--console switch1|switch2] [--allow-dirty] [--release]
#   --console      the kit's console (default switch2: the Switch 2 kit, 0.1.0's only one)
#   --allow-dirty  pack a tree with uncommitted changes (make_kit.py logs it; refused without it, exit 2)
#   --release      a release kit: the gate refuses a licenses/TODO-Task14 too (an unfinished list: make_kit.py has
#                  written the whole list, tools/release/THIRD-PARTY-NOTICES.md's, since Task 14)
#   FF7NX_KIT_DEFAULT_ICON=1  libounce's default icon when docs/images/icon.svg cannot be made one (tools/nx/kit_icon.sh)
# Needs $DEVKITPRO (default /opt/devkitpro) with devkitA64, switch-curl, switch-zlib (PL1: libcurl, libminizip, libz)
# and switch-tools (nacptool, build_romfs); for switch2 libounce and OunceVK, for switch1 libnx, deko3d, uam,
# switch-mesa and switch-libdrm_nouveau; build/ffmpeg-<console> (tools/build_ffmpeg_nx.sh --<console>) and build/shaders
# (tools/compile_shaders.sh).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
. "$ROOT/tools/env.sh"   # caps (FF7NX_JOBS, background QoS) and $PY
usage() { echo "usage: $0 [--console switch1|switch2] [--allow-dirty] [--release]" >&2; exit 64; }
FLAGS=()
# CONSOLE, not FF7NX_CONSOLE: in the shell that name is the console's FTP address (tools/env.sh)
CONSOLE=switch2
while [ $# -gt 0 ]; do
  case "$1" in
    --allow-dirty|--release) FLAGS+=("$1") ;;
    --console)
      [ $# -ge 2 ] || usage
      case "$2" in switch1|switch2) CONSOLE="$2" ;; *) echo "error: --console takes switch1 or switch2, not '$2'" >&2; exit 64 ;; esac
      shift ;;
    *) usage ;;
  esac
  shift
done
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
if [ "$CONSOLE" = switch2 ]; then
  TC="$DEVKITPRO/libounce/cmake/Switch2.cmake"
  [ -f "$TC" ] || { echo "error: $TC not found (install devkitPro with libounce; set DEVKITPRO)" >&2; exit 1; }
  OUT="$ROOT/build/nx-kit"
  RENDERERS=nx
else
  TC="$DEVKITPRO/cmake/Switch.cmake"
  [ -f "$TC" ] || { echo "error: $TC not found (install devkitPro with libnx: dkp-pacman -S switch-dev; set DEVKITPRO)" >&2; exit 1; }
  OUT="$ROOT/build/nx1-kit"
  RENDERERS=nx-gles   # cmake/bgfx.cmake: OpenGL ES 3.1 on switch-mesa
fi
command -v cmake >/dev/null && command -v ninja >/dev/null || { echo "error: needs cmake and ninja" >&2; exit 1; }
# FFmpeg for the console: the kit's runtime block links it (checked before the long build, not after it)
FFMPEG="$ROOT/build/ffmpeg-$CONSOLE"
[ -f "$FFMPEG/lib/libavcodec.a" ] \
  || { echo "error: no $FFMPEG/lib/libavcodec.a: build FFmpeg for the console first (bash tools/build_ffmpeg_nx.sh --$CONSOLE)" >&2; exit 1; }
echo "build_kit: console $CONSOLE: $(basename "$TC"), bgfx $RENDERERS, $OUT, $FFMPEG"
mkdir -p "$OUT"
# the NRO's icon (sd/icon.jpg in the kit; the builder's elf2nro takes it): refused without sips unless
# FF7NX_KIT_DEFAULT_ICON=1 (libounce's default icon, logged)
bash "$ROOT/tools/nx/kit_icon.sh" "$ROOT/docs/images/icon.svg" "$OUT/icon.jpg" || { echo "error: no kit icon" >&2; exit 1; }
# the repo root out of the kit's objects (__FILE__ in bx/bgfx asserts, FFNx traces): tools/env.sh FF7_PREFIX_MAP;
# kit_gate.py refuses a kit that still holds the root or $HOME. Two space-separated options: a root with a space (or a
# ';', CMake's list separator) cannot be passed whole, so it is refused here rather than half-mapped.
case "$ROOT" in *[[:space:]\;]*) echo "error: the repo root $ROOT holds a space or ';': the kit's path strip (FF7_PREFIX_MAP) cannot name it; move the checkout" >&2; exit 1 ;; esac
echo "build_kit: path strip $FF7_PREFIX_MAP"
# the kit's launcher is borealis (FF7NX_LAUNCHER=brls, the default: M4b-R2): its objects, borealis (with SDL3 on
# switch2, deko3d on switch1) and the core (curl and minizip from PL1) go into the runtime block, and <build>/romfs into
# the kit's nro/romfs.bin (M4b-R29, R30; switch1's holds deko3d's shaders/*.dksh, which the gate requires)
cmake -S "$ROOT/src/nx" -B "$OUT" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release \
  -DFF7NX_KIT=ON -DFF7_BGFX_RENDERERS=$RENDERERS -DFF7_AUDIO_OUT=audren -DFF7NX_PREFIX_MAP="$FF7_PREFIX_MAP" \
  -DFF7NX_LAUNCHER=brls   # given on every configure: a build dir configured with =stub keeps that in its cache
# the launcher's targets per console: borealis on deko3d (switch1) or on Vulkan with SDL3 (switch2). The same list is in
# tools/nx/build_nx.sh's --game (UI=...): a change to one list changes the other (S1b P21: two lists, older than S1b)
if [ "$CONSOLE" = switch1 ]; then UI=(borealis ff7_launcher_ui); else UI=(borealis SDL3-static ff7_launcher_ui); fi
# switch1's own object: the OpenGL driver's buffers (src/nx/CMakeLists.txt nx_drm_nouveau)
DRM=(); [ "$CONSOLE" = switch1 ] && DRM=(nx_drm_nouveau)
cmake --build "$OUT" --target ff7_core ffnx nx_game_platform nx_platform nx_entry nx_game_main nx_thread_detach bgfx \
  ff7_launcher_core "${UI[@]}" ${DRM[@]+"${DRM[@]}"} \
  -- -k 0 || { echo "error: the kit build failed" >&2; exit 1; }
"$PY" -I "$ROOT/tools/nx/make_kit.py" "$OUT" "$ROOT/build/kit" --console "$CONSOLE" ${FLAGS[@]+"${FLAGS[@]}"}
# the kit's runtime block (what every player's link takes) holds our copy of the driver's buffer code, not the archive's
[ "$CONSOLE" != switch1 ] || "$PY" -I "$ROOT/tests/nx/test_gl_driver_object.py" "$OUT/runtime-block/runtime.map"
