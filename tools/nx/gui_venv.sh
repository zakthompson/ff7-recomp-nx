#!/usr/bin/env bash
# The Python the builder's window is tested with: $FF7_NX_STORE/venv-gui, Python 3.12 (the packaged app's) with Qt and
# what else the app carries, at the release's versions. The store's other venv (tools/nx_workspace.sh) has no Qt on
# purpose: everything but the window has to work without it.
# usage: bash tools/nx/gui_venv.sh        (idempotent; needs uv and a Python 3.12; packages come from PyPI)
#   FF7_NX_STORE  as for tools/nx_workspace.sh: from the environment or tools/env.local.sh
# then: "$FF7_NX_STORE/venv-gui/bin/python3" -m pytest -q tests/builder/gui
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
. "$ROOT/tools/env.sh"
[ -n "${FF7_NX_STORE:-}" ] || { echo "error: FF7_NX_STORE is not set (tools/env.local.sh or the environment)" >&2; exit 2; }
command -v uv >/dev/null || { echo "error: uv is not on PATH (brew install uv)" >&2; exit 2; }
VENV="$FF7_NX_STORE/venv-gui"
PINS=(PySide6-Essentials==6.8.3 shiboken6==6.8.3 certifi==2026.11.20 capstone==5.0.7 pefile==2024.8.26
      pytest==9.2.0)   # as in the other venv
export UV_PYTHON_DOWNLOADS=never   # a Python that is here already, or an error: only packages are fetched
[ -x "$VENV/bin/python3" ] || uv venv --quiet --python 3.12 "$VENV"
uv pip install --quiet --python "$VENV/bin/python3" "${PINS[@]}"
"$VENV/bin/python3" -c 'import sys, capstone, certifi, pefile, pytest, PySide6.QtWidgets
from PySide6.QtCore import qVersion
assert sys.version_info[:2] == (3, 12), sys.version
print("venv-gui ok: Python", sys.version.split()[0] + ", Qt", qVersion())' \
  || { echo "error: $VENV is not usable: delete it and run this again" >&2; exit 1; }
