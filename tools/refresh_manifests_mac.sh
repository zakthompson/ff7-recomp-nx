#!/usr/bin/env bash
# Recollect FFNx's code-patch manifests (config/ffnx_manifests/ffnx_manifest_l<mode>[_ar2].json) on the
# Mac: one headless FFNx title run (tools/run_headless_mac.sh --ffnx) per FFNx frame-rate mode and
# aspect ratio, since FFNx installs its patches at start-up and they differ per combination. The Mac
# counterpart of upstream's Android refresh_manifests.sh (not in this fork): the same modes, aspects
# and file names.
#   mode 1 2 3 4   ff7_fps_limiter = <mode>, FF7_BATTLE120=0
#   mode 4b        ff7_fps_limiter = 4 with 120 FPS battles (FF7_BATTLE120=1: x8 battle patches, not x4)
#   aspect 0       aspect_ratio = 0, enable_uncrop = false   -> ffnx_manifest_l<mode>.json
#   aspect 2       aspect_ratio = 2, enable_uncrop = true    -> ffnx_manifest_l<mode>_ar2.json
# Each run gets FF7_FFNX_MANIFEST=<tmp>/m.json (src/host/ff7_crash.c: the watchdog thread writes it every
# FF7_WATCHDOG seconds; 5 here) and FF7_FFNX_TOML_SET for the three FFNx.toml keys. The runs are sequential
# (one heavy job at a time). Needed whenever FFNx's patches change (tools/ffnx_edit_android.py, FFNx updates).
# Never touches ffnx_manifest_worldmesh.json or hext_*.json.
#
# usage: bash tools/refresh_manifests_mac.sh [--check | --against DIR] [--keep] [modes = "1 2 3 4 4b"] [aspects = "0 2", of 0 2]
#   --check   collect into a temporary folder only and compare each manifest with the committed one
#             (tools/manifest_compare.py: as the lift sees them, stepped sites by declared variant, host-shim hook
#             targets masked: a shim VA moves with every rebuild):
#             "manifests: N of M equal to config/ffnx_manifests"; exit 1 on any difference (the temporary
#             folder is then kept, its path printed). Nothing is written.
#   --against DIR  the same, against the manifests in DIR (an earlier --keep folder) instead of the committed
#             ones. Mac collections are deterministic: a second collection compared with the first gives
#             "manifests: 10 of 10 equal to DIR". DIR must hold every manifest collected.
#   --keep    keep the temporary folder (manifests, runs, comparisons) even when everything is equal
#   (no --check/--against)  collect, then copy each manifest that differs over config/ffnx_manifests; when any
#             changed, prints the re-lift command (the lift reads the manifests).
# The committed set was refreshed with this script in M4a (6c69616); --check gives
# "manifests: 10 of 10 equal to config/ffnx_manifests" against it unless something besides shim VAs changed.
# A run must reach the title with no crash report (SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT) and no timeout (exit 142).
# One failure after the title is logged and accepted: the title fixture's cursor step alone (exit 3 with no
# "[nx-test] cursor" line, a double move at 90/120 FPS); any other is refused. FF7_MANIFEST_STRICT=1 requires the
# whole run to pass. Each fresh manifest is checked to be a manifest (compared with itself) before it is used.
# Aspects are 0 and 2 only (tools/lift_local.sh lifts every committed manifest); both lists are checked before any run.
# Needs the FFNx headless build (bash tools/build_headless_mac.sh --ffnx), game/ and build/shaders.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$ROOT/tools/env.sh"   # PY, back-burner caps (tools/caps.sh)
usage() { sed -n '/^# usage:/,/^# Needs the FFNx/p' "$0" >&2; exit 64; }
CHECK=0; KEEP=0
# Test seams (tests/nx/test_manifest_compare.py), never set otherwise: FF7_REFRESH_RUNNER replaces
# tools/run_headless_mac.sh, FF7_REFRESH_MANIFESTS the committed folder, FF7_REFRESH_WORK the parent of the work folder.
RUNNER="${FF7_REFRESH_RUNNER:-$ROOT/tools/run_headless_mac.sh}"
M="${FF7_REFRESH_MANIFESTS:-$ROOT/config/ffnx_manifests}"   # committed: FFNx's own patch bytes and offsets, no game bytes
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
# Both lists are checked before the first title run. Aspect 1 is refused: tools/lift_local.sh lifts every
# config/ffnx_manifests/*.json, so an _ar1 file would go into the lift.
[ -n "${MODES// /}" ] || { echo "error: no modes given" >&2; exit 64; }
[ -n "${ASPECTS// /}" ] || { echo "error: no aspects given" >&2; exit 64; }
for mode in $MODES; do
  case "$mode" in 1|2|3|4|4b) ;; *) echo "error: mode '$mode' is not one of 1 2 3 4 4b" >&2; exit 64 ;; esac
done
for ar in $ASPECTS; do
  case "$ar" in 0|2) ;; *) echo "error: aspect '$ar' is not 0 or 2 (tools/lift_local.sh lifts every manifest in config/ffnx_manifests)" >&2; exit 64 ;; esac
done

# cursor_step_only <run output>: the run failed only at the title fixture's cursor step -- the title was reached, the
# fixture exited 3 and logged no "[nx-test] cursor a -> b" line (a double move, seen at 90/120 FPS), and the runner's
# one FAIL line names nothing else. Otherwise prints why the failure is not accepted and returns 1. A crash report
# (SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT) or a timeout (exit 142) is never accepted.
cursor_step_only() {
  local f="$1" sig fails
  sig="$(grep -oE 'SIG(SEGV|BUS|ILL|FPE|ABRT)' "$f" | sort -u | tr '\n' ' ' || true)"
  [ -z "$sig" ] || { echo "crash report (${sig% })"; return 1; }
  if grep -qE '^\[run_headless_mac\] (exit 142;|timed out after)' "$f"; then echo "timed out (exit 142)"; return 1; fi
  grep -qF '[nx-test] title reached after' "$f" || { echo "the title was not reached"; return 1; }
  fails="$(sed -n 's/^\[run_headless_mac\] FAIL: //p' "$f")"
  [ "$fails" = "exit 3, not 0 no '[nx-test] cursor'" ] || { echo "not the cursor step alone: ${fails:-no FAIL line}"; return 1; }
}

WORK="${FF7_REFRESH_WORK:-$ROOT/build}"   # build/ is the store volume
mkdir -p "$WORK"
TMP="$(mktemp -d "$WORK/refresh-manifests.XXXXXX")"
echo "[refresh_manifests_mac] $( [ "$CHECK" = 1 ] && echo "check against $REF_NAME" || echo refresh ): modes '$MODES', aspects '$ASPECTS'; work folder $TMP"

total=0; equal=0; changed=()
for mode in $MODES; do
  b120=0; [ "${mode%b}" != "$mode" ] && b120=1
  for ar in $ASPECTS; do
    uncrop=false; [ "$ar" != 0 ] && uncrop=true
    name="ffnx_manifest_l$mode"; [ "$ar" != 0 ] && name="${name}_ar$ar"
    rm -f "$TMP/m.json"
    set +e
    FF7_WATCHDOG=5 FF7_FFNX_MANIFEST="$TMP/m.json" FF7_BATTLE120="$b120" \
      FF7_FFNX_TOML_SET="ff7_fps_limiter=${mode%b};aspect_ratio=$ar;enable_uncrop=$uncrop" \
      bash "$RUNNER" --ffnx > "$TMP/$name.run.txt" 2>&1
    rc=$?
    set -e
    log="$(sed -n 's/^\[run_headless_mac\] exit [0-9]*; log //p' "$TMP/$name.run.txt" | tail -n 1)"
    if [ "$rc" != 0 ]; then
      # The manifest needs FFNx's start-up patches, not the title fixture's cursor step, which can see a
      # double move at 90/120 FPS. A run whose only failure is that step is accepted, said here (cursor_step_only);
      # FF7_MANIFEST_STRICT=1 requires the whole title run to pass.
      why=""
      if [ "${FF7_MANIFEST_STRICT:-0}" = 1 ]; then why="FF7_MANIFEST_STRICT=1"; else why="$(cursor_step_only "$TMP/$name.run.txt")" || true; fi
      if [ -z "$why" ]; then
        echo "[refresh_manifests_mac] mode $mode aspect $ar: the title was reached but the title run failed after it (exit $rc: $(sed -n 's/^\[run_headless_mac\] FAIL: //p' "$TMP/$name.run.txt" | tail -n 1)); accepted for the manifest (FF7_MANIFEST_STRICT=1 refuses)"
        kept="$(sed -n 's/^\[run_headless_mac\] --ffnx: .* run directories kept: //p' "$TMP/$name.run.txt" | tail -n 1)"
        case "$kept" in "$ROOT"/build/headless-mac-ffnx/run.*) rm -rf "$kept"; echo "[refresh_manifests_mac]   deleted its run directory $kept" ;; esac
      else
        echo "[refresh_manifests_mac] FAIL: mode $mode aspect $ar: the title run failed (exit $rc: $why; $TMP/$name.run.txt, log ${log:-none})" >&2
        exit 1
      fi
    fi
    [ -s "$TMP/m.json" ] || { echo "[refresh_manifests_mac] FAIL: mode $mode aspect $ar: no manifest written (FF7_FFNX_MANIFEST; $TMP/$name.run.txt)" >&2; exit 1; }
    mv "$TMP/m.json" "$TMP/$name.json"
    # a malformed fresh manifest fails here, loudly, rather than being copied in as a new file
    if ! "$PY" -I "$ROOT/tools/manifest_compare.py" "$TMP/$name.json" "$TMP/$name.json" > "$TMP/$name.self.txt" 2>&1; then
      echo "[refresh_manifests_mac] FAIL: mode $mode aspect $ar: the fresh $name.json is not a manifest: $(tail -n 1 "$TMP/$name.self.txt") (kept $TMP)" >&2
      exit 1
    fi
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
