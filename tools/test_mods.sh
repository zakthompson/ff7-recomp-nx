#!/usr/bin/env bash
# Build and run the mod overlay tests on the PC (LLVM clang for Windows; system clang on macOS /
# Linux): generated test mods (tests/mods/make_test_mods.py) through src/mods.
# usage: bash tools/test_mods.sh
#   FF7_FLAT_MEMORY=ON|OFF  guest memory model of src/mods (guest_mem.h). Default: OFF (base, the
#                           guest window; links guest_mem.c) where POSIX mmap exists, ON on Windows.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/build/mods-test"
source "$(dirname "${BASH_SOURCE[0]}")/env.sh"
CC="$HOST_CC"
CXX="$HOST_CXX"
RT="$ROOT/external/pcrecomp/runtime/recomp32"
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) FLAT_DEFAULT=ON ;; *) FLAT_DEFAULT=OFF ;; esac
FLAT="${FF7_FLAT_MEMORY:-$FLAT_DEFAULT}"
MEMDEFS=(); MEMSRC=()
if [ "$FLAT" = ON ]; then MEMDEFS=(-DRECOMP_FLAT_MEMORY); else MEMSRC=("$RT/guest_mem.c" "$RT/guest_mem_posix.c"); fi
echo "[test_mods] guest memory: $([ "$FLAT" = ON ] && echo flat || echo base)"
rm -rf "$OUT"; mkdir -p "$OUT"
"${PY:-py}" -I "$ROOT/tests/mods/make_test_mods.py" "$OUT/data"
cd "$OUT"
"$CC" -c -O1 ${MEMDEFS[@]+"${MEMDEFS[@]}"} -I"$ROOT/src/mods" -I"$RT" -I"$ROOT/external/deps/lzma" "$ROOT/src/mods/lzs.c" "$ROOT/src/host/ff7_trail.c" "$ROOT/external/deps/lzma/LzmaDec.c" \
  "$ROOT/src/hle/ff7_path_index.c" ${MEMSRC[@]+"${MEMSRC[@]}"}
"$CXX" -std=c++20 -O1 -D_CRT_SECURE_NO_WARNINGS ${MEMDEFS[@]+"${MEMDEFS[@]}"} -I"$ROOT/src/mods" -I"$RT" -I"$ROOT/external/deps/lzma" -I"$ROOT/external/deps/pugixml/src" \
  "$ROOT/tests/mods/test_mods.cpp" "$ROOT/src/mods/iro.cpp" "$ROOT/src/mods/iro_device.cpp" "$ROOT/src/mods/modinfo.cpp" "$ROOT/src/mods/mods.cpp" "$ROOT/src/mods/runtimevar.cpp" \
  "$ROOT/src/mods/hext.cpp" \
  "$ROOT/external/deps/pugixml/src/pugixml.cpp" *.o -o test_mods.exe
./test_mods.exe data 2>/dev/null
if [ "$FLAT_DEFAULT" = OFF ]; then
  # the device that serves stored entries from the .iro (iro_device.cpp; not on Windows), on archives the test writes: under
  # ASan and UBSan, then its threads under TSan
  DEV=(-std=c++20 -O1 -g -Wall -Werror -I"$ROOT/src/mods" -I"$ROOT/external/deps/lzma" "$ROOT/tests/mods/test_iro_device.cpp"
       "$ROOT/src/mods/iro_device.cpp" "$ROOT/src/mods/iro.cpp" lzs.o ff7_trail.o LzmaDec.o)
  mkdir device
  "$CXX" -fsanitize=address,undefined "${DEV[@]}" -lpthread -o test_iro_device.exe
  ./test_iro_device.exe device
  "$CXX" -fsanitize=thread "${DEV[@]}" -lpthread -o test_iro_device_tsan.exe
  ./test_iro_device_tsan.exe device threads
fi
if [ "$FLAT" != ON ]; then
  # ff7_hext.cpp finds the mods folder beside the game folder with ff7_paths_parent (src/hle/ff7_paths.c)
  "$CC" -c -O1 -I"$ROOT/src/mods" -I"$RT" -I"$ROOT/external/pcrecomp/runtime/win32hle" "$ROOT/src/hle/ff7_paths.c" -o ff7_paths.o
  # (-DFF7_HEXT_FRAME_HOOK: the build with a frame loop, where the game thread applies delayed files: M3-R27)
  # hext writes against the guest window: memory not committed is an error row, not a fault
  "$CXX" -std=c++20 -O1 -DFF7_HEXT_FRAME_HOOK=1 -I"$ROOT/src/mods" -I"$ROOT/src/interp" -I"$RT" -I"$ROOT/external/pcrecomp/runtime/win32hle" \
    -I"$ROOT/src/hle" "$ROOT/tests/mods/test_hext_guest.cpp" "$ROOT/src/host/ff7_hext.cpp" "$ROOT/src/mods/hext.cpp" \
    ff7_paths.o ff7_path_index.o guest_mem.o guest_mem_posix.o -o test_hext_guest.exe
  rm -rf hext && mkdir hext
  ./test_hext_guest.exe "$OUT/hext" 2>/dev/null
fi
