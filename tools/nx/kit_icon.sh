#!/usr/bin/env bash
# The kit's NRO icon (sd/icon.jpg; the builder's elf2nro takes it), made from docs/images/icon.svg with macOS sips as
# tools/nx/build_switch2.sh --game makes it. tools/nx/build_kit.sh runs it.
# usage: bash tools/nx/kit_icon.sh <icon.svg> <out icon.jpg>
# No sips, no svg, or sips failing: refused (exit 1), so a kit never ships another icon unasked.
#   FF7NX_KIT_DEFAULT_ICON=1  copy libounce's default_icon.jpg ($DEVKITPRO, default /opt/devkitpro) instead (logged)
set -euo pipefail
[ $# = 2 ] || { echo "usage: $0 <icon.svg> <out icon.jpg>" >&2; exit 64; }
SVG="$1" OUT="$2"
if command -v sips >/dev/null && [ -f "$SVG" ] && sips -s format jpeg -z 256 256 "$SVG" --out "$OUT" >/dev/null 2>&1; then
  echo "kit_icon: $OUT from $SVG"
  exit 0
fi
why="sips failed on $SVG"
command -v sips >/dev/null || why="no sips (macOS only)"
[ -f "$SVG" ] || why="no $SVG"
if [ "${FF7NX_KIT_DEFAULT_ICON:-0}" = 1 ]; then
  DEF="${DEVKITPRO:-/opt/devkitpro}/libounce/default_icon.jpg"
  [ -f "$DEF" ] || { echo "error: kit_icon: $why, and $DEF is missing (FF7NX_KIT_DEFAULT_ICON=1)" >&2; exit 1; }
  cp "$DEF" "$OUT"
  echo "kit_icon: $why: FF7NX_KIT_DEFAULT_ICON=1, so the kit carries libounce's default icon ($DEF)"
  exit 0
fi
echo "error: kit_icon: $why: the kit's icon cannot be made (FF7NX_KIT_DEFAULT_ICON=1 ships libounce's default icon instead)" >&2
exit 1
