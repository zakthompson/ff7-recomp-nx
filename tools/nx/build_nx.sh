#!/usr/bin/env bash
# Build ff7-recomp-nx for a Nintendo Switch console with devkitA64 (needs $DEVKITPRO, default /opt/devkitpro):
#   --console switch2  libounce ($DEVKITPRO/libounce/cmake/Switch2.cmake: __SWITCH2__, -mcpu=cortex-a78c+crypto),
#                      output in build/nx-<mode>; tools/nx/build_switch2.sh runs this
#   --console switch1  libnx ($DEVKITPRO/cmake/Switch.cmake: no __SWITCH2__, -march=armv8-a+crc+crypto
#                      -mtune=cortex-a57), -DFF7_BGFX_RENDERERS=nx-gles (bgfx OpenGL ES on switch-mesa), output in
#                      build/nx1-<mode>; tools/nx/build_switch1.sh runs this
# src/nx/CMakeLists.txt derives FF7NX_CONSOLE (switch1|switch2) from the toolchain's NX_ROOT. Every mode builds for both.
# usage: bash tools/nx/build_nx.sh --console switch1|switch2 --core | --bringup | --game [--out DIR]
#   --core      the engine core and the lifted game as static libraries (compile only, nothing linked)
#   --bringup   the bring-up NRO (tests/nx/bringup: nx_startup, the guest window, cores, audren, bgfx Vulkan on
#               OunceVK (switch2) or OpenGL ES on switch-mesa (switch1), pad, display and focus checks, and M4a's
#               HTTPS check, -DFF7NX_TLS=libnx: the Switch 1 portlibs' curl over the system's ssl service, the route
#               Q-M4a-2 chose): build/nx-bringup/ff7nx-bringup.nro (switch1: build/nx1-bringup), and its ELF
#               ff7nx-bringup.elf next to it
#   --game      the game NRO (the lift, the engine core, FFNx, bgfx Vulkan on OunceVK (switch2) or OpenGL ES on
#               switch-mesa (switch1), FFmpeg from build/ffmpeg-<console> when tools/build_ffmpeg_nx.sh made it, src/nx's
#               main): build/nx-game/ff7-recomp-nx.nro (switch1: build/nx1-game), its ELF ff7-recomp-nx.elf and link map
#               ff7-recomp-nx.map next to it;
#               prints the ELF's .text and .bss, the NRO's size and the link time. Icon: docs/images/icon.svg
#               (tools/make_icon.py's picture) as a 256x256 JPEG made by macOS sips; elsewhere libounce's default.
#               The launcher (M4b-R2): FF7NX_LAUNCHER=brls (default on both consoles: borealis, its romfs in
#               build/nx-game/romfs, printed, its XML names checked by tests/nx/test_launcher_xml.sh; on switch1 it
#               draws through deko3d with no SDL3, S1b D1, and the romfs holds deko3d's shaders/*.dksh;
#               tests/nx/test_launcher_video.sh checks the ELF and romfs for the console) or FF7NX_LAUNCHER=stub (M4a's
#               console screen, no romfs, a control on both consoles), given on every configure. The game ELF's static
#               initialisers are checked to start no thread (tests/nx/test_static_init_threads.py), and its __wrap_ symbols to be nx_exit.c's
#               six only (tests/nx/test_exit_path_guard.py: nothing after the atexit handlers, M4b fix round 5), and
#               libffnx.a to define and reference no SDL_* symbol (tests/nx/test_sdl_names.sh --nx, M4b-R3); with brls,
#               no launcher object shows a library applet but FF7NX_L_KBD=system's branch
#               (tests/nx/test_launcher_no_libapplet.py, M4b Task 2 round 7).
# Every Switch 1 ELF (the bring-up, the game with either launcher) is scanned for ARMv8.1+ instructions, which the A57
# lacks: tools/nx/a57_scan.py (S1b P2) must print 0.
# Output goes to build/nx-<mode> (switch2) or build/nx1-<mode> (switch1), or to --out DIR (a console check's own
# folder, beside a card another check still uses; keep one DIR per purpose: a new one rebuilds everything).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
. "$ROOT/tools/caps.sh"   # FF7NX_JOBS -> CMAKE_BUILD_PARALLEL_LEVEL, background QoS
usage() {
  echo "usage: $0 --console switch1|switch2 --core | --bringup | --game [--out DIR]" >&2
  echo "       (tools/nx/build_switch1.sh and build_switch2.sh take --core | --bringup | --game [--out DIR])" >&2
  exit 64
}
# CONSOLE, not FF7NX_CONSOLE: in the shell that name is the console's FTP address (tools/env.sh)
MODE=""
CONSOLE=""
OUT_ARG=""
while [ $# -gt 0 ]; do
  case "$1" in
    --out)
      [ $# -ge 2 ] && [ -n "$2" ] || usage
      OUT_ARG="$2"
      shift ;;
    --console)
      [ $# -ge 2 ] || usage
      case "$2" in switch1|switch2) CONSOLE="$2" ;; *) echo "error: --console takes switch1 or switch2, not '$2'" >&2; exit 64 ;; esac
      shift ;;
    --core) MODE=core ;;
    --bringup) MODE=bringup ;;
    --game) MODE=game ;;
    *) usage ;;
  esac
  shift
done
[ -n "$MODE" ] && [ -n "$CONSOLE" ] || usage
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
if [ "$CONSOLE" = switch2 ]; then
  TC="$DEVKITPRO/libounce/cmake/Switch2.cmake"
  [ -f "$TC" ] || { echo "error: $TC not found (install devkitPro with libounce; set DEVKITPRO)" >&2; exit 1; }
  NAME="nx-$MODE"
  RENDERERS=nx
  SYSLIB=libounce
else
  TC="$DEVKITPRO/cmake/Switch.cmake"
  [ -f "$TC" ] || { echo "error: $TC not found (install devkitPro with libnx: dkp-pacman -S switch-dev; set DEVKITPRO)" >&2; exit 1; }
  NAME="nx1-$MODE"
  RENDERERS=nx-gles   # cmake/bgfx.cmake: OpenGL ES 3.1 on switch-mesa
  SYSLIB=libnx
fi
command -v cmake >/dev/null && command -v ninja >/dev/null || { echo "error: needs cmake and ninja" >&2; exit 1; }
OUT="$ROOT/build/$NAME"
if [ -n "$OUT_ARG" ]; then
  case "$OUT_ARG" in /*) OUT="$OUT_ARG" ;; *) OUT="$ROOT/$OUT_ARG" ;; esac
  NAME="$(basename "$OUT")"
fi
# S1b P2: every Switch 1 ELF is scanned for ARMv8.1+ instructions (the A57 has none of them); prints the count
a57_scan() {
  local n
  n="$(python3 -I "$ROOT/tools/nx/a57_scan.py" "$1")" \
    || { echo "== $NAME: FAILED: the A57 scan of $1: ${n:-no count} ARMv8.1+ instruction(s), or it could not run (above)" >&2; exit 1; }
  echo "== $NAME: A57 scan of $(basename "$1"): $n ARMv8.1+ instructions"
}
case "$MODE" in
  core)
    # FF7NX_HOST_HEAP_MB is given on every configure (0 = the console's default), so a stale cached value cannot survive.
    # FF7_AUDIO_OUT given each time: a build directory configured before audren existed keeps a cached null
    cmake -S "$ROOT/src/nx" -B "$OUT" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release -DFF7_AUDIO_OUT=audren \
      -DFF7NX_HOST_HEAP_MB="${FF7NX_HOST_HEAP_MB:-0}"
    # -k 0: report every failing file, not just the first.
    cmake --build "$OUT" -- -k 0
    echo "== $NAME built: $OUT" ;;
  bringup)
    cmake -S "$ROOT/src/nx" -B "$OUT" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release \
      -DFF7NX_BRINGUP=ON -DFF7_BGFX_RENDERERS=$RENDERERS -DFF7_AUDIO_OUT=audren -DFF7NX_TLS=libnx \
      -DFF7NX_HOST_HEAP_MB="${FF7NX_HOST_HEAP_MB:-0}"
    # only the NRO and what it links (not the lifted game)
    cmake --build "$OUT" --target ff7nx-bringup_nro -- -k 0
    NRO="$OUT/ff7nx-bringup.nro"
    [ -f "$NRO" ] || { echo "error: $NRO was not made" >&2; exit 1; }
    [ "$CONSOLE" = switch1 ] && a57_scan "$OUT/ff7nx-bringup.elf"
    echo "== $NAME built: $NRO ($(wc -c <"$NRO" | tr -d ' ') bytes)" ;;
  game)
    mkdir -p "$OUT"
    ICON=""
    if command -v sips >/dev/null && [ -f "$ROOT/docs/images/icon.svg" ]; then
      if sips -s format jpeg -z 256 256 "$ROOT/docs/images/icon.svg" --out "$OUT/icon.jpg" >/dev/null 2>&1; then
        ICON="$OUT/icon.jpg"
      else
        echo "warning: sips could not make the icon from docs/images/icon.svg: $SYSLIB's default icon" >&2
      fi
    else
      echo "note: no sips (macOS) or no docs/images/icon.svg: $SYSLIB's default icon" >&2
    fi
    LAUNCHER="${FF7NX_LAUNCHER:-brls}"
    case "$LAUNCHER" in brls|stub) ;; *) echo "error: FF7NX_LAUNCHER must be brls or stub, not '$LAUNCHER'" >&2; exit 64 ;; esac
    cmake -S "$ROOT/src/nx" -B "$OUT" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release \
      -DFF7NX_GAME=ON -DFF7_BGFX_RENDERERS=$RENDERERS -DFF7_AUDIO_OUT=audren -DFF7NX_ICON="$ICON" -DFF7NX_LAUNCHER="$LAUNCHER" \
      -DFF7NX_HOST_HEAP_MB="${FF7NX_HOST_HEAP_MB:-0}"
    # the launcher's targets per console: borealis on deko3d (switch1) or on Vulkan with SDL3 (switch2). The kit's list
    # is in tools/nx/build_kit.sh: a change to one list changes the other (S1b P21: two lists, older than S1b)
    UI=()
    if [ "$LAUNCHER" = brls ]; then
      if [ "$CONSOLE" = switch1 ]; then UI=(borealis ff7_launcher_ui); else UI=(borealis SDL3-static ff7_launcher_ui); fi
    fi
    # the libraries the ELF links first (-k 0: every failing file), then the link alone, timed
    cmake --build "$OUT" --target ff7_core ffnx nx_game_platform nx_platform nx_entry nx_game_main bgfx ${UI[@]+"${UI[@]}"} -- -k 0 \
      || { echo "error: the game build failed" >&2; exit 1; }
    ELF="$OUT/ff7-recomp-nx.elf"
    NRO="$OUT/ff7-recomp-nx.nro"
    t0=$(date +%s)
    cmake --build "$OUT" --target ff7-recomp-nx || { echo "error: the game link failed" >&2; exit 1; }
    t1=$(date +%s)
    [ -f "$ELF" ] || { echo "error: $ELF was not made" >&2; exit 1; }
    cmake --build "$OUT" --target ff7-recomp-nx_nro || { echo "error: elf2nro failed" >&2; exit 1; }
    [ -f "$NRO" ] || { echo "error: $NRO was not made" >&2; exit 1; }
    SIZE="$DEVKITPRO/devkitA64/bin/aarch64-none-elf-size"
    sec() { "$SIZE" -A "$ELF" | awk -v s="$1" '$1 == s { printf "%d", $2 }'; }
    text=$(sec .text); bss=$(sec .bss); nro=$(wc -c <"$NRO" | tr -d ' ')
    mb() { awk -v b="$1" 'BEGIN { printf "%.1f MB", b / 1048576 }'; }
    echo "== $NAME: .text $text bytes ($(mb "$text")), .bss $bss bytes ($(mb "$bss"))"
    echo "== $NAME: link step $((t1 - t0)) s (the ELF is relinked only when something changed)"
    # no static initialiser may start a thread: it runs before main in game mode too, where nothing stops it (Q-M4b-3
    # try 2b: borealis' global thread pool; patches/borealis/nx-0001)
    python3 -I "$ROOT/tests/nx/test_static_init_threads.py" "$ELF" | sed "s/^/== $NAME: /" \
      || { echo "== $NAME: FAILED: a static initialiser starts a thread before main" >&2; exit 1; }
    # nothing after the atexit handlers: no --wrap beyond nx_exit.c's six (M4b fix round 5, after Q-M4b-3 try 4)
    python3 -I "$ROOT/tests/nx/test_exit_path_guard.py" "$ELF" | sed "s/^/== $NAME: /" \
      || { echo "== $NAME: FAILED: a --wrap of a libnx start-up or exit call is linked in" >&2; exit 1; }
    # M4b-R3 (final review M3): FFNx's SDL names are renamed (ffnx_SDL_*): libffnx.a defines no SDL_* symbol and calls
    # none, so game mode never reaches borealis' SDL3, which only launcher mode starts
    bash "$ROOT/tests/nx/test_sdl_names.sh" --nx "$OUT/libffnx.a" | sed "s/^/== $NAME: /" \
      || { echo "== $NAME: FAILED: libffnx.a defines or references an SDL_* symbol" >&2; exit 1; }
    [ "$CONSOLE" = switch1 ] && a57_scan "$ELF"
    # Switch 1: the OpenGL driver's buffer code in the ELF is ours (nx_drm_nouveau), not the archive's nouveau.o
    if [ "$CONSOLE" = switch1 ]; then
      python3 -I "$ROOT/tests/nx/test_gl_driver_object.py" "$OUT/ff7-recomp-nx.map" | sed "s/^/== $NAME: /" \
        || { echo "== $NAME: FAILED: the OpenGL driver's buffer code is not ours alone" >&2; exit 1; }
    fi
    if [ "$LAUNCHER" = brls ]; then
      echo "== $NAME: launcher brls, romfs $OUT/romfs ($(find "$OUT/romfs" -type f | wc -l | tr -d ' ') files)"
      # every XML the launcher loads, at the path borealis reads (romfs:/xml/<name>; Q-M4b-3 try 1)
      bash "$ROOT/tests/nx/test_launcher_xml.sh" "$OUT/romfs" | sed "s/^/== $NAME: romfs XML: /" \
        || { echo "== $NAME: FAILED: an XML the launcher loads is not in the romfs" >&2; exit 1; }
      # no library applet from the launcher's objects but the FF7NX_L_KBD=system branch, and the applet pump before
      # exit() in nx_launcher_brls.o only, unreached from the exit path (M4b Task 2 round 7, Q-M4b-3)
      python3 -I "$ROOT/tests/nx/test_launcher_no_libapplet.py" "$ELF" "$OUT/ff7-recomp-nx.map" | sed "s/^/== $NAME: /" \
        || { echo "== $NAME: FAILED: the launcher calls a library applet outside FF7NX_L_KBD=system" >&2; exit 1; }
      # the console's video stack (S1b Task 3): deko3d and its romfs shaders, no SDL3 (switch1); SDL3, no deko3d (switch2)
      bash "$ROOT/tests/nx/test_launcher_video.sh" "$ELF" "$OUT/romfs" "$CONSOLE" | sed "s/^/== $NAME: /" \
        || { echo "== $NAME: FAILED: the launcher's video stack is not the console's" >&2; exit 1; }
    else
      echo "== $NAME: launcher stub (no romfs)"
    fi
    echo "== $NAME built: $NRO ($nro bytes, $(mb "$nro"))" ;;
esac
