#!/usr/bin/env bash
# The packaged window's --self-test, as the workflows run it (.github/actions/package, ci.yml, release.yml's macos-sign
# job). A program with a window has no console on Windows, so it writes its lines (PASS or FAIL and a check's name) to a
# file: they are printed here.
#
# usage: window_check.sh PROGRAM PLATFORM
#   PLATFORM  Qt's name for the platform the window must have opened on (windows, cocoa, xcb): the first line has it,
#             and another one, "offscreen" above all, would mean that the system's own was not tested
#   $WINDOW_CHECK_SECONDS  how long the program may take (default 180; its own checks give up well before)
# Exit codes: 0 every check passed, on PLATFORM; 1 not; 64 usage. No window is shown.
#
# A program without a console tells its last words in a message box on Windows, and waits for a click that nobody makes
# on a runner: Qt when it can't use the system's screen, PyInstaller when the program ends in an exception. So there is
# a limit, counted here because macOS has no `timeout`. It runs in macOS's bash 3.2, Git's on Windows and Linux's.
set -euo pipefail
[ $# -eq 2 ] || { echo "usage: window_check.sh PROGRAM PLATFORM" >&2; exit 64; }
[ -f "$1" ] || { echo "::error::there is no $1"; exit 1; }
limit=${WINDOW_CHECK_SECONDS:-180}
dir=$(mktemp -d "${RUNNER_TEMP:-${TMPDIR:-/tmp}}/window.XXXXXXXX")
trap 'rm -rf "$dir"' EXIT
result="$dir/result.txt"

# the process and all that descend from it, the youngest first
family() {
  local child
  for child in $(ps -A -o pid=,ppid= | awk -v parent="$1" '$2 == parent {print $1}'); do family "$child"; done
  echo "$1"
}

# the program and what it started. Git's bash numbers processes itself: /proc/<its number>/winpid has Windows' number
stop() {
  local windows
  if [ -r "/proc/$1/winpid" ]; then
    windows=$(cat "/proc/$1/winpid" 2>/dev/null) || true   # it may end by itself just now: then there is no number
    if [ -n "$windows" ]; then
      tasklist //V //FI "PID eq $windows" || true   # its last column is the title of a message box
      taskkill //F //T //PID "$windows" || true
    fi
    kill -KILL "$1" 2>/dev/null || true
  else
    # shellcheck disable=SC2046  # one argument per process
    kill -KILL $(family "$1") 2>/dev/null || true
  fi
}

"$1" --self-test "$result" &
program=$!
end=$((SECONDS + limit))
while kill -0 "$program" 2>/dev/null && [ "$SECONDS" -lt "$end" ]; do sleep 1; done
if kill -0 "$program" 2>/dev/null; then
  [ ! -f "$result" ] || cat "$result"
  stop "$program"
  echo "::error::the window's self-test did not end within $limit seconds and was stopped; the lines above, if any," \
    "are what it had written. On Windows a message box may have been open: Qt shows one when it can't use the" \
    "system's screen ($2), PyInstaller one for an error that the program didn't catch"
  exit 1
fi
code=0
wait "$program" || code=$?
[ ! -f "$result" ] || cat "$result"
if [ ! -s "$result" ]; then
  echo "::error::the window's self-test ended with no line written (exit code $code). On macOS and Linux Qt ends the" \
    "program like this when it can't use the system's screen ($2)"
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
