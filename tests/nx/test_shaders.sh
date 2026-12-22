#!/usr/bin/env bash
# Checks build/shaders holds the 52 expected *.vk.* files (12 shaders x flat/smooth x vert/frag,
# plus 4 skinned vertex shaders), each starting with bgfx's VSH/FSH magic.
# The expected list is derived from the shader lists in tools/compile_shaders.sh.
# usage: bash tests/nx/test_shaders.sh   (after tools/build_shaderc.sh && tools/compile_shaders.sh)
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/build/shaders"
SHADERS="$(sed -n 's/^SHADERS="\(.*\)"$/\1/p' "$ROOT/tools/compile_shaders.sh")"
SKINNED="$(sed -n 's/^SKINNED="\(.*\)"$/\1/p' "$ROOT/tools/compile_shaders.sh")"
[ -n "$SHADERS" ] && [ -n "$SKINNED" ] || { echo "FAIL: cannot read shader lists from compile_shaders.sh"; exit 1; }
expected=()
for s in $SHADERS; do for v in flat smooth; do for st in vert frag; do expected+=("$s.$v.vk.$st"); done; done; done
for s in $SKINNED; do expected+=("$s.skinned.smooth.vk.vert"); done
fail=0
for f in "${expected[@]}"; do
  p="$OUT/$f"
  if [ ! -s "$p" ]; then echo "MISSING: $f"; fail=$((fail+1)); continue; fi
  magic="$(head -c 3 "$p")"
  case "$f" in *.vert) want=VSH ;; *) want=FSH ;; esac
  [ "$magic" = "$want" ] || { echo "BAD MAGIC: $f ($magic, want $want)"; fail=$((fail+1)); }
done
extra=$(ls "$OUT" 2>/dev/null | grep -c '\.vk\.' || true)
[ "$extra" = "${#expected[@]}" ] || { echo "COUNT: $extra vk files in build/shaders, expected ${#expected[@]}"; fail=$((fail+1)); }
[ "$fail" = 0 ] && { echo "PASS: ${#expected[@]} vk shaders OK"; exit 0; }
echo "FAIL: $fail problem(s)"; exit 1
