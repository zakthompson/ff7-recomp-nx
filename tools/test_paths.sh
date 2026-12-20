#!/usr/bin/env bash
# Builds and runs tests/hle/test_paths.c on the host: src/hle/ff7_paths.c against the test's own
# getcwd/stat/opendir stubs (renamed in via -D) and a stub mod redirect. Then tests/hle/test_files.c:
# src/hle/ff7_files.c (read buffers) against the real libc, and tests/hle/test_probe_skip.c: src/hle/ff7_probe_skip.c
# (FFNx's probes into folders that are not there) with a fake card and mod overlay. Output goes to build/test_paths.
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
"$CC" "$O/ff7_paths.o" "$O/test_paths.o" -o "$O/test_paths"
"$O/test_paths"
"$CC" -O1 -g -Wall -Werror -I"$ROOT/external/pcrecomp/runtime/win32hle" -I"$ROOT/external/pcrecomp/runtime/recomp32" \
  -c "$ROOT/src/hle/ff7_files.c" -o "$O/ff7_files.o"
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/hle" -c "$ROOT/tests/hle/test_files.c" -o "$O/test_files.o"
"$CC" "$O/ff7_files.o" "$O/test_files.o" -o "$O/test_files"
"$O/test_files"
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/hle" -I"$ROOT/src/mods" -c "$ROOT/src/hle/ff7_probe_skip.c" -o "$O/ff7_probe_skip.o"
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/hle" -c "$ROOT/tests/hle/test_probe_skip.c" -o "$O/test_probe_skip.o"
"$CC" "$O/ff7_probe_skip.o" "$O/test_probe_skip.o" -lpthread -o "$O/test_probe_skip"
"$O/test_probe_skip"
