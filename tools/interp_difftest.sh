#!/usr/bin/env bash
# Differential test of the x86 interpreter (src/interp) against the lift, on real ff7_en
# code, on this PC. usage: bash tools/interp_difftest.sh [runs] [states]
#
# Windows (Git Bash, LLVM clang): flat memory, the image at its own VAs.
# macOS/Linux: base mode, guest memory in the guest window (guest_mem.c). The harness runs
# once per base in FF7_DIFFTEST_BASES (hex host addresses, or "default" for wherever the OS
# puts the window). Default: "default 0x10080000000", or "$FF7_GUEST_BASE 0x10080000000" when
# FF7_GUEST_BASE is set -- 0x10080000000 is always in, as it has nonzero low 32 bits: a host
# pointer truncated to 32 bits cannot pass for the guest address there (a 4 GB-aligned base
# would hide that). Set FF7_DIFFTEST_BASES to run exactly the bases it lists.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/build/interp-test"
source "$(dirname "${BASH_SOURCE[0]}")/env.sh"
CC="$HOST_CC"
RUNS="${1:-6000}"
STATES="${2:-4}"
WIN=; case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) WIN=1 ;; esac
mkdir -p "$OUT"
if [ -n "$WIN" ]; then (cd "$ROOT" && py tools/interp_difftest.py "$(cygpath -m "$OUT")" "$RUNS")
else (cd "$ROOT" && "$PY" tools/interp_difftest.py "$OUT" "$RUNS"); fi
RT="$ROOT/external/pcrecomp/runtime/recomp32"
COMMON=(-O1 -w -fno-strict-aliasing -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -I"$RT" -I"$ROOT/tests/interp" -I"$ROOT/src/host" -I"$ROOT/src/interp")
if [ -n "$WIN" ]; then COMMON+=(-DRECOMP_FLAT_MEMORY); fi
cd "$OUT"
"$CC" "${COMMON[@]}" -c difftest_cases.c -o cases.o
"$CC" "${COMMON[@]}" -DX86_INTERP_TEST -c "$ROOT/src/interp/x86_interp.c" -o interp.o
"$CC" "${COMMON[@]}" -c "$ROOT/tests/interp/difftest_main.c" -o main.o
if [ -n "$WIN" ]; then
  "$CC" cases.o interp.o main.o -o difftest.exe -Wl,/FIXED:NO -Wl,/BASE:0x140000000
  ./difftest.exe image.bin "$STATES" 80
  exit
fi
"$CC" "${COMMON[@]}" -c "$RT/guest_mem.c" -o guest_mem.o
"$CC" "${COMMON[@]}" -c "$RT/guest_mem_posix.c" -o guest_mem_posix.o
"$CC" cases.o interp.o main.o guest_mem.o guest_mem_posix.o -o difftest
BASES="${FF7_DIFFTEST_BASES:-${FF7_GUEST_BASE:-default} 0x10080000000}"
[ "$BASES" = "0x10080000000 0x10080000000" ] && BASES=0x10080000000
bad=0
for base in $BASES; do
  echo "[interp_difftest] base $base"
  if [ "$base" = default ]; then env -u FF7_GUEST_BASE ./difftest image.bin "$STATES" 80 || bad=1
  else FF7_GUEST_BASE="$base" ./difftest image.bin "$STATES" 80 || bad=1; fi
done
if [ "$bad" = 0 ]; then echo "[interp_difftest] bases $BASES: 0 mismatches"
else echo "[interp_difftest] bases $BASES: FAIL (see above)"; fi
exit "$bad"
