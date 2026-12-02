#!/usr/bin/env bash
# Clones the pinned toolkits into external/ and re-applies our patches (bash port of setup.ps1).
# Safe to re-run: each repo is reset to its pin before patching. Each applied patch is committed
# in the external repo, so `git -C external/<name> diff HEAD` shows only new, unexported work.
# usage: bash tools/setup.sh [--force]
#   Refuses to reset a repo that holds unexported work (uncommitted changes, or commits that are
#   not on a remote, not the pin and not made by this script); --force discards that work.
# Patch order per repo: upstream's numbered patches (NNNN-*.patch) in order, then ours
# (nx-NNNN-*.patch) in order; any other name in a patches directory is an error.
set -euo pipefail
FORCE=0
for a in "$@"; do
  case "$a" in
    --force) FORCE=1 ;;
    *) echo "usage: $0 [--force]" >&2; exit 64 ;;
  esac
done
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

# unexported <dir> <rev> [patches dir]: prints what a reset would lose -- uncommitted changes
# (unless `git diff HEAD` is byte-identical to a file in the patches dir, i.e. already exported,
# and nothing is untracked), and commits on HEAD that are on no remote, not in the pin and not
# made by commit_all (author nx-setup).
unexported() {
  local excl=(--remotes) st d p
  git -C "$1" cat-file -e "$2^{commit}" 2>/dev/null && excl+=("$2")
  st="$(git -C "$1" status --porcelain)"
  if [ -n "$st" ]; then
    d=""
    if [ -n "${3:-}" ] && ! grep -q '^??' <<<"$st"; then
      for p in "$3"/*.patch; do
        [ -f "$p" ] && git -C "$1" diff HEAD | cmp -s - "$p" && { d="$p"; break; }
      done
    fi
    if [ -n "$d" ]; then echo "setup: external/$(basename "$1"): uncommitted changes are $(basename "$d") (exported)" >&2
    else sed 's/^/  uncommitted: /' <<<"$st"; fi
  fi
  git -C "$1" log --format='%an%x09%h %s' HEAD --not "${excl[@]}" | awk -F '\t' '$1 != "nx-setup" { print "  commit: " $2 }'
}

# patch_list <dir>: the patches of <dir> in apply order (upstream NNNN-* first, then nx-NNNN-*).
patch_list() {
  local p
  for p in "$1"/*.patch; do
    [ -f "$p" ] || continue
    case "$(basename "$p")" in
      [0-9][0-9][0-9][0-9]-*.patch|nx-[0-9][0-9][0-9][0-9]-*.patch) ;;
      *) echo "patch $(basename "$p") in $1: name it NNNN-<slug>.patch (upstream) or nx-NNNN-<slug>.patch (ours)" >&2; return 1 ;;
    esac
  done
  for p in "$1"/[0-9][0-9][0-9][0-9]-*.patch "$1"/nx-[0-9][0-9][0-9][0-9]-*.patch; do
    [ -f "$p" ] && printf '%s\n' "$p"
  done
  return 0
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
  lost="$(unexported "$dir" "$rev" "${patches:+$ROOT/$patches}")"
  if [ -n "$lost" ]; then
    if [ "$FORCE" = 1 ]; then
      echo "setup: --force: discarding unexported work in external/$name:" >&2; echo "$lost" >&2
    else
      echo "setup: external/$name has work that is not in patches/ (a reset would lose it):" >&2
      echo "$lost" >&2
      echo "  export it first: git -C external/$name diff HEAD > patches/$name/nx-NNNN-<slug>.patch" >&2
      echo "  (git add -N new files first; commits: git -C external/$name format-patch), or re-run with --force to discard it" >&2
      exit 1
    fi
  fi
  git -C "$dir" reset -q --hard
  git -C "$dir" clean -qfd
  # a pin not reachable from a branch head (e.g. bx) needs fetching by hash
  git -C "$dir" cat-file -e "$rev^{commit}" 2>/dev/null || git -C "$dir" fetch -q origin "$rev" 2>/dev/null || true
  git -C "$dir" checkout -q "$rev" || { echo "checkout $name@$rev failed" >&2; exit 1; }
  if [ -n "$patches" ]; then
    plist="$(patch_list "$ROOT/$patches")" || exit 1
    while IFS= read -r p; do
      [ -n "$p" ] || continue
      # FFNx has CRLF files while patches/ffnx is LF
      git -C "$dir" apply --ignore-whitespace "$p" || { echo "patch $(basename "$p") failed on $name" >&2; exit 1; }
      commit_all "$dir" "$(basename "$p")"
      echo "  applied $name/$(basename "$p")"
    done <<<"$plist"
  fi
  echo "$name @ $(git -C "$dir" rev-parse --short HEAD)"
done

# FFNx's game-structure headers -> guest 32-bit layout (gptr/gfn members).
for step in gptr casts calls overrides; do
  "$PY" -I "$ROOT/tools/ffnx_port.py" "$step" || { echo "tools/ffnx_port.py $step failed" >&2; exit 1; }
done
"$PY" -I "$ROOT/tools/ffnx_edit_android.py" || { echo "tools/ffnx_edit_android.py failed" >&2; exit 1; }
commit_all "$EXT/FFNx" "nx-setup: ffnx_port edits"
