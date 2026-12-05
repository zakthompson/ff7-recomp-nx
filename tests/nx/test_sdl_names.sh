#!/usr/bin/env bash
# M4b-R3's check: libffnx.a defines no SDL_* symbol, so in the game NRO the real SDL3 (borealis', launcher mode) is the
# only one. FFNx's SDL calls and the "no device" stubs of src/ffnx_port/input_android.cpp are renamed to ffnx_SDL_* by
# compile definitions on the ffnx target (cmake/ffnx.cmake); the stubs must still be there under the new names.
# usage: bash tests/nx/test_sdl_names.sh [--nx] [libffnx.a]
#   default  build/headless-mac-ffnx/libffnx.a (tools/build_headless_mac.sh --ffnx), the Mac's nm; Mach-O's leading _
#            is stripped from each name before matching
#   --nx     build/nx-game/libffnx.a (tools/nx/build_switch2.sh --game), devkitA64's nm
# exit 0 = no SDL_* defined and every renamed stub present
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
NX=0
LIB=""
for a in "$@"; do
  case "$a" in
    --nx) NX=1 ;;
    -*) echo "usage: $0 [--nx] [libffnx.a]" >&2; exit 64 ;;
    *) LIB="$a" ;;
  esac
done
if [ "$NX" = 1 ]; then
  NM="${DEVKITPRO:-/opt/devkitpro}/devkitA64/bin/aarch64-none-elf-nm"
  LIB="${LIB:-$ROOT/build/nx-game/libffnx.a}"
  strip_us() { cat; }
else
  NM=nm
  LIB="${LIB:-$ROOT/build/headless-mac-ffnx/libffnx.a}"
  strip_us() { sed 's/^_//'; }
fi
[ -f "$LIB" ] || { echo "test_sdl_names: $LIB is missing (build it first)" >&2; exit 2; }

# defined symbol names, one per line (archive member headers and blank lines dropped)
names="$("$NM" --defined-only "$LIB" 2>/dev/null | awk 'NF >= 3 { print $3 }' | strip_us | sort -u)"
[ -n "$names" ] || { echo "test_sdl_names: $NM printed no defined symbol for $LIB" >&2; exit 2; }

fails=0
sdl="$(grep -E '^SDL_' <<<"$names" || true)"
if [ -z "$sdl" ]; then echo "PASS  no SDL_* symbol defined in $(basename "$LIB")"
else echo "FAIL  SDL_* symbols defined in $LIB (each needs NAME=ffnx_NAME in cmake/ffnx.cmake):"; sed 's/^/        /' <<<"$sdl"; fails=1; fi

# the 13 stubs input_android.cpp defines, under their new names
for f in SetHint InitSubSystem QuitSubSystem AddGamepadMappingsFromFile PollEvent OpenGamepad CloseGamepad \
         GetGamepadName GetGamepadType GetGamepadButton GetGamepadProperties GetBooleanProperty RumbleGamepad; do
  grep -qx "ffnx_SDL_$f" <<<"$names" || { echo "FAIL  ffnx_SDL_$f is not defined (the stub was lost or not renamed)"; fails=1; }
done
[ "$fails" = 0 ] && echo "PASS  the 13 stubs are defined as ffnx_SDL_*"

if [ "$fails" = 0 ]; then echo "test_sdl_names: all passed"; exit 0; fi
echo "test_sdl_names: failed"; exit 1
