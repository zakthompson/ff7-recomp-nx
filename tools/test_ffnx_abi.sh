#!/usr/bin/env bash
# Builds and runs tests/ffnx_port/test_guest_abi.cpp, test_guest_static.cpp and test_movies_stub.cpp and test_winmm_forward.cpp
# and test_quickmenu.cpp (the quick menu's state machine, src/ffnx_port/quickmenu.h: no guest memory) and test_shortcuts.cpp
# (FFNx's gamepad shortcuts step once per press, src/ffnx_port/include/ff7r_shortcuts.h: no guest memory) and test_music.cpp
# (a music track missing from external_music_path plays data/music_ogg's, src/ffnx_port/include/ff7r_music.h) on the host (base mode, no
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
# test_winmm_forward.cpp: FFNx's timeKillEvent (win32_compat.cpp, compiled for real) forwards ids it does not own to the guest
# timers (ff7_winmm.c, also real); the rest of the port it touches is stubbed in the test. A 2 GB window.
"$CC" -O1 -g -Wall -Werror -I"$R" -I"$RW" -I"$ROOT/src/hle" -c "$ROOT/src/hle/ff7_winmm.c" -o "$O/ff7_winmm.o"
"$CC" -O1 -g -Wall -Werror -c "$ROOT/src/host/ff7_trail.c" -o "$O/ff7_trail.o"   # win32_compat.cpp's FF7_TRAIL probe
FF=(-I"$ROOT/src/ffnx_port/include" -I"$ROOT/src/ffnx_port/include_stub_ffmpeg" -I"$ROOT/src/host")
printf 'extern "C" const char *hle_host_path(const char *, char *, unsigned), *hle_host_path_write(const char *, char *, unsigned);\n' > "$O/winmm_pre.h"
"$CXX" -std=c++17 -O1 -g -Wall -Werror -DFFNX_ANDROID=1 -D_GNU_SOURCE -DNOMINMAX -include "$O/winmm_pre.h" "${INC[@]}" "${FF[@]}" \
  -c "$ROOT/src/ffnx_port/win32_compat.cpp" -o "$O/win32_compat.o"
"$CXX" -std=c++17 -O1 -g -Wall -Werror -DFFNX_ANDROID=1 -D_GNU_SOURCE -DNOMINMAX -include "$O/winmm_pre.h" "${INC[@]}" "${FF[@]}" \
  "$ROOT/tests/ffnx_port/test_winmm_forward.cpp" "$O/win32_compat.o" "$O/ff7_winmm.o" "$O/ff7_trail.o" "${GM[@]}" -o "$O/test_winmm_forward"
# test_quickmenu.cpp: the in-game quick menu's state machine (src/ffnx_port/quickmenu.h, header only; targets stubbed)
"$CXX" -std=c++17 -O1 -g -Wall -Werror -I"$ROOT/src/ffnx_port" "$ROOT/tests/ffnx_port/test_quickmenu.cpp" -o "$O/test_quickmenu"
# test_shortcuts.cpp: FFNx's gamepad shortcuts, one step per press and a time-based repeat (ff7r_shortcuts.h, header only;
# gamehacks.cpp's XInput branch through patches/ffnx/nx-0015; nx-0016: leaving the mode clears only the shortcut's own popup;
# nx-0018: the mode's popup stays up while the mode is on)
"$CXX" -std=c++17 -O1 -g -Wall -Werror -I"$ROOT/src/ffnx_port/include" "$ROOT/tests/ffnx_port/test_shortcuts.cpp" -o "$O/test_shortcuts"
# test_music.cpp: FFNx's music lookup, a track missing from external_music_path plays the game's data/music_ogg copy
# (ff7r_music.h, header only; audio.cpp's getFilenameFullPath through patches/ffnx/nx-0017)
"$CXX" -std=c++17 -O1 -g -Wall -Werror -I"$ROOT/src/ffnx_port/include" "$ROOT/tests/ffnx_port/test_music.cpp" -o "$O/test_music"
"$O/test_winmm_forward"
"$O/test_movies_stub"
"$O/test_quickmenu"
"$O/test_shortcuts"
"$O/test_music"
for base in 0x10000000000 0x18000000000 0x10080000000; do
  echo "== FF7_GUEST_BASE=$base"
  FF7_GUEST_BASE=$base "$O/test_guest_abi"
  FF7_GUEST_BASE=$base "$O/test_guest_static"
done
echo "test_ffnx_abi: ok"
