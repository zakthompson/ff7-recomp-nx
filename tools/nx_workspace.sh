#!/usr/bin/env bash
# Nintendo Switch port workspace: big outputs live in the store, $FF7_NX_STORE, on a big disk (the system disk may be
# small), the repo's gitignored dirs are symlinks there, and a Python venv holds the lifter tools
# (and pyftpdlib, for tests/nx/test_ftp_sync.py; py7zr, for the launcher's .7z test fixtures, M4b-R16).
# usage: bash tools/nx_workspace.sh        (idempotent)
#   FF7_NX_STORE  where the big stuff lives: no default; from the environment or tools/env.local.sh (copy
#                 tools/env.local.sh.example), which tools/env.sh reads
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
. "$ROOT/tools/env.sh"
if [ -z "${FF7_NX_STORE:-}" ]; then
  echo "error: FF7_NX_STORE is not set: set it in tools/env.local.sh (copy tools/env.local.sh.example) or export it," >&2
  echo "       naming a folder on a disk with tens of GB free" >&2
  exit 2
fi
STORE="$FF7_NX_STORE"

mkdir -p "$STORE"/{external,build,generated,analysis,game,venv,logs}

for d in external build generated analysis logs; do
  if [ -L "$ROOT/$d" ]; then
    :
  elif [ -e "$ROOT/$d" ]; then
    echo "error: $ROOT/$d exists and is not a symlink; move it to $STORE/$d first" >&2; exit 1
  else
    ln -s "$STORE/$d" "$ROOT/$d"
  fi
done

# game/ holds a tracked README, so it stays a real directory; its big content (data/) is the link.
if [ -L "$ROOT/game" ]; then
  :
elif [ -d "$ROOT/game" ]; then
  mkdir -p "$STORE/game/data"
  [ -e "$ROOT/game/data" ] || [ -L "$ROOT/game/data" ] || ln -s "$STORE/game/data" "$ROOT/game/data"
else
  ln -s "$STORE/game" "$ROOT/game"
fi

if [ ! -x "$STORE/venv/bin/python3" ]; then
  python3 -m venv "$STORE/venv"
fi
"$STORE/venv/bin/python3" -m pip install -q --upgrade pip
"$STORE/venv/bin/python3" -m pip install -q capstone==5.0.7 pefile==2024.8.26 pytest pyftpdlib==2.2.0 py7zr==0.22.0

ls -ld "$ROOT"/external "$ROOT"/build "$ROOT"/generated "$ROOT"/analysis "$ROOT"/logs "$ROOT"/game/data
"$STORE/venv/bin/python3" -c "import capstone, pefile; print('venv ok')"
