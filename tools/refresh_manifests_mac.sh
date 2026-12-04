#!/usr/bin/env bash
# Recollect FFNx's code-patch manifests (config/ffnx_manifests/ffnx_manifest_l<mode>[_ar2].json) on the
# Mac: one headless FFNx title run (tools/run_headless_mac.sh --ffnx) per FFNx frame-rate mode and
# aspect ratio, since FFNx installs its patches at start-up and they differ per combination. The Mac
# counterpart of the device's tools/refresh_manifests.sh: the same modes, aspects and file names.
#   mode 1 2 3 4   ff7_fps_limiter = <mode>, FF7_BATTLE120=0
#   mode 4b        ff7_fps_limiter = 4 with 120 FPS battles (FF7_BATTLE120=1: x8 battle patches, not x4)
#   aspect 0       aspect_ratio = 0, enable_uncrop = false   -> ffnx_manifest_l<mode>.json
#   aspect 2       aspect_ratio = 2, enable_uncrop = true    -> ffnx_manifest_l<mode>_ar2.json
# Each run gets FF7_FFNX_MANIFEST=<tmp>/m.json (src/host/ff7_crash.c: the watchdog thread writes it every
# FF7_WATCHDOG seconds; 5 here) and FF7_FFNX_TOML_SET for the three FFNx.toml keys. The runs are sequential
# (one heavy job at a time). Needed whenever FFNx's patches change (tools/ffnx_edit_android.py, FFNx updates).
# Never touches ffnx_manifest_worldmesh.json or hext_*.json.
#
# usage: bash tools/refresh_manifests_mac.sh [--check | --against DIR] [--keep] [modes = "1 2 3 4 4b"] [aspects = "0 2"]
#   --check   collect into a temporary folder only and compare each manifest with the committed one
#             (tools/manifest_compare.py: as the lift sees them, stepped sites by declared variant):
#             "manifests: N of M equal to config/ffnx_manifests"; exit 1 on any difference (the temporary
#             folder is then kept, its path printed). Nothing is written.
#   --against DIR  the same, against the manifests in DIR (an earlier --keep folder) instead of the committed
#             ones. Mac collections are deterministic: a second collection compared with the first gives
#             "manifests: 10 of 10 equal to DIR". DIR must hold every manifest collected.
#   --keep    keep the temporary folder (manifests, runs, comparisons) even when everything is equal
#   (no --check/--against)  collect, then copy each manifest that differs over config/ffnx_manifests; when any
#             changed, prints the re-lift command (the lift reads the manifests).
# The committed set dates from 2026-11-09 (collected on the Android device at e8bd49a) and predates a month of
# FFNx patch changes; it is refreshed with this script in M4a Task 5 (the upstream sync). Until then --check
# fails at hooks[0] (shim VAs, 3c927fc) and on the patches changed since.
# A run must reach the title with no crash report; a failure after it (the title fixture's cursor step, which
# can see a double move at 90/120 FPS) is logged and accepted. FF7_MANIFEST_STRICT=1 requires the whole run to pass.
# Needs the FFNx headless build (bash tools/build_headless_mac.sh --ffnx), game/ and build/shaders.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$ROOT/tools/env.sh"   # PY, back-burner caps (tools/caps.sh)
usage() { sed -n '/^# usage:/,/^# Needs the FFNx/p' "$0" >&2; exit 64; }
CHECK=0; KEEP=0
M="$ROOT/config/ffnx_manifests"   # committed: FFNx's own patch bytes and offsets, no game bytes
REF="$M"; REF_NAME=config/ffnx_manifests
while [ $# -gt 0 ]; do
  case "$1" in
    --check) CHECK=1; shift ;;
    --against) [ $# -ge 2 ] && [ -d "$2" ] || { echo "error: --against needs a folder of manifests" >&2; usage; }
               CHECK=1; REF="$(cd "$2" && pwd)"; REF_NAME="$2"; shift 2 ;;
    --keep) KEEP=1; shift ;;
    -*) usage ;;
    *) break ;;
  esac
done
MODES="${1:-1 2 3 4 4b}"
ASPECTS="${2:-0 2}"
[ -x "$PY" ] || { echo "error: no python (tools/env.sh PY)" >&2; exit 1; }

mkdir -p "$ROOT/build"
TMP="$(mktemp -d "$ROOT/build/refresh-manifests.XXXXXX")"   # build/ is the store volume
echo "[refresh_manifests_mac] $( [ "$CHECK" = 1 ] && echo "check against $REF_NAME" || echo refresh ): modes '$MODES', aspects '$ASPECTS'; work folder $TMP"

total=0; equal=0; changed=()
for mode in $MODES; do
  case "$mode" in 1|2|3|4|4b) ;; *) echo "error: mode '$mode' is not one of 1 2 3 4 4b" >&2; exit 64 ;; esac
  b120=0; [ "${mode%b}" != "$mode" ] && b120=1
  for ar in $ASPECTS; do
    case "$ar" in 0|1|2) ;; *) echo "error: aspect '$ar' is not 0, 1 or 2" >&2; exit 64 ;; esac
    uncrop=false; [ "$ar" != 0 ] && uncrop=true
    name="ffnx_manifest_l$mode"; [ "$ar" != 0 ] && name="${name}_ar$ar"
    rm -f "$TMP/m.json"
    set +e
    FF7_WATCHDOG=5 FF7_FFNX_MANIFEST="$TMP/m.json" FF7_BATTLE120="$b120" \
      FF7_FFNX_TOML_SET="ff7_fps_limiter=${mode%b};aspect_ratio=$ar;enable_uncrop=$uncrop" \
      bash "$ROOT/tools/run_headless_mac.sh" --ffnx > "$TMP/$name.run.txt" 2>&1
    rc=$?
    set -e
    log="$(sed -n 's/^\[run_headless_mac\] exit [0-9]*; log //p' "$TMP/$name.run.txt" | tail -n 1)"
    if [ "$rc" != 0 ]; then
      # The manifest needs FFNx's start-up patches, not the title fixture's cursor step, which can see a
      # double move at 90/120 FPS. A run that reached the title without a crash report is accepted, said here;
      # FF7_MANIFEST_STRICT=1 requires the whole title run to pass.
      if [ "${FF7_MANIFEST_STRICT:-0}" != 1 ] && grep -qF '[nx-test] title reached after' "$TMP/$name.run.txt" \
         && ! grep -qE 'SIGSEGV|SIGBUS' "$TMP/$name.run.txt"; then
        echo "[refresh_manifests_mac] mode $mode aspect $ar: the title was reached but the title run failed after it (exit $rc: $(sed -n 's/^\[run_headless_mac\] FAIL: //p' "$TMP/$name.run.txt" | tail -n 1)); accepted for the manifest (FF7_MANIFEST_STRICT=1 refuses)"
        kept="$(sed -n 's/^\[run_headless_mac\] --ffnx: .* run directories kept: //p' "$TMP/$name.run.txt" | tail -n 1)"
        case "$kept" in "$ROOT"/build/headless-mac-ffnx/run.*) rm -rf "$kept"; echo "[refresh_manifests_mac]   deleted its run directory $kept" ;; esac
      else
        echo "[refresh_manifests_mac] FAIL: mode $mode aspect $ar: the title run failed (exit $rc; $TMP/$name.run.txt, log ${log:-none})" >&2
        exit 1
      fi
    fi
    [ -s "$TMP/m.json" ] || { echo "[refresh_manifests_mac] FAIL: mode $mode aspect $ar: no manifest written (FF7_FFNX_MANIFEST; $TMP/$name.run.txt)" >&2; exit 1; }
    mv "$TMP/m.json" "$TMP/$name.json"
    total=$((total + 1))
    echo "[refresh_manifests_mac] mode $mode aspect $ar: $(grep -c '"offset"' "$TMP/$name.json") code writes + variants ($log)"
    set +e
    "$PY" -I "$ROOT/tools/manifest_compare.py" "$REF/$name.json" "$TMP/$name.json" > "$TMP/$name.compare.txt" 2>&1
    crc=$?
    set -e
    sed 's/^/[refresh_manifests_mac]   /' "$TMP/$name.compare.txt"
    case "$crc" in
      0) equal=$((equal + 1)) ;;
      1) changed+=("$name") ;;
      *) if [ "$CHECK" = 1 ] || [ -f "$M/$name.json" ]; then
           echo "[refresh_manifests_mac] FAIL: manifest_compare exit $crc on $name" >&2; exit 1
         fi
         changed+=("$name") ;;   # a refresh that adds a manifest the tree does not have yet
    esac
  done
done

echo "manifests: $equal of $total equal to $REF_NAME"
if [ "$CHECK" = 1 ]; then
  if [ "${#changed[@]}" -ne 0 ]; then
    echo "[refresh_manifests_mac] check: differ: ${changed[*]}; kept $TMP (manifests, runs, comparisons)"
    exit 1
  fi
  if [ "$KEEP" = 1 ]; then echo "[refresh_manifests_mac] --keep: kept $TMP"; else rm -rf "$TMP"; fi
  exit 0
fi
for name in "${changed[@]}"; do
  cp "$TMP/$name.json" "$M/$name.json"
  echo "[refresh_manifests_mac] wrote config/ffnx_manifests/$name.json"
done
if [ "$KEEP" = 1 ]; then echo "[refresh_manifests_mac] --keep: kept $TMP"; else rm -rf "$TMP"; fi
if [ "${#changed[@]}" -ne 0 ]; then
  echo "next: bash tools/lift_local.sh \"<install>\" (the manifests changed)"
fi
