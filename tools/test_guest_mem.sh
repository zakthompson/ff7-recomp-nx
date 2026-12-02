#!/usr/bin/env bash
# Builds and runs the guest-window selftest (pcrecomp patch nx-0001): base mode at -O1 and -O2, debug and
# NDEBUG, on the host; then the flat-memory variant (debug, NDEBUG, compile-only NDEBUG) in Docker gcc:14.
# Output goes to build/gm.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
R="$ROOT/external/pcrecomp/runtime/recomp32"; O="$ROOT/build/gm"; mkdir -p "$O"
CC="${CC:-clang}"
SRC=("$R/guest_mem.c" "$R/guest_mem_posix.c" "$R/guest_mem_selftest.c")
for opt in -O1 -O2; do
  for mode in debug ndebug; do
    d=(); [ "$mode" = ndebug ] && d=(-DNDEBUG)
    echo "== base $opt $mode"
    "$CC" "$opt" -g -Wall -Werror ${d[@]+"${d[@]}"} -I"$R" "${SRC[@]}" -o "$O/$mode$opt" && "$O/$mode$opt"
  done
done
echo "== flat compile-only NDEBUG (host)"
"$CC" -O2 -Wall -Werror -DNDEBUG -DRECOMP_FLAT_MEMORY -I"$R" -c "$R/guest_mem.c" -o "$O/flat_nd.o"
if command -v docker >/dev/null; then
  docker run --rm -v "$R":/w -w /w gcc:14 sh -c '
    set -e
    gcc -O2 -Wall -Werror -DNDEBUG -DRECOMP_FLAT_MEMORY -I. -c guest_mem.c -o /tmp/nd.o
    for d in "" -DNDEBUG; do for o in -O1 -O2; do
      gcc $o -g -Wall $d -DRECOMP_FLAT_MEMORY -I. guest_mem.c guest_mem_selftest.c -o /tmp/flat && /tmp/flat
    done; done'
fi
