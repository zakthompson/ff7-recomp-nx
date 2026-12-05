#!/usr/bin/env bash
# tools/setup.sh's guard against losing unexported work, on scratch repos only (never
# external/): sources setup.sh for its functions (unexported, patch_list, commit_all).
# usage: bash tests/nx/test_setup_guard.sh   (exit 0 = all cases pass)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# shellcheck source=../../tools/setup.sh
source "$ROOT/tools/setup.sh"
T="$(mktemp -d "${TMPDIR:-/tmp}/setup_guard.XXXXXX")"
trap 'rm -rf "$T"' EXIT
export GIT_AUTHOR_NAME=tester GIT_AUTHOR_EMAIL=tester@localhost GIT_COMMITTER_NAME=tester GIT_COMMITTER_EMAIL=tester@localhost
fails=0
ok()   { echo "PASS  $1"; }
bad()  { echo "FAIL  $1"; fails=$((fails + 1)); }
# expect_lost NAME: unexported prints something (setup.sh would refuse)
expect_lost()  { local out; out="$(unexported "$R" "$PIN" "$P" 2>/dev/null)"; if [ -n "$out" ]; then ok "$1"; else bad "$1 (unexported printed nothing)"; fi; }
# expect_clean NAME: unexported prints nothing (setup.sh would reset)
expect_clean() { local out; out="$(unexported "$R" "$PIN" "$P" 2>/dev/null)"; if [ -z "$out" ]; then ok "$1"; else bad "$1 (unexported printed: $out)"; fi; }
reset_repo()   { git -C "$R" reset -q --hard "$PIN"; git -C "$R" clean -qfd; rm -f "$P"/*.patch; }

# an "upstream" with a text and a binary file, cloned (so --remotes means something)
U="$T/upstream"; R="$T/ext/demo"; P="$T/patches/demo"
mkdir -p "$U" "$P"
git -C "$U" init -q
printf 'line one\nline two\n' > "$U/a.txt"
printf '\x00\x01\x02\x03binary\x00\xff' > "$U/b.bin"
git -C "$U" add -A && git -C "$U" commit -q -m base
git clone -q "$U" "$R"
PIN="$(git -C "$R" rev-parse HEAD)"

expect_clean "fresh clone at the pin: nothing to lose"

# commit_all's own commits (committer nx-setup) are setup's, not work
echo "patched" >> "$R/a.txt"; commit_all "$R" "0001-demo.patch"
expect_clean "a setup commit (committer nx-setup) is not work"
reset_repo

# 1. a binary change: the plain diff says only "Binary files ... differ"
printf '\x00changed\x00' > "$R/b.bin"
git -C "$R" diff HEAD > "$P/nx-0001-plain.patch"
if grep -q '^Binary files' "$P/nx-0001-plain.patch"; then ok "plain diff of a binary change is lossy"; else bad "plain diff unexpectedly carries the binary"; fi
expect_lost "binary change, exported without --binary: refused"
rm -f "$P"/*.patch; git -C "$R" diff --binary HEAD > "$P/nx-0001-binary.patch"
expect_clean "binary change, exported with --binary: taken as exported"
reset_repo

# 2. staged content differing from the worktree (MM): that staged version is in no diff
printf 'staged\n' >> "$R/a.txt"; git -C "$R" add a.txt; printf 'worktree\n' >> "$R/a.txt"
[ "$(git -C "$R" status --porcelain)" = "MM a.txt" ] || bad "MM setup (status: $(git -C "$R" status --porcelain))"
git -C "$R" diff --binary HEAD > "$P/nx-0001-mm.patch"
expect_lost "MM with an exported diff: refused"
reset_repo
# ...while a plain unstaged change (and git add -N) with an exported diff is fine
printf 'new\n' > "$R/c.txt"; git -C "$R" add -N c.txt; printf 'more\n' >> "$R/a.txt"
git -C "$R" diff --binary HEAD > "$P/nx-0001-ok.patch"
expect_clean "unstaged change + intent-to-add file, exported: taken as exported"
reset_repo
printf 'untracked\n' > "$R/d.txt"; git -C "$R" diff --binary HEAD > "$P/nx-0001-u.patch"
expect_lost "untracked file: refused"
reset_repo

# 3. an amended or rebased setup commit keeps author nx-setup but not committer
echo "patched" >> "$R/a.txt"; commit_all "$R" "0001-demo.patch"
echo "my work" >> "$R/a.txt"; git -C "$R" add -A; git -C "$R" commit -q --amend --no-edit
[ "$(git -C "$R" log -1 --format=%an/%cn)" = "nx-setup/tester" ] || bad "amend setup (got $(git -C "$R" log -1 --format=%an/%cn))"
expect_lost "amended nx-setup commit (author nx-setup, committer tester): refused"
reset_repo
git -C "$R" commit -q --allow-empty -m "my local work"
expect_lost "a plain local commit: refused"
reset_repo

# 4. patch names: order, and a bad name is an error
Q="$T/names"; mkdir -p "$Q"
touch "$Q/nx-0002-d.patch" "$Q/0002-b.patch" "$Q/nx-0001-c.patch" "$Q/0001-a.patch"
got="$(patch_list "$Q" | xargs -n1 basename | tr '\n' ' ')"
if [ "$got" = "0001-a.patch 0002-b.patch nx-0001-c.patch nx-0002-d.patch " ]; then ok "patch order: upstream numbered, then nx-"; else bad "patch order: $got"; fi
# FFNx's split: upstream-numbered patches before the edit scripts, nx- ones after them (M2-R12)
got="$(patch_list_before_edits "$Q" | xargs -n1 basename | tr '\n' ' ')/$(patch_list_after_edits "$Q" | xargs -n1 basename | tr '\n' ' ')"
if [ "$got" = "0001-a.patch 0002-b.patch /nx-0001-c.patch nx-0002-d.patch " ]; then ok "FFNx split: numbered before the edit scripts, nx- after"; else bad "FFNx split: $got"; fi
Q2="$T/names2"; mkdir -p "$Q2"; touch "$Q2/0001-a.patch"
if [ -z "$(patch_list_after_edits "$Q2")" ] && patch_list_after_edits "$Q2" >/dev/null; then ok "no nx- patches: nothing after the edit scripts"; else bad "no nx- patches"; fi
touch "$Q/fix-something.patch"
if patch_list "$Q" >/dev/null 2>&1; then bad "a bad patch name was accepted"; else ok "a bad patch name is an error"; fi
# setup.sh's main body checks every patches directory before its first reset
v="$(grep -n 'patch_list "\$ROOT/\$patches" >/dev/null || exit 1' "$ROOT/tools/setup.sh" | head -n1 | cut -d: -f1)"
r="$(grep -n 'reset -q --hard' "$ROOT/tools/setup.sh" | head -n1 | cut -d: -f1)"
if [ -n "$v" ] && [ -n "$r" ] && [ "$v" -lt "$r" ]; then ok "names are validated (line $v) before the first reset (line $r)"; else bad "name validation ($v) is not before the reset ($r)"; fi

# 5. M4b-R1's pins: borealis (zakthompson's fork, Moonlight's commit) and the SDL3 it builds with, each a PINS entry
# that parses into name|url|rev|patches, with its patches directory present (git keeps it through a .gitkeep, which
# patch_list ignores: it reads only *.patch)
expect_pin() {   # expect_pin <name> <url> <rev> <patches>
  local line n u r p
  line="$(grep -E "^[[:space:]]*\"$1\|" "$ROOT/tools/setup.sh" | head -n1 | sed -E 's/^[[:space:]]*"//; s/"[[:space:]]*$//' || true)"
  if [ -z "$line" ]; then bad "pin $1: no PINS entry in tools/setup.sh"; return; fi
  IFS='|' read -r n u r p <<<"$line"
  if [ "$n|$u|$r|$p" = "$1|$2|$3|$4" ]; then ok "pin $1: $u @ $r, patches $p"; else bad "pin $1: got '$line'"; fi
  if [ -f "$ROOT/$4/.gitkeep" ] && patch_list "$ROOT/$4" >/dev/null; then ok "pin $1: $4 exists (.gitkeep ignored by patch_list)"
  else bad "pin $1: $4 has no .gitkeep, or patch_list refuses it"; fi
}
expect_pin borealis https://github.com/zakthompson/borealis.git 6bd27895d190bf9ae1f34b9fc9da367c195f4edf patches/borealis
expect_pin sdl3-brls https://github.com/XITRIX/SDL.git cca2894a6791954a1bbe5a5b502c6b6322535c58 patches/sdl3-brls

if [ "$fails" = 0 ]; then echo "test_setup_guard: all passed"; exit 0; fi
echo "test_setup_guard: $fails failure(s)"; exit 1
