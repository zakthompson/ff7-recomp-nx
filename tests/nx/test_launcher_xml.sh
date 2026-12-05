#!/usr/bin/env bash
# test_launcher_xml.sh - every borealis XML resource the launcher's code loads exists at the path borealis reads.
# View::createFromXMLResource(name) (CONTENT_FROM_XML_RES(name) in an Activity) opens romfs:/xml/<name>: it prepends
# "xml/" itself, so a name that starts with "xml/" is never found (Q-M4b-3 try 1: romfs:/xml/xml/spike.xml, error 3).
#
# usage: bash tests/nx/test_launcher_xml.sh [ROMFS_DIR]
#   ROMFS_DIR given (tools/nx/build_switch2.sh --game passes build/nx-game/romfs): each name must be ROMFS_DIR/xml/<name>.
#   none (nx_check --fast): the romfs's sources, as cmake/borealis.cmake copies them: src/launcher/res, then
#   external/borealis/resources (when setup.sh has fetched it); each name must be <source>/xml/<name> in one of them.
# Exits 1 on a missing file, on a name starting with "xml/", or when the code loads no XML at all (the grep broke).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"

if [ $# -ge 1 ]; then
  ROOTS=("$1")
  [ -d "$1" ] || { echo "test_launcher_xml: FAIL: no romfs at $1"; exit 1; }
else
  ROOTS=("$ROOT/src/launcher/res")
  [ -d "$ROOT/external/borealis/resources" ] && ROOTS+=("$ROOT/external/borealis/resources")
fi

# the names: the first string literal of CONTENT_FROM_XML_RES(...) and createFromXMLResource(...) in src/launcher
NAMES=()
while IFS= read -r n; do NAMES+=("$n"); done < <(
  grep -rhoE '(CONTENT_FROM_XML_RES|createFromXMLResource)[[:space:]]*\([[:space:]]*"[^"]+"' "$ROOT/src/launcher" \
    --include='*.cpp' --include='*.hpp' --include='*.h' 2>/dev/null | sed -E 's/.*"([^"]+)"$/\1/' | sort -u)

if [ ${#NAMES[@]} -eq 0 ]; then
  echo "test_launcher_xml: FAIL: no CONTENT_FROM_XML_RES/createFromXMLResource name found in src/launcher"
  exit 1
fi

fail=0
for n in "${NAMES[@]}"; do
  case "$n" in
    xml/*) echo "FAIL: \"$n\": borealis prepends xml/ (it would open romfs:/xml/$n)"; fail=1; continue ;;
  esac
  found=""
  for r in "${ROOTS[@]}"; do
    if [ -f "$r/xml/$n" ]; then found="$r/xml/$n"; break; fi
  done
  if [ -n "$found" ]; then echo "ok: \"$n\" -> ${found#"$ROOT/"}"
  else echo "FAIL: \"$n\": no xml/$n under ${ROOTS[*]}"; fail=1; fi
done

if [ "$fail" = 0 ]; then echo "test_launcher_xml: ${#NAMES[@]} XML resource(s) found"; fi
exit "$fail"
