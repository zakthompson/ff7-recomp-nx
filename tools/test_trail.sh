#!/usr/bin/env bash
# Builds and runs tests/hle/test_trail.c on the host: FF7_TRAIL's slots, text and file (src/host/ff7_trail.c), with
# ASan and UBSan. Output goes to build/test_trail.
# usage: bash tools/test_trail.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
O="$ROOT/build/test_trail"; mkdir -p "$O"
CC="${CC:-clang}"
"$CC" -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$ROOT/src/host" \
  "$ROOT/src/host/ff7_trail.c" "$ROOT/tests/hle/test_trail.c" -o "$O/test_trail" -lpthread
cd "$ROOT" && "$O/test_trail"
