#!/usr/bin/env bash
# Run the macOS headless runner (tools/build_headless_mac.sh) on game/ and keep its log: the local
# regression run for engine changes. Copies nothing; the game is read from game/ in place.
# The run ends at the first gap the port has not filled (today: the graphics-driver stub stop,
# exit 93 "gfx::lock -- not ported yet"); a crash report (SIGSEGV/SIGBUS) is a regression.
# usage: bash tools/run_headless_mac.sh [--trace] [extra args to ff7_headless]
#   --trace          run build/headless-mac-trace (the entry-ring build) instead
# Environment (passed through to the runner):
#   FF7_GUEST_BASE   host address of the guest window, hex (default 0x10000000000 = 1 TB; macOS
#                    arm64 refuses reservations at about 4-480 GB). Must be above 4 GB.
#   FF7_WATCHDOG     period of the sampling profile of the lifted code, seconds (src/host/ff7_crash.c;
#                    default 60): a hung run prints where it spends its time
#   FF7_RUN_TIMEOUT  wall-clock limit in seconds (default 300); a run killed by it exits 142 (SIGALRM)
#   FF7_SAVESTATE_TEST=1  save-state relocation test at the stop point (src/host/ff7_savestate.c):
#                    no slot 99 yet -> save it; slot 99 present -> load it and verify its checksum.
#                    rm build/headless-mac/savestates/slot99.* to start over.
#   FF7_SAVESTATE_DIR    where save states go (default here: build/headless-mac/savestates)
# Log: logs/headless-mac-N.log (N = the next free number). Exit status: the runner's.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$(dirname "${BASH_SOURCE[0]}")/env.sh"
BIN="$ROOT/build/headless-mac/ff7_headless"
if [ "${1:-}" = "--trace" ]; then BIN="$ROOT/build/headless-mac-trace/ff7_headless"; shift; fi
[ -x "$BIN" ] || { echo "error: $BIN not built (bash tools/build_headless_mac.sh)" >&2; exit 1; }
[ -f "$ROOT/game/ff7_en.exe" ] || { echo "error: game/ff7_en.exe missing (see game/README.md)" >&2; exit 1; }

# logs/ (gitignored) lives on the store volume like build/.
if [ ! -e "$ROOT/logs" ]; then mkdir -p "$FF7_NX_STORE/logs"; ln -s "$FF7_NX_STORE/logs" "$ROOT/logs"; fi
n=1; while [ -e "$ROOT/logs/headless-mac-$n.log" ]; do n=$((n + 1)); done
LOG="$ROOT/logs/headless-mac-$n.log"

export FF7_GUEST_BASE="${FF7_GUEST_BASE:-0x10000000000}"
export FF7_WATCHDOG="${FF7_WATCHDOG:-60}"
export FF7_SAVESTATE_DIR="${FF7_SAVESTATE_DIR:-$(dirname "$BIN")/savestates}"
TIMEOUT="${FF7_RUN_TIMEOUT:-300}"
{
  echo "[run_headless_mac] $(date '+%Y-%m-%d %H:%M:%S') $BIN"
  echo "[run_headless_mac] FF7_GUEST_BASE=$FF7_GUEST_BASE FF7_WATCHDOG=$FF7_WATCHDOG FF7_SAVESTATE_TEST=${FF7_SAVESTATE_TEST:-} FF7_SAVESTATE_DIR=$FF7_SAVESTATE_DIR"
} | tee "$LOG"
set +e
perl -e 'alarm shift @ARGV; exec @ARGV or die "exec: $!"' "$TIMEOUT" "$BIN" "$ROOT/game" "$@" 2>&1 | tee -a "$LOG"
rc=${PIPESTATUS[0]}
set -e
echo "[run_headless_mac] exit $rc; log $LOG" | tee -a "$LOG"
exit "$rc"
