#!/usr/bin/env bash
# Import the player's FF7 install and lift its exe to C (macOS/Linux counterpart of the
# on-device lift sequence: run_lift.py lift, gen_retn_table.py, gen_extents.py).
# Uses the committed catalog and every committed FFNx patch manifest.
# usage: bash tools/lift_local.sh "<FINAL FANTASY VII install dir>"
set -euo pipefail
[ $# -eq 1 ] || { sed -n '2,6p' "${BASH_SOURCE[0]}" >&2; exit 2; }
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$ROOT/tools/env.sh"
[ -n "${PY:-}" ] && [ -x "$PY" ] || { echo "PY not set: source tools/env.sh under bash on a supported host" >&2; exit 1; }
cd "$ROOT"
# every committed manifest goes to the lift: none means a broken checkout (an unmatched glob would reach the lifter)
shopt -s nullglob
mfiles=(config/ffnx_manifests/*.json)
shopt -u nullglob
[ ${#mfiles[@]} -gt 0 ] || { echo "error: no FFNx manifests (config/ffnx_manifests/*.json): they are committed; check the checkout" >&2; exit 1; }

# tools/setup.sh leaves game/data as a link to an empty placeholder directory; import_game.py
# refuses a link that points elsewhere, so drop that placeholder link (and only that).
if [ -L game/data ] && [ -d game/data ] && [ -z "$(ls -A game/data)" ]; then
  echo "removing empty placeholder link game/data -> $(readlink game/data)"
  rm game/data
fi

"$PY" -I tools/import_game.py "$1"
"$PY" -I tools/check_inputs.py

# the manifests in byte (C) order, as the builder passes them (builder/ff7nx/lift.py): their order is the order of
# the patched-code variants in the lift, and a locale's collation (l1_ar2 before l1 in en_US) would change the files
manifests=$(printf '%s\n' "${mfiles[@]}" | LC_ALL=C sort | paste -sd , -)
mkdir -p generated/recomp build
time "$PY" tools/run_lift.py lift game/ff7_en.exe config/catalog.json.gz generated/recomp \
  --chunk-bytes 600000 --manifests "$manifests"
FF7_CATALOG=config/catalog.json.gz FF7_EXE=game/ff7_en.exe "$PY" tools/gen_retn_table.py
"$PY" tools/gen_extents.py generated/recomp
