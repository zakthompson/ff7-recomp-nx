#!/usr/bin/env bash
# Clones the pinned toolkits into external/ and re-applies our patches (a bash port of upstream's
# setup.ps1, which this fork no longer carries).
# Safe to re-run: each repo is reset to its pin before patching. Each applied patch is committed
# in the external repo, so `git -C external/<name> diff --binary HEAD` shows only new, unexported work.
# usage: bash tools/setup.sh [--force]
#   Refuses to reset a repo that holds unexported work (uncommitted changes, or commits that are
#   not on a remote, not the pin and not made by this script); --force discards that work.
# Patch order per repo: upstream's numbered patches (NNNN-*.patch) in order, then ours
# (nx-NNNN-*.patch) in order; any other name in a patches directory is an error, found before
# any repo is touched. FFNx's nx-* patches go on after the edit scripts (tools/ffnx_port.py,
# tools/ffnx_edit_android.py), in a commit of their own: export new FFNx work against that.
# Sourcing this file (tests/nx/test_setup_guard.sh) defines the functions below and stops.
set -euo pipefail

commit_all() {   # commit_all <dir> <message>: nothing to commit is fine
  git -C "$1" add -A
  # identity through the environment: GIT_AUTHOR_*/GIT_COMMITTER_* in the caller's would beat -c user.*
  GIT_AUTHOR_NAME=nx-setup GIT_AUTHOR_EMAIL=nx-setup@localhost GIT_COMMITTER_NAME=nx-setup GIT_COMMITTER_EMAIL=nx-setup@localhost \
    git -C "$1" commit -q --allow-empty -m "$2"
}

# unexported <dir> <rev> [patches dir]: prints what a reset would lose -- uncommitted changes,
# and commits on HEAD that are on no remote, not in the pin and not committed by commit_all
# (committer nx-setup: an amended or rebased setup commit is someone's work). Uncommitted
# changes count as exported (and are not printed) only when `git diff --binary HEAD` is
# byte-identical to a file in the patches dir, nothing is untracked, and no path has staged
# content that differs from its worktree content (MM, AM, ...: that staged version is in
# neither HEAD nor the diff).
unexported() {
  local excl=(--remotes) st d p
  git -C "$1" cat-file -e "$2^{commit}" 2>/dev/null && excl+=("$2")
  st="$(git -C "$1" status --porcelain)"
  if [ -n "$st" ]; then
    d=""
    if [ -n "${3:-}" ] && ! grep -q '^??' <<<"$st" && ! grep -q '^[^ ?][^ ]' <<<"$st"; then
      for p in "$3"/*.patch; do
        [ -f "$p" ] && git -C "$1" diff --binary HEAD | cmp -s - "$p" && { d="$p"; break; }
      done
    fi
    if [ -n "$d" ]; then echo "setup: external/$(basename "$1"): uncommitted changes are $(basename "$d") (exported)" >&2
    else sed 's/^/  uncommitted: /' <<<"$st"; fi
  fi
  git -C "$1" log --format='%cn%x09%h %s' HEAD --not "${excl[@]}" | awk -F '\t' '$1 != "nx-setup" { print "  commit: " $2 }'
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

# FFNx is patched in two rounds: its upstream-numbered patches (NNNN-*) on the pin, then the edit
# scripts (tools/ffnx_port.py, tools/ffnx_edit_android.py), then our nx-NNNN-* patches, which are
# made and exported on top of the edit scripts' output (ruling M2-R12).
patch_list_before_edits() { local l; l="$(patch_list "$1")" || return 1; grep -v '/nx-[0-9][0-9][0-9][0-9]-[^/]*$' <<<"$l" || true; }
patch_list_after_edits()  { local l; l="$(patch_list "$1")" || return 1; grep '/nx-[0-9][0-9][0-9][0-9]-[^/]*$' <<<"$l" || true; }

[ "${BASH_SOURCE[0]}" != "$0" ] && return 0   # sourced: the functions only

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
  # the store's venv (FF7_NX_STORE: the environment, or tools/env.local.sh), else the system python
  [ -z "${FF7_NX_STORE:-}" ] && [ -f "$ROOT/tools/env.local.sh" ] && FF7_NX_STORE="$(. "$ROOT/tools/env.local.sh"; printf '%s' "${FF7_NX_STORE:-}")"
  if [ -n "${FF7_NX_STORE:-}" ] && [ -x "$FF7_NX_STORE/venv/bin/python3" ]; then
    PY="$FF7_NX_STORE/venv/bin/python3"
  else PY="$(command -v python3 || command -v py)"; fi
fi

# name|url|rev|patches
PINS=(
  "pcrecomp|https://github.com/sp00nznet/pcrecomp.git|35548b8d0fd8aa853da67edcf7cd6134f6b9cdc7|patches/pcrecomp"
  "FFNx|https://github.com/julianxhokaxhiu/FFNx.git|0adf0b32|patches/ffnx"
  "nfsu2-recompiled|https://github.com/codepdbh/nfsu2-recompiled.git|main|"
  # bgfx and its libraries: FFNx's forks at the commits FFNx pins (.vcpkg/ports/bgfx)
  "bx|https://github.com/julianxhokaxhiu/bx.git|c99974204c15405b69647d5097af1102e6210c91|patches/bx"
  "bimg|https://github.com/julianxhokaxhiu/bimg.git|671fe06dd7012a1ab85aa931019ed16112909756|"
  "bgfx|https://github.com/julianxhokaxhiu/bgfx.git|1f93b90898dcc492587b617b397e2d2285dcd0ec|patches/bgfx"
  # the launcher (M4b-R1): borealis at the commit Moonlight-Switch runs (Switch 2: Vulkan over OunceVK), and the SDL3
  # its library/lib/extern/SDL3 submodule names, cloned beside it (setup.sh fetches no submodules; cmake/borealis.cmake)
  "borealis|https://github.com/zakthompson/borealis.git|6bd27895d190bf9ae1f34b9fc9da367c195f4edf|patches/borealis"
  "sdl3-brls|https://github.com/XITRIX/SDL.git|cca2894a6791954a1bbe5a5b502c6b6322535c58|patches/sdl3-brls"
)

# Every patches directory's names are checked before any repo is reset or cleaned.
for pin in "${PINS[@]}"; do
  IFS='|' read -r name url rev patches <<<"$pin"
  [ -z "$patches" ] || patch_list "$ROOT/$patches" >/dev/null || exit 1
done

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
      echo "  export it first: git -C external/$name diff --binary HEAD > patches/$name/nx-NNNN-<slug>.patch" >&2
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
    if [ "$name" = FFNx ]; then plist="$(patch_list_before_edits "$ROOT/$patches")" || exit 1   # nx-* after the edit scripts
    else plist="$(patch_list "$ROOT/$patches")" || exit 1; fi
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

# Our FFNx changes (patches/ffnx/nx-NNNN-*.patch), in order, on top of the edit scripts: each is
# exported with `git -C external/FFNx diff --binary HEAD` after this step, so it applies to what
# the edit scripts and the earlier nx patches made.
plist="$(patch_list_after_edits "$ROOT/patches/ffnx")" || exit 1
while IFS= read -r p; do
  [ -n "$p" ] || continue
  git -C "$EXT/FFNx" apply --3way --whitespace=nowarn "$p" || { echo "patch $(basename "$p") failed on FFNx (applied after the edit scripts)" >&2; exit 1; }
  echo "  applied FFNx/$(basename "$p")"
done <<<"$plist"
commit_all "$EXT/FFNx" "nx-setup: ffnx nx patches"
echo "FFNx @ $(git -C "$EXT/FFNx" rev-parse --short HEAD)"
