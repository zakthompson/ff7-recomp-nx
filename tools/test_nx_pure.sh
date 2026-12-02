#!/usr/bin/env bash
# Builds and runs tests/nx/test_nx_pure.c on the host: src/nx/nx_pure.c (heap split, launch check, env.txt
# loader; no Horizon includes). Output goes to build/test_nx_pure.
# usage: bash tools/test_nx_pure.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
O="$ROOT/build/test_nx_pure"; mkdir -p "$O"
CC="${CC:-clang}"
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/nx" "$ROOT/src/nx/nx_pure.c" "$ROOT/tests/nx/test_nx_pure.c" -o "$O/test_nx_pure"
"$O/test_nx_pure"
