#!/usr/bin/env bash
# The packaged window's --self-test, as the workflows run it (.github/actions/package, release.yml's macos-sign job).
# A program with a window has no console on Windows, so it writes its lines (PASS or FAIL and a check's name) to a file:
# they are printed here.
#
# usage: window_check.sh PROGRAM PLATFORM
#   PLATFORM  Qt's name for the platform the window must have opened on (windows, cocoa, xcb): the first line has it,
#             and another one, "offscreen" above all, would mean that the system's own was not tested
# Exit codes: 0 every check passed, on PLATFORM; 1 not; 64 usage. No window is shown.
set -euo pipefail
[ $# -eq 2 ] || { echo "usage: window_check.sh PROGRAM PLATFORM" >&2; exit 64; }
[ -f "$1" ] || { echo "::error::there is no $1"; exit 1; }
dir=$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/window.XXXXXXXX")
trap 'rm -rf "$dir"' EXIT
result="$dir/result.txt"
code=0
"$1" --self-test "$result" || code=$?
[ ! -f "$result" ] || cat "$result"
if [ ! -s "$result" ]; then
  echo "::error::the window's self-test ended with no line written (exit code $code). Qt ends the program at once" \
    "when it can't use the system's screen ($2)"
  exit 1
fi
if [ "$code" -ne 0 ] || grep -q '^FAIL' "$result"; then
  echo "::error::the window's self-test failed (exit code $code): its FAIL line says why; without one, the program" \
    "ended in the middle"
  exit 1
fi
if ! grep -Fq "PASS the window opens ($2)" "$result"; then
  echo "::error::the window did not open on the system's own platform, $2: the first line names the one it used"
  exit 1
fi
