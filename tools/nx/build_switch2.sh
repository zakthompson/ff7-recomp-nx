#!/usr/bin/env bash
# Build ff7-recomp-nx for Switch 2 with devkitA64 + libounce (needs $DEVKITPRO, default /opt/devkitpro).
# usage: bash tools/nx/build_switch2.sh --core | --bringup | --game
#   --core      the engine core and the lifted game as static libraries (compile only, nothing linked)
#   --bringup   (later task) the bring-up NRO
#   --game      (later task) the game NRO
# Output goes to build/nx-<mode>.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
MODE=""
for a in "$@"; do
  case "$a" in
    --core) MODE=core ;;
    --bringup) MODE=bringup ;;
    --game) MODE=game ;;
    *) echo "usage: $0 --core | --bringup | --game" >&2; exit 64 ;;
  esac
done
[ -n "$MODE" ] || { echo "usage: $0 --core | --bringup | --game" >&2; exit 64; }
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
TC="$DEVKITPRO/libounce/cmake/Switch2.cmake"
[ -f "$TC" ] || { echo "error: $TC not found (install devkitPro with libounce; set DEVKITPRO)" >&2; exit 1; }
command -v cmake >/dev/null && command -v ninja >/dev/null || { echo "error: needs cmake and ninja" >&2; exit 1; }
case "$MODE" in
  core) ;;
  *) echo "error: --$MODE is not implemented yet" >&2; exit 2 ;;
esac
OUT="$ROOT/build/nx-$MODE"
cmake -S "$ROOT/src/nx" -B "$OUT" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release
# -k 0: report every failing file, not just the first.
cmake --build "$OUT" -- -k 0
echo "== nx-$MODE built: $OUT"
