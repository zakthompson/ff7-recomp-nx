#!/usr/bin/env bash
# Builds and runs tests/hle/test_audio_mix.c on the host: the null audio output (src/hle/ff7_audio_out_null.c)
# with the shared mix sources and f32->s16 conversion (src/hle/ff7_audio_out_mix.c) that the console's audren
# output uses too. Output goes to build/test_audio_mix.
# usage: bash tools/test_audio_mix.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
O="$ROOT/build/test_audio_mix"; mkdir -p "$O"
CC="${CC:-clang}"
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/hle" \
  "$ROOT/src/hle/ff7_audio_out_null.c" "$ROOT/src/hle/ff7_audio_out_mix.c" "$ROOT/tests/hle/test_audio_mix.c" \
  -o "$O/test_audio_mix" -lpthread -lm
"$O/test_audio_mix"
