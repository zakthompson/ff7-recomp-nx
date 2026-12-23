#!/usr/bin/env bash
# Builds and runs the guest-window selftest (pcrecomp patch nx-0001): base mode at -O1 and -O2, debug and
# NDEBUG, on the host; then the flat-memory variant (debug, NDEBUG, compile-only NDEBUG) in Docker gcc:14.
# Output goes to build/gm.
# usage: bash tools/test_guest_mem.sh [--no-docker]
#   --no-docker  skip the Docker flat runs (logged). Without it, a missing Docker is a failure.
set -euo pipefail
NO_DOCKER=0
for a in "$@"; do
  case "$a" in
    --no-docker) NO_DOCKER=1 ;;
    *) echo "usage: $0 [--no-docker]" >&2; exit 64 ;;
  esac
done
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
R="$ROOT/external/pcrecomp/runtime/recomp32"; O="$ROOT/build/gm"; mkdir -p "$O"
CC="${CC:-clang}"
SRC=("$R/guest_mem.c" "$R/guest_mem_posix.c" "$R/guest_mem_selftest.c")
for opt in -O1 -O2; do
  for mode in debug ndebug; do
    d=(); [ "$mode" = ndebug ] && d=(-DNDEBUG)
    echo "== base $opt $mode"
    "$CC" "$opt" -g -Wall -Werror ${d[@]+"${d[@]}"} -I"$R" "${SRC[@]}" -o "$O/$mode$opt"
    "$O/$mode$opt"
  done
done
echo "== gm_pick_base, gm_pick_stack_window, gm_pick_heap_window (pure address pickers, host)"
"$CC" -O1 -g -Wall -Werror -I"$R" -I"$ROOT/src/host" -I"$ROOT/src/hle" -I"$ROOT/external/pcrecomp/runtime/win32hle" "$ROOT/tests/nx/test_guest_mem_pick.c" "$R/guest_mem_pick.c" -o "$O/pick"
"$O/pick"
echo "== guest_mem over a backend that grants less, with no guard and a host hole (the heap-backed window's shape, host)"
"$CC" -O1 -g -Wall -Werror -I"$R" "$ROOT/tests/nx/test_guest_mem_granted.c" "$R/guest_mem.c" -o "$O/granted"
"$O/granted"
echo "== ff7_layout_pick (pure guest layout around occupied ranges, host)"
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/host" -I"$ROOT/src/hle" -I"$ROOT/external/pcrecomp/runtime/win32hle" -I"$R" \
  "$ROOT/tests/nx/test_ff7_layout.c" -o "$O/layout"
"$O/layout"
# ff7_virtual / guest_alloc / guest_mem_init behaviours (base memory, host): idempotent init, the arena bound,
# reserve-only VirtualAlloc.
RW="$ROOT/external/pcrecomp/runtime/win32hle"
for mode in debug ndebug; do
  d=(); [ "$mode" = ndebug ] && d=(-DNDEBUG)
  echo "== guest_virtual $mode"
  "$CC" -O1 -g -Wall -Werror ${d[@]+"${d[@]}"} -I"$R" -I"$RW" -I"$ROOT/src/hle" "$ROOT/tests/nx/test_guest_virtual.c" \
    "$ROOT/src/hle/ff7_virtual.c" "$RW/guest_alloc.c" "$R/guest_mem.c" "$R/guest_mem_posix.c" "$R/guest_mem_pick.c" -o "$O/virtual_$mode"
  "$O/virtual_$mode"
done
echo "== guest_alloc_hold, ff7_virtual_hold (the host's ranges inside the game's memory, against plain models, host)"
"$CC" -O1 -g -Wall -Werror -fsanitize=address,undefined -I"$R" -I"$RW" -I"$ROOT/src/hle" "$ROOT/tests/nx/test_guest_hold.c" -o "$O/hold"
"$O/hold"
echo "== flat compile-only NDEBUG (host)"
"$CC" -O2 -Wall -Werror -DNDEBUG -DRECOMP_FLAT_MEMORY -I"$R" -c "$R/guest_mem.c" -o "$O/flat_nd.o"
if [ "$NO_DOCKER" = 1 ]; then
  echo "== SKIPPED: flat runs in Docker gcc:14 (--no-docker)"
elif ! command -v docker >/dev/null; then
  echo "FAILED: docker not found; the flat-memory runs did not run (--no-docker skips them)" >&2
  exit 1
else
  docker run --rm -v "$R":/w -w /w gcc:14 sh -c '
    set -e
    gcc -O2 -Wall -Werror -DNDEBUG -DRECOMP_FLAT_MEMORY -I. -c guest_mem.c -o /tmp/nd.o
    for d in "" -DNDEBUG; do for o in -O1 -O2; do
      gcc $o -g -Wall $d -DRECOMP_FLAT_MEMORY -I. guest_mem.c guest_mem_posix.c guest_mem_selftest.c -o /tmp/flat && /tmp/flat
    done; done'
fi
