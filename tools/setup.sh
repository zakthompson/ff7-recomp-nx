#!/usr/bin/env bash
# Clones the pinned toolkits into external/ and re-applies our patches (bash port of setup.ps1).
# Safe to re-run: each repo is reset to its pin before patching. Each applied patch is committed
# in the external repo, so `git -C external/<name> diff HEAD` shows only new, unexported work.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
EXT="$ROOT/external"
mkdir -p "$EXT"
if [ -z "${PY:-}" ]; then
  if [ -x "${FF7_NX_STORE:-/Volumes/Overflow/ff7-recomp-nx}/venv/bin/python3" ]; then
    PY="${FF7_NX_STORE:-/Volumes/Overflow/ff7-recomp-nx}/venv/bin/python3"
  else PY="$(command -v python3 || command -v py)"; fi
fi

commit_all() {   # commit_all <dir> <message>: nothing to commit is fine
  git -C "$1" add -A
  git -C "$1" -c user.name=nx-setup -c user.email=nx-setup@localhost commit -q --allow-empty -m "$2"
}

# name|url|rev|patches
PINS=(
  "pcrecomp|https://github.com/sp00nznet/pcrecomp.git|35548b8d0fd8aa853da67edcf7cd6134f6b9cdc7|patches/pcrecomp"
  "FFNx|https://github.com/julianxhokaxhiu/FFNx.git|0adf0b32|patches/ffnx"
  "nfsu2-recompiled|https://github.com/codepdbh/nfsu2-recompiled.git|main|"
  # bgfx and its libraries: FFNx's forks at the commits FFNx pins (.vcpkg/ports/bgfx)
  "bx|https://github.com/julianxhokaxhiu/bx.git|c99974204c15405b69647d5097af1102e6210c91|"
  "bimg|https://github.com/julianxhokaxhiu/bimg.git|671fe06dd7012a1ab85aa931019ed16112909756|"
  "bgfx|https://github.com/julianxhokaxhiu/bgfx.git|1f93b90898dcc492587b617b397e2d2285dcd0ec|patches/bgfx"
)

for pin in "${PINS[@]}"; do
  IFS='|' read -r name url rev patches <<<"$pin"
  dir="$EXT/$name"
  [ -d "$dir/.git" ] || git clone -q "$url" "$dir" || { echo "clone $name failed" >&2; exit 1; }
  git -C "$dir" fetch -q origin
  git -C "$dir" reset -q --hard
  git -C "$dir" clean -qfd
  # a pin not reachable from a branch head (e.g. bx) needs fetching by hash
  git -C "$dir" cat-file -e "$rev^{commit}" 2>/dev/null || git -C "$dir" fetch -q origin "$rev" 2>/dev/null || true
  git -C "$dir" checkout -q "$rev" || { echo "checkout $name@$rev failed" >&2; exit 1; }
  if [ -n "$patches" ]; then
    for p in "$ROOT/$patches"/*.patch; do
      [ -f "$p" ] || continue
      # FFNx has CRLF files while patches/ffnx is LF
      git -C "$dir" apply --ignore-whitespace "$p" || { echo "patch $(basename "$p") failed on $name" >&2; exit 1; }
      commit_all "$dir" "$(basename "$p")"
      echo "  applied $name/$(basename "$p")"
    done
  fi
  echo "$name @ $(git -C "$dir" rev-parse --short HEAD)"
done

# FFNx's game-structure headers -> guest 32-bit layout (gptr/gfn members).
for step in gptr casts calls overrides; do
  "$PY" -I "$ROOT/tools/ffnx_port.py" "$step" || { echo "tools/ffnx_port.py $step failed" >&2; exit 1; }
done
"$PY" -I "$ROOT/tools/ffnx_edit_android.py" || { echo "tools/ffnx_edit_android.py failed" >&2; exit 1; }
commit_all "$EXT/FFNx" "nx-setup: ffnx_port edits"
