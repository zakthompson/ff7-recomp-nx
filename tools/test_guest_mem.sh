#!/usr/bin/env bash
# Builds and runs the guest-window selftest (pcrecomp patch 0023): base mode debug + release on the
# host, then the flat-memory variant in Docker (gcc:14). Output goes to build/gm.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
R="$ROOT/external/pcrecomp/runtime/recomp32"; O="$ROOT/build/gm"; mkdir -p "$O"
CC="${CC:-clang}"
SRC=("$R/guest_mem.c" "$R/guest_mem_posix.c" "$R/guest_mem_selftest.c")
"$CC" -O1 -g -Wall -I"$R" "${SRC[@]}" -o "$O/dbg" && "$O/dbg"
"$CC" -O1 -g -Wall -DNDEBUG -I"$R" "${SRC[@]}" -o "$O/rel" && "$O/rel"
if command -v docker >/dev/null; then
  docker run --rm -v "$R":/w -w /w gcc:14 sh -c \
    'gcc -O1 -g -Wall -DRECOMP_FLAT_MEMORY -I. guest_mem.c guest_mem_selftest.c -o /tmp/flat && /tmp/flat'
fi
