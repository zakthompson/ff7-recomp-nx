#!/usr/bin/env bash
# Builds and runs tests/hle/test_paths.c on the host: src/hle/ff7_paths.c against the test's own
# getcwd/stat/opendir stubs (renamed in via -D) and a stub mod redirect, with the path index off and on. Then tests/hle/test_files.c:
# src/hle/ff7_files.c (read buffers, and the path index hooks it gives pcrecomp) against the real libc, and tests/hle/test_probe_skip.c: src/hle/ff7_probe_skip.c
# (FFNx's probes into folders that are not there) with a fake card and mod overlay, and tests/hle/test_path_index.c:
# src/hle/ff7_path_index.c (the in-memory index of the game folder and the mod cache) on a fake filesystem and on real
# temp folders, under -fsanitize=thread when the host compiler has it (else address). Output goes to build/test_paths.
# usage: bash tools/test_paths.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
O="$ROOT/build/test_paths"; mkdir -p "$O"
CC="${CC:-clang}"
# The macros apply to ff7_paths.c only (its own getcwd/stat/opendir calls), not to the test.
"$CC" -O1 -g -Wall -Werror -I"$ROOT/external/pcrecomp/runtime/win32hle" -I"$ROOT/external/pcrecomp/runtime/recomp32" \
  -I"$ROOT/src/mods" -Dgetcwd=test_getcwd -Dstat=test_stat -Dopendir=test_opendir \
  -c "$ROOT/src/hle/ff7_paths.c" -o "$O/ff7_paths.o"
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/hle" -c "$ROOT/tests/hle/test_paths.c" -o "$O/test_paths.o"
# the mapper with the path index on: the index itself, plain (its filesystem is the test's fake card)
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/hle" -c "$ROOT/src/hle/ff7_path_index.c" -o "$O/ff7_path_index_plain.o"
"$CC" "$O/ff7_paths.o" "$O/test_paths.o" "$O/ff7_path_index_plain.o" -lpthread -o "$O/test_paths"
"$O/test_paths"
"$CC" -O1 -g -Wall -Werror -I"$ROOT/external/pcrecomp/runtime/win32hle" -I"$ROOT/external/pcrecomp/runtime/recomp32" \
  -c "$ROOT/src/hle/ff7_files.c" -o "$O/ff7_files.o"
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/hle" -c "$ROOT/tests/hle/test_files.c" -o "$O/test_files.o"
"$CC" "$O/ff7_files.o" "$O/test_files.o" "$O/ff7_path_index_plain.o" -lpthread -o "$O/test_files"
"$O/test_files"
# vgmstream's file reader as the port builds it (cmake/ffnx_audio.cmake), with the console's reopening on: each
# FILE it opens again has an offset of its own and the read buffer, and one that cannot be opened again fails cleanly
VGM="$ROOT/external/deps/vgmstream/src"
if [ -f "$VGM/base/streamfile_stdio.c" ]; then
  "$CC" -O1 -g -w -DUSE_STDIO_FDUP=1 -I"$VGM" -I"$VGM/base" -I"$VGM/util" -I"$ROOT/src/hle" \
    -include "$ROOT/src/ffnx_port/include/ffnx_file_paths.h" -c "$VGM/base/streamfile_stdio.c" -o "$O/streamfile_stdio.o"
  "$CC" -O1 -g -Wall -Werror -I"$ROOT/src/hle" -I"$VGM" -c "$ROOT/tests/hle/test_vgm_reopen.c" -o "$O/test_vgm_reopen.o"
  "$CC" "$O/ff7_files.o" "$O/streamfile_stdio.o" "$O/test_vgm_reopen.o" "$O/ff7_path_index_plain.o" -lpthread -o "$O/test_vgm_reopen"
  "$O/test_vgm_reopen"
else
  echo "test_vgm_reopen: external/deps/vgmstream is not here: not run"
fi
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/hle" -I"$ROOT/src/mods" -c "$ROOT/src/hle/ff7_probe_skip.c" -o "$O/ff7_probe_skip.o"
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/hle" -c "$ROOT/tests/hle/test_probe_skip.c" -o "$O/test_probe_skip.o"
"$CC" "$O/ff7_probe_skip.o" "$O/test_probe_skip.o" -lpthread -o "$O/test_probe_skip"
"$O/test_probe_skip"
# The index's test runs 8 threads: ThreadSanitizer when this compiler can build and run with it, else AddressSanitizer.
SAN=-fsanitize=address
printf 'int main(void){return 0;}\n' > "$O/san_probe.c"
if "$CC" -fsanitize=thread "$O/san_probe.c" -o "$O/san_probe" 2>/dev/null && "$O/san_probe" 2>/dev/null; then SAN=-fsanitize=thread; fi
echo "[test_paths] test_path_index under $SAN"
# The index's allocations go through the test's hooks (it fails them to see the "no memory" stop).
"$CC" -O1 -g -Wall -Werror $SAN -I"$ROOT/src/hle" -Dmalloc=pi_test_malloc -Dcalloc=pi_test_calloc -Drealloc=pi_test_realloc \
  -Dstrdup=pi_test_strdup -c "$ROOT/src/hle/ff7_path_index.c" -o "$O/ff7_path_index.o"
"$CC" -O1 -g -Wall -Werror $SAN -I"$ROOT/src/hle" -c "$ROOT/tests/hle/test_path_index.c" -o "$O/test_path_index.o"
"$CC" $SAN "$O/ff7_path_index.o" "$O/test_path_index.o" -lpthread -o "$O/test_path_index"
"$O/test_path_index"
