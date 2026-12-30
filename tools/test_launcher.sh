#!/usr/bin/env bash
# The launcher core's Mac harness (M4b): builds tests/launcher/test_*.cpp with the core sources (src/launcher/core),
# pugixml and borealis' nlohmann header into build/launcher-test/ (Apple clang++, C++20, ASan + UBSan: the core never
# touches the guest window), runs each binary and prints "test_launcher: N passed". Compiles and test builds run at most
# $FF7NX_JOBS in parallel, at background QoS (tools/caps.sh).
# Later tasks add their modules to CORE_SRCS and their libraries to LIBS below, mirroring ff7l_link_deps
# (src/launcher/CMakeLists.txt).
# usage: bash tools/test_launcher.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$ROOT/tools/env.sh"
source "$ROOT/tools/caps.sh"
JOBS="${FF7NX_JOBS:-3}"
CXX="${CXX:-clang++}"
O="$ROOT/build/launcher-test"
mkdir -p "$O/obj" "$O/tmp" "$O/bin"
CORE="$ROOT/src/launcher/core"
CORE_SRCS=(log.cpp cancel.cpp paths.cpp fsutil.cpp settings.cpp mod.cpp ffnx_options.cpp game_install.cpp env_file.cpp profile_xml.cpp
          mod_info.cpp mod_library.cpp conflict_checker.cpp mod_catalog.cpp preview_cache.cpp http.cpp mod_downloader.cpp
          download_queue.cpp unzip.cpp uninstall.cpp mod_trim.cpp mod_trimmer.cpp cache_refresh.cpp
          save_states.cpp save_files.cpp psx_saves.cpp file_browser.cpp sfx.cpp text_keyboard_text.cpp play.cpp settings_rows.cpp
          install_plan.cpp)
# the launcher's NX-side sources the Mac can build: their non-__SWITCH__ halves (src/launcher/ui)
UI_SRCS=(nx_audio_player.cpp)
UI="$ROOT/src/launcher/ui"
INCS=(-I"$CORE" -I"$ROOT/src/mods" -I"$ROOT/src/launcher" -I"$ROOT/src/host" -I"$ROOT/src/nx" -I"$ROOT/tests/launcher"
      -I"$ROOT/external/borealis/library/include" -I"$ROOT/external/deps/pugixml/src" -I"$ROOT/external/deps"
      -I"$O/ogg_include" -I"$ROOT/external/deps/ogg/include" -I"$ROOT/external/deps/vorbis/include"
      -isystem "$ROOT/external/deps/tomlplusplus/include")   # FFNx's own TOML parser (game_install.cpp)
FLAGS=(-std=c++20 -O1 -g -Wall -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined
       -DFF7_RENAME_IMPL=ff7l_test_rename)
# the Mac's side of ff7l_link_deps: the game's src/mods (profile_xml reads back through it), un7z (src/launcher/un7z.c,
# built with the core's flags) and its LZMA SDK sources, minizip (external/deps/minizip: zlib 1.3.1's contrib, as PL1's
# libminizip.a is), the Mac's zlib, and the Mac's system curl (the NRO links PL1 curl 7.69.1;
# tests/launcher/test_curl_options_in_pl1.py keeps the options to that version's names)
CFLAGS=(-O1 -g -Wall -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined)
LZMA="$ROOT/external/deps/lzma"
UN7Z_DEPS=("$LZMA"/{7zArcIn,7zBuf,7zCrc,7zCrcOpt,7zDec,7zStream,7zAlloc,7zFile,Bcj2,Bra,Bra86,BraIA64,CpuArch,Delta,Lzma2Dec,LzmaDec}.c
           "$ROOT"/external/deps/minizip/{unzip,ioapi}.c)
LIBS=("$O/obj/un7z.o" "$O/obj/ff7mods.a" "$O/obj/un7zdeps.a" "$O/obj/oggvorbis.a" -lz -lcurl)

for f in "${UI_SRCS[@]}"; do [ -f "$UI/$f" ] || { echo "test_launcher: missing $UI/$f" >&2; exit 1; }; done
for f in "${CORE_SRCS[@]}"; do [ -f "$CORE/$f" ] || { echo "test_launcher: missing $CORE/$f" >&2; exit 1; }; done
TESTS=()
for t in "$ROOT"/tests/launcher/test_*.cpp; do [ -f "$t" ] && TESTS+=("$t"); done
[ ${#TESTS[@]} -gt 0 ] || { echo "test_launcher: no tests/launcher/test_*.cpp" >&2; exit 1; }

# pugixml, once (third-party: no -Werror, no sanitizers; rebuilt when its source is newer)
PUGI="$ROOT/external/deps/pugixml/src/pugixml.cpp"
if [ ! -f "$O/obj/pugixml.o" ] || [ "$PUGI" -nt "$O/obj/pugixml.o" ]; then
  "$CXX" -std=c++20 -O1 -w -c "$PUGI" -o "$O/obj/pugixml.o"
fi

# the LZMA SDK's 7z reader and minizip, once (third-party: no -Werror, no sanitizers; rebuilt when a source is newer;
# tools/fetch_deps.sh fetches them). The LZMA decoder at -O2: the 7z tests decode tens of MB.
for f in "${UN7Z_DEPS[@]}"; do [ -f "$f" ] || { echo "test_launcher: missing $f (bash tools/fetch_deps.sh)" >&2; exit 1; }; done
if [ ! -f "$O/obj/un7zdeps.a" ] || [ -n "$(find "$LZMA" "$ROOT/external/deps/minizip" -newer "$O/obj/un7zdeps.a" -name '*.[ch]' -print -quit)" ]; then
  rm -rf "$O/un7zobj"; mkdir -p "$O/un7zobj"
  for f in "${UN7Z_DEPS[@]}"; do "${CC:-clang}" -O2 -w -I"$LZMA" -c "$f" -o "$O/un7zobj/$(basename "$f" .c).o"; done
  rm -f "$O/obj/un7zdeps.a"; ar rcs "$O/obj/un7zdeps.a" "$O"/un7zobj/*.o
fi

# libogg 1.3.5 and libvorbis 1.3.7 (external/deps/{ogg,vorbis}), vorbisenc included (the sfx test makes an .ogg), built as
# cmake/ffnx_audio.cmake does: the same sources and the same generated ogg/config_types.h. Third-party: no -Werror, no
# sanitizers; rebuilt when a source is newer.
OGGD="$ROOT/external/deps/ogg"; VORB="$ROOT/external/deps/vorbis/lib"
VORBIS_SRCS=("$VORB"/{analysis,bitrate,block,codebook,envelope,floor0,floor1,info,lookup,lpc,lsp,mapping0,mdct,psy,registry,res0,sharedbook,smallft,synthesis,vorbisenc,vorbisfile,window}.c)
if [ ! -f "$O/obj/oggvorbis.a" ] || [ -n "$(find "$OGGD/src" "$OGGD/include" "$ROOT/external/deps/vorbis/lib" "$ROOT/external/deps/vorbis/include" -newer "$O/obj/oggvorbis.a" -name '*.[ch]' -print -quit)" ]; then
  mkdir -p "$O/ogg_include/ogg"
  printf '%s\n' '#ifndef __CONFIG_TYPES_H__' '#define __CONFIG_TYPES_H__' '#include <stdint.h>' \
    'typedef int16_t ogg_int16_t;' 'typedef uint16_t ogg_uint16_t;' 'typedef int32_t ogg_int32_t;' \
    'typedef uint32_t ogg_uint32_t;' 'typedef int64_t ogg_int64_t;' 'typedef uint64_t ogg_uint64_t;' '#endif' > "$O/ogg_include/ogg/config_types.h"
  rm -rf "$O/oggobj"; mkdir -p "$O/oggobj"
  OI=(-I"$O/ogg_include" -I"$OGGD/include" -I"$ROOT/external/deps/vorbis/include" -I"$VORB")
  for f in "$OGGD"/src/{bitwise,framing}.c "${VORBIS_SRCS[@]}"; do "${CC:-clang}" -O2 -w "${OI[@]}" -c "$f" -o "$O/oggobj/$(basename "$f" .c).o"; done
  rm -f "$O/obj/oggvorbis.a"; ar rcs "$O/obj/oggvorbis.a" "$O"/oggobj/*.o
fi

# src/mods (the game's profile reader), once, as tools/test_mods.sh builds it (base guest memory: POSIX mmap): third-party
# to this harness, so no -Werror and no sanitizers. Rebuilt when a source is newer.
RT="$ROOT/external/pcrecomp/runtime/recomp32"
MODSRCS=("$ROOT"/src/mods/{iro,iro_device,modinfo,mods,runtimevar,hext}.cpp)
MODC=("$ROOT/src/mods/lzs.c" "$ROOT/external/deps/lzma/LzmaDec.c" "$RT/guest_mem.c" "$RT/guest_mem_posix.c" "$ROOT/src/hle/ff7_paths.c"
      "$ROOT/src/hle/ff7_path_index.c" "$ROOT/src/host/ff7_trail.c")
if [ ! -f "$O/obj/ff7mods.a" ] || [ -n "$(find "$ROOT/src/mods" "$RT" "$ROOT/src/hle/ff7_paths.c" "$ROOT/src/hle/ff7_path_index.c" "$ROOT/src/host/ff7_trail.c" "$ROOT/src/host/ff7_trail.h" -newer "$O/obj/ff7mods.a" \( -name '*.c' -o -name '*.cpp' -o -name '*.h' -o -name '*.hpp' \) -print -quit)" ]; then
  MI=(-I"$ROOT/src/mods" -I"$RT" -I"$ROOT/external/deps/lzma" -I"$ROOT/external/deps/pugixml/src" -I"$ROOT/external/pcrecomp/runtime/win32hle")
  rm -rf "$O/modsobj"; mkdir -p "$O/modsobj"
  for f in "${MODSRCS[@]}"; do "$CXX" -std=c++20 -O1 -w "${MI[@]}" -c "$f" -o "$O/modsobj/$(basename "$f").o"; done
  for f in "${MODC[@]}"; do "${CC:-clang}" -O1 -w "${MI[@]}" -c "$f" -o "$O/modsobj/$(basename "$f").o"; done
  rm -f "$O/obj/ff7mods.a"; ar rcs "$O/obj/ff7mods.a" "$O"/modsobj/*.o
fi

# the core objects and the tests' objects, FF7NX_JOBS at a time (make's pool: macOS bash 3.2 has no wait -n)
MK="$O/objs.mk"; : > "$MK"
OBJS=(); TOBJS=()
for f in "${CORE_SRCS[@]}"; do OBJS+=("$O/obj/${f%.cpp}.o"); printf '%s: %s\n\t$(CXX) $(FLAGS) -c $< -o $@\n' "$O/obj/${f%.cpp}.o" "$CORE/$f" >> "$MK"; done
for f in "${UI_SRCS[@]}"; do OBJS+=("$O/obj/ui_${f%.cpp}.o"); printf '%s: %s\n\t$(CXX) $(FLAGS) -c $< -o $@\n' "$O/obj/ui_${f%.cpp}.o" "$UI/$f" >> "$MK"; done
for t in "${TESTS[@]}"; do n="$(basename "$t" .cpp)"; TOBJS+=("$O/obj/$n.o")
  printf '%s: %s %s\n\t$(CXX) $(FLAGS) -c %s -o $@\n' "$O/obj/$n.o" "$t" "$ROOT/tests/launcher/check.hpp" "$t" >> "$MK"; done
printf '%s: %s %s\n\t$(CC) $(CFLAGS) -c $< -o $@\n' "$O/obj/un7z.o" "$ROOT/src/launcher/un7z.c" "$ROOT/src/launcher/un7z.h" >> "$MK"
# headers: any change rebuilds every object (the core is small)
HDRS=("$CORE"/*.hpp "$UI"/*.hpp "$ROOT"/src/mods/*.hpp "$ROOT"/src/mods/*.h "$ROOT"/src/host/ff7_rename.h "$ROOT"/src/host/ff7_hotkeys.h "$ROOT"/src/launcher/un7z.h)
for o in "${OBJS[@]}" "${TOBJS[@]}"; do printf '%s: %s\n' "$o" "${HDRS[*]// /\\ }" >> "$MK"; done
make -s -f "$MK" -j "$JOBS" "${OBJS[@]}" "${TOBJS[@]}" "$O/obj/un7z.o" CXX="$CXX" FLAGS="${FLAGS[*]} ${INCS[*]}" \
  CC="${CC:-clang}" CFLAGS="${CFLAGS[*]} -I$ROOT/src/launcher -I$LZMA" \
  || { echo "test_launcher: a compile failed" >&2; exit 1; }

# generated test mods (tests/mods/make_test_mods.py: no game bytes), for the mod library's tests
rm -rf "$O/data"
"${PY:-python3}" -I "$ROOT/tests/mods/make_test_mods.py" "$O/data" >/dev/null

# generated catalogs and pictures (tests/launcher/make_catalog.py: no game bytes, no network), for the catalog tests
"${PY:-python3}" -I "$ROOT/tests/launcher/make_catalog.py" "$O/data" >/dev/null

# generated .zip and .7z mods (tests/launcher/make_archives.py: py7zr 0.22.0 from tools/nx_workspace.sh, M4b-R16), for
# the placement tests. Kept between runs (the 7z fixtures take a few seconds), remade when the generator changes.
ARC="$O/archives"
if [ ! -f "$ARC/done" ] || [ "$ROOT/tests/launcher/make_archives.py" -nt "$ARC/done" ] || [ "$ROOT/tests/launcher/bcj2.py" -nt "$ARC/done" ] || [ "$ROOT/tests/mods/make_test_mods.py" -nt "$ARC/done" ]; then
  rm -rf "$ARC"
  "${PY:-python3}" -I "$ROOT/tests/launcher/make_archives.py" "$ARC" >/dev/null
  touch "$ARC/done"
fi

total=0
for i in "${!TESTS[@]}"; do
  n="$(basename "${TESTS[$i]}" .cpp)"
  "$CXX" "${FLAGS[@]}" "${TOBJS[$i]}" "${OBJS[@]}" "$O/obj/pugixml.o" ${LIBS[@]+"${LIBS[@]}"} -o "$O/bin/$n"
  # (src/mods is built without ASan: its std::vector code would trip ASan's container annotations when mixed with ours)
  # (test_downloader starts tests/launcher/http_fixture.py with FF7L_TEST_PY: a server on 127.0.0.1 only)
  out="$(ASAN_OPTIONS=detect_container_overflow=0 FF7L_TEST_TMP="$O/tmp" FF7L_TEST_DATA="$O/data" FF7L_TEST_ARCHIVES="$ARC" \
         FF7L_TEST_PY="${PY:-python3}" FF7L_TEST_SRC="$ROOT/tests/launcher" "$O/bin/$n")" || { echo "$out"; echo "test_launcher: $n FAILED" >&2; exit 1; }
  echo "$out" | grep -v '^ok ' || true
  p="$(echo "$out" | sed -n 's/^ff7l_tests passed=\([0-9]*\) failed=0$/\1/p')"
  [ -n "$p" ] || { echo "$out"; echo "test_launcher: $n gave no summary" >&2; exit 1; }
  total=$((total + p))
done
echo "test_launcher: $total passed"
