#!/usr/bin/env bash
# Builds and runs pcrecomp's win32hle selftests (pcrecomp patch nx-0002: the runtime on the guest window).
#   base mode (no RECOMP_FLAT_MEMORY), on this host, at -O1 and -O2, with the window forced to
#   FF7_GUEST_BASE=0x10000000000 (1 TB: every guest address must go through G2H/H2G);
#   flat mode (-DRECOMP_FLAT_MEMORY) in Docker gcc:14, at -O1 and -O2, so flat keeps working.
# Fails if any selftest fails. Output goes to build/pcrecomp_selftests.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RT="$ROOT/external/pcrecomp/runtime"; O="$ROOT/build/pcrecomp_selftests"; mkdir -p "$O"
CC="${CC:-clang}"
TESTS=(host_selftest pe_loader_selftest win32hle_selftest kernel32_ext_selftest pump_selftest)
# The headless runtime; every selftest links all of it (each one defines its dispatch table).
LIB=(win32hle/host_lite.c win32hle/host.c win32hle/pe_loader.c win32hle/guest_alloc.c
     win32hle/kernel32.c win32hle/kernel32_ext.c win32hle/kernel32_crt.c win32hle/gdi32.c
     win32hle/user32.c recomp32/guest_mem.c recomp32/guest_mem_posix.c)
CFLAGS=(-g -Wall -Werror -Wno-unused-function -Wno-unused-but-set-variable -fno-strict-aliasing
        -Irecomp32 -Iwin32hle)
fails=0

for opt in -O1 -O2; do
  for t in "${TESTS[@]}"; do
    echo "== base $opt $t"
    (cd "$RT" && "$CC" "$opt" "${CFLAGS[@]}" "${LIB[@]}" "win32hle/$t.c" -lpthread -lm -o "$O/base$opt-$t") \
      || { echo "BUILD FAILED: base $opt $t"; fails=$((fails + 1)); continue; }
    FF7_GUEST_BASE=0x10000000000 "$O/base$opt-$t" || { echo "FAILED: base $opt $t (exit $?)"; fails=$((fails + 1)); }
  done
done

if command -v docker >/dev/null; then
  docker run --rm -v "$RT":/rt:ro -w /rt gcc:14 bash -c '
    fails=0
    for opt in -O1 -O2; do for t in '"${TESTS[*]}"'; do
      echo "== flat $opt $t (docker gcc:14)"
      gcc $opt '"${CFLAGS[*]}"' -fPIE -pie -DRECOMP_FLAT_MEMORY '"${LIB[*]}"' win32hle/$t.c -lpthread -lm -o /tmp/$t \
        || { echo "BUILD FAILED: flat $opt $t"; fails=$((fails + 1)); continue; }
      /tmp/$t || { echo "FAILED: flat $opt $t (exit $?)"; fails=$((fails + 1)); }
    done; done
    exit $fails' || fails=$((fails + $?))
else
  echo "FAILED: docker not found; the flat-memory selftests did not run"; fails=$((fails + 1))
fi

if [ "$fails" -ne 0 ]; then echo "pcrecomp selftests: $fails failure(s)"; exit 1; fi
echo "pcrecomp selftests: all passed (base on $(uname -m) at FF7_GUEST_BASE=0x10000000000, flat in docker gcc:14)"
