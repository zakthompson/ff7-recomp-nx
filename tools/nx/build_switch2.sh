#!/usr/bin/env bash
# Build ff7-recomp-nx for Switch 2 with devkitA64 + libounce (needs $DEVKITPRO, default /opt/devkitpro).
# usage: bash tools/nx/build_switch2.sh --core | --bringup | --bringup-tls2 | --game
#   --core      the engine core and the lifted game as static libraries (compile only, nothing linked)
#   --bringup   the bring-up NRO (tests/nx/bringup: nx_startup, the guest window, cores, audren, bgfx Vulkan on
#               OunceVK, pad, display and focus checks, and M4a's TLS spike by route 1, -DFF7NX_TLS=libnx: the Switch 1
#               portlibs' curl over the system's ssl service): build/nx-bringup/ff7nx-bringup.nro, and its ELF
#               ff7nx-bringup.elf next to it
#   --bringup-tls2  the same NRO with the TLS spike by route 2 (-DFF7NX_TLS=mbedtls: curl 8.14.1 + mbedTLS and a romfs
#               CA bundle, from tools/build_curl_switch2.sh, which runs first when build/curl-switch2 is missing):
#               build/nx-bringup-tls2/ff7nx-bringup-tls2.nro and ff7nx-bringup.elf. PROVISIONAL until Q-M4a-2.
#   --game      the game NRO (the lift, the engine core, FFNx, bgfx Vulkan on OunceVK, src/nx's main):
#               build/nx-game/ff7-recomp-nx.nro, its ELF ff7-recomp-nx.elf and link map ff7-recomp-nx.map next to it;
#               prints the ELF's .text and .bss, the NRO's size and the link time. Icon: docs/images/icon.svg
#               (tools/make_icon.py's picture) as a 256x256 JPEG made by macOS sips; elsewhere libounce's default.
# Output goes to build/nx-<mode>.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
. "$ROOT/tools/caps.sh"   # FF7NX_JOBS -> CMAKE_BUILD_PARALLEL_LEVEL, background QoS
MODE=""
for a in "$@"; do
  case "$a" in
    --core) MODE=core ;;
    --bringup) MODE=bringup ;;
    --bringup-tls2) MODE=bringup-tls2 ;;
    --game) MODE=game ;;
    *) echo "usage: $0 --core | --bringup | --bringup-tls2 | --game" >&2; exit 64 ;;
  esac
done
[ -n "$MODE" ] || { echo "usage: $0 --core | --bringup | --bringup-tls2 | --game" >&2; exit 64; }
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
TC="$DEVKITPRO/libounce/cmake/Switch2.cmake"
[ -f "$TC" ] || { echo "error: $TC not found (install devkitPro with libounce; set DEVKITPRO)" >&2; exit 1; }
command -v cmake >/dev/null && command -v ninja >/dev/null || { echo "error: needs cmake and ninja" >&2; exit 1; }
OUT="$ROOT/build/nx-$MODE"
case "$MODE" in
  core)
    # FF7_AUDIO_OUT given each time: a build directory configured before audren existed keeps a cached null
    cmake -S "$ROOT/src/nx" -B "$OUT" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release -DFF7_AUDIO_OUT=audren
    # -k 0: report every failing file, not just the first.
    cmake --build "$OUT" -- -k 0
    echo "== nx-$MODE built: $OUT" ;;
  bringup|bringup-tls2)
    TLS=libnx; NRO="$OUT/ff7nx-bringup.nro"
    if [ "$MODE" = bringup-tls2 ]; then
      TLS=mbedtls; NRO="$OUT/ff7nx-bringup-tls2.nro"
      C2="$ROOT/build/curl-switch2"
      if [ ! -f "$C2/lib/libcurl.a" ] || [ ! -f "$C2/romfs/cacert.pem" ]; then
        echo "== $C2 is missing: tools/build_curl_switch2.sh first"
        bash "$ROOT/tools/build_curl_switch2.sh"
      fi
    fi
    echo "== nx-$MODE: TLS spike route FF7NX_TLS=$TLS"
    cmake -S "$ROOT/src/nx" -B "$OUT" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release \
      -DFF7NX_BRINGUP=ON -DFF7_BGFX_RENDERERS=nx -DFF7_AUDIO_OUT=audren -DFF7NX_TLS="$TLS"
    # only the NRO and what it links (not the lifted game)
    cmake --build "$OUT" --target ff7nx-bringup_nro -- -k 0
    [ -f "$NRO" ] || { echo "error: $NRO was not made" >&2; exit 1; }
    echo "== nx-$MODE built: $NRO ($(wc -c <"$NRO" | tr -d ' ') bytes)" ;;
  game)
    mkdir -p "$OUT"
    ICON=""
    if command -v sips >/dev/null && [ -f "$ROOT/docs/images/icon.svg" ]; then
      if sips -s format jpeg -z 256 256 "$ROOT/docs/images/icon.svg" --out "$OUT/icon.jpg" >/dev/null 2>&1; then
        ICON="$OUT/icon.jpg"
      else
        echo "warning: sips could not make the icon from docs/images/icon.svg: libounce's default icon" >&2
      fi
    else
      echo "note: no sips (macOS) or no docs/images/icon.svg: libounce's default icon" >&2
    fi
    cmake -S "$ROOT/src/nx" -B "$OUT" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release \
      -DFF7NX_GAME=ON -DFF7_BGFX_RENDERERS=nx -DFF7_AUDIO_OUT=audren -DFF7NX_ICON="$ICON"
    # the libraries the ELF links first (-k 0: every failing file), then the link alone, timed
    cmake --build "$OUT" --target ff7_core ffnx nx_game_platform nx_platform nx_entry nx_game_main bgfx -- -k 0 \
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
    echo "== nx-$MODE: .text $text bytes ($(mb "$text")), .bss $bss bytes ($(mb "$bss"))"
    echo "== nx-$MODE: link step $((t1 - t0)) s (the ELF is relinked only when something changed)"
    echo "== nx-$MODE built: $NRO ($nro bytes, $(mb "$nro"))" ;;
esac
