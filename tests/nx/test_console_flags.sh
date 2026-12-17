#!/usr/bin/env bash
# The console's CPU flags reach every compile line of a Switch build (S1a Task 1). It reads the build's
# compile_commands.json (src/nx/CMakeLists.txt turns CMAKE_EXPORT_COMPILE_COMMANDS on), or with --ffmpeg the configure
# command FFmpeg's build recorded (S1a Task 5).
# Run by tools/nx_check.sh --full after tools/nx/build_switch1.sh --core.
# usage: bash tests/nx/test_console_flags.sh [--switch2] [--bringup]
#        bash tests/nx/test_console_flags.sh --ffmpeg switch1|switch2
#   default    build/nx1-core (tools/nx/build_switch1.sh --core, libnx): every line holds -march=armv8-a+crc+crypto and
#              -mtune=cortex-a57, none holds cortex-a78c, -D__SWITCH2__, an armv8.1 to armv8.9 or armv9 -march, +lse or
#              +rcpc (no Switch 2 or ARMv8.1+ instruction, no libounce-only code reaches a Switch 1 object: the A57 is
#              ARMv8.0)
#   --switch2  build/nx-core (tools/nx/build_switch2.sh --core, libounce): every line holds -mcpu=cortex-a78c and
#              -D__SWITCH2__
#   --bringup  the console's bring-up build instead (build/nx1-bringup or build/nx-bringup; build_switch*.sh --bringup)
#   --ffmpeg   build/ffmpeg-<console> (tools/build_ffmpeg_nx.sh --<console>): the configure command, the first line of
#              build/ffmpeg-<console>/build/ffbuild/config.log, follows the console's rule above; for switch1, FFmpeg's
#              config.h also enables none of its ARMv8.2+ kernels (dotprod, i8mm, eor3, SVE, SME)
# exit 0 = PASS and the line count; 1 = a FAIL line: a line breaks the rule (the first offending file is named), or no
# build (no compile_commands.json, config.log or, for --ffmpeg switch1, config.h)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
usage() { echo "usage: $0 [--switch2] [--bringup] | --ffmpeg switch1|switch2" >&2; exit 64; }
CONSOLE=switch1
MODE=core
while [ $# -gt 0 ]; do
  case "$1" in
    --switch2) CONSOLE=switch2 ;;
    --bringup) MODE=bringup ;;
    --ffmpeg)
      [ $# -ge 2 ] || usage
      case "$2" in switch1|switch2) CONSOLE="$2" ;; *) usage ;; esac
      MODE=ffmpeg
      shift ;;
    *) usage ;;
  esac
  shift
done
if [ "$MODE" = ffmpeg ]; then
  DB="$ROOT/build/ffmpeg-$CONSOLE/build/ffbuild/config.log"
  HINT="bash tools/build_ffmpeg_nx.sh --$CONSOLE"
elif [ "$CONSOLE" = switch2 ]; then
  DB="$ROOT/build/nx-$MODE/compile_commands.json"; HINT="bash tools/nx/build_switch2.sh --$MODE"
else
  DB="$ROOT/build/nx1-$MODE/compile_commands.json"; HINT="bash tools/nx/build_switch1.sh --$MODE"
fi
if [ ! -f "$DB" ]; then
  echo "FAIL: $DB not found (build it: $HINT)" >&2
  exit 1
fi
python3 -I - "$DB" "$CONSOLE" "$MODE" <<'EOF'
import json, os, re, shlex, sys
db, console, mode = sys.argv[1], sys.argv[2], sys.argv[3]
if mode == "ffmpeg":
    # configure writes "# <configure> <its arguments>" as config.log's first line
    with open(db, encoding="utf-8", errors="replace") as f:
        first = f.readline().rstrip("\n")
    if not first.startswith("# "):
        print(f"FAIL: {db}: its first line is not FFmpeg's configure command"); sys.exit(1)
    entries = [{"file": "FFmpeg's configure command", "command": first[2:]}]
else:
    entries = json.load(open(db))
if not entries:
    print(f"FAIL: {db} lists no compile line"); sys.exit(1)
# refuse: (what the message names, a regular expression)
if console == "switch2":
    need, refuse = ["-mcpu=cortex-a78c", "-D__SWITCH2__"], []
else:
    need = ["-march=armv8-a+crc+crypto", "-mtune=cortex-a57"]
    refuse = [("cortex-a78c", r"cortex-a78c"), ("-D__SWITCH2__", r"-D__SWITCH2__"),
              ("armv8.1-armv8.9", r"armv8\.[1-9]"), ("armv9", r"armv9"), ("+lse", r"\+lse"), ("+rcpc", r"\+rcpc")]
for e in entries:
    line = e["command"] if "command" in e else " ".join(shlex.quote(a) for a in e["arguments"])
    for s in need:
        if s not in line:
            print(f"FAIL ({console}): {e['file']}: no {s} on its compile line"); sys.exit(1)
    for name, rx in refuse:
        if re.search(rx, line):
            print(f"FAIL ({console}): {e['file']}: {name} on its compile line"); sys.exit(1)
extra = ""
if mode == "ffmpeg" and console == "switch1":
    # FFmpeg's ARMv8.2+ kernels, which it would pick at run time: none may be built for the A57
    config_h = os.path.join(os.path.dirname(os.path.dirname(db)), "config.h")
    if not os.path.isfile(config_h):   # a configure that stopped early: a FAIL line, not a traceback (S1a ledger M4)
        print(f"FAIL ({console}): {config_h} not found (FFmpeg's configure did not finish: bash tools/build_ffmpeg_nx.sh "
              f"--{console})"); sys.exit(1)
    text = open(config_h, encoding="utf-8").read()
    on = [m.group(1) for m in re.finditer(r"(?m)^#define HAVE_(DOTPROD|I8MM|EOR3|SVE|SVE2|SME|SME_I16I64|SME2) 1$", text)]
    if on:
        print(f"FAIL ({console}): {config_h}: FFmpeg builds its {', '.join(on)} kernels (ARMv8.2+)"); sys.exit(1)
    extra = "; config.h: no dotprod, i8mm, eor3, SVE or SME kernels"
what = "FFmpeg's configure command" if mode == "ffmpeg" else f"{len(entries)} compile lines, every one"
print(f"PASS ({console}{', ffmpeg' if mode == 'ffmpeg' else ''}): {what} with {' '.join(need)}"
      + (f", none with {' or '.join(n for n, _ in refuse)}" if refuse else "") + extra)
EOF
