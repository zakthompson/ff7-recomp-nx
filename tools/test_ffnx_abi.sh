#!/usr/bin/env bash
# Builds and runs tests/ffnx_port/test_guest_abi.cpp, test_guest_static.cpp and test_movies_stub.cpp on the host (base mode, no
# RECOMP_FLAT_MEMORY, C++17) at each of the three guest bases tools/run_headless_mac.sh --all-bases uses
# (FF7_GUEST_BASE). They link src/ffnx_bridge/guest_abi.h, src/ffnx_port/ffnx_guest_static.cpp and the
# pcrecomp guest_mem sources, with the stubs in tests/ffnx_port/abi_stubs.h. Output goes to build/ffnx_abi.
# usage: bash tools/test_ffnx_abi.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
O="$ROOT/build/ffnx_abi"; mkdir -p "$O"
CXX="${CXX:-clang++}"; CC="${CC:-clang}"
R="$ROOT/external/pcrecomp/runtime/recomp32"; RW="$ROOT/external/pcrecomp/runtime/win32hle"
INC=(-I"$ROOT/src/ffnx_bridge" -I"$ROOT/tests/ffnx_port" -I"$R" -I"$RW" -I"$ROOT/src/hle")
for f in guest_mem guest_mem_posix guest_mem_pick; do
  "$CC" -O1 -g -Wall -Werror -I"$R" -c "$R/$f.c" -o "$O/$f.o"
done
GM=("$O/guest_mem.o" "$O/guest_mem_posix.o" "$O/guest_mem_pick.o")
"$CXX" -std=c++17 -O1 -g -Wall -Werror "${INC[@]}" "$ROOT/tests/ffnx_port/test_guest_abi.cpp" "${GM[@]}" -o "$O/test_guest_abi"
"$CXX" -std=c++17 -O1 -g -Wall -Werror "${INC[@]}" -c "$ROOT/src/ffnx_port/ffnx_guest_static.cpp" -o "$O/ffnx_guest_static.o"
"$CXX" -std=c++17 -O1 -g -Wall -Werror "${INC[@]}" "$ROOT/tests/ffnx_port/test_guest_static.cpp" "$O/ffnx_guest_static.o" "${GM[@]}" -o "$O/test_guest_static"
# test_movies_stub.cpp: the no-FFmpeg movie frame clock (header only, no guest memory)
"$CXX" -std=c++17 -O1 -g -Wall -Werror "${INC[@]}" -I"$ROOT/src/ffnx_port" "$ROOT/tests/ffnx_port/test_movies_stub.cpp" -o "$O/test_movies_stub"
"$O/test_movies_stub"
for base in 0x10000000000 0x18000000000 0x10080000000; do
  echo "== FF7_GUEST_BASE=$base"
  FF7_GUEST_BASE=$base "$O/test_guest_abi"
  FF7_GUEST_BASE=$base "$O/test_guest_static"
done
echo "test_ffnx_abi: ok"
