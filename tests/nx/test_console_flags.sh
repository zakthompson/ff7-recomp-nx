#!/usr/bin/env bash
# The console's CPU flags reach every compile line of a Switch build (S1a Task 1). It reads the build's
# compile_commands.json (src/nx/CMakeLists.txt turns CMAKE_EXPORT_COMPILE_COMMANDS on).
# Run by tools/nx_check.sh --full after tools/nx/build_switch1.sh --core.
# usage: bash tests/nx/test_console_flags.sh [--switch2] [--bringup]
#   default    build/nx1-core (tools/nx/build_switch1.sh --core, libnx): every line holds -march=armv8-a+crc+crypto and
#              -mtune=cortex-a57, none holds cortex-a78c, -D__SWITCH2__, an armv8.1 to armv8.9 -march, +lse or +rcpc
#              (no Switch 2 or ARMv8.1+ instruction, no libounce-only code reaches a Switch 1 object: the A57 is ARMv8.0)
#   --switch2  build/nx-core (tools/nx/build_switch2.sh --core, libounce): every line holds -mcpu=cortex-a78c and
#              -D__SWITCH2__
#   --bringup  the console's bring-up build instead (build/nx1-bringup or build/nx-bringup; build_switch*.sh --bringup)
# exit 0 = PASS and the line count; 1 = a line breaks the rule (the first offending file is named) or no build
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
CONSOLE=switch1
MODE=core
for a in "$@"; do
  case "$a" in
    --switch2) CONSOLE=switch2 ;;
    --bringup) MODE=bringup ;;
    *) echo "usage: $0 [--switch2] [--bringup]" >&2; exit 64 ;;
  esac
done
if [ "$CONSOLE" = switch2 ]; then DB="$ROOT/build/nx-$MODE/compile_commands.json"; BUILD=build_switch2.sh
else DB="$ROOT/build/nx1-$MODE/compile_commands.json"; BUILD=build_switch1.sh; fi
if [ ! -f "$DB" ]; then
  echo "FAIL: $DB not found (build it: bash tools/nx/$BUILD --$MODE)" >&2
  exit 1
fi
python3 -I - "$DB" "$CONSOLE" <<'EOF'
import json, re, shlex, sys
db, console = sys.argv[1], sys.argv[2]
entries = json.load(open(db))
if not entries:
    print(f"FAIL: {db} lists no compile line"); sys.exit(1)
# refuse: (what the message names, a regular expression)
if console == "switch2":
    need, refuse = ["-mcpu=cortex-a78c", "-D__SWITCH2__"], []
else:
    need = ["-march=armv8-a+crc+crypto", "-mtune=cortex-a57"]
    refuse = [("cortex-a78c", r"cortex-a78c"), ("-D__SWITCH2__", r"-D__SWITCH2__"),
              ("armv8.1-armv8.9", r"armv8\.[1-9]"), ("+lse", r"\+lse"), ("+rcpc", r"\+rcpc")]
for e in entries:
    line = e["command"] if "command" in e else " ".join(shlex.quote(a) for a in e["arguments"])
    for s in need:
        if s not in line:
            print(f"FAIL ({console}): {e['file']}: no {s} on its compile line"); sys.exit(1)
    for name, rx in refuse:
        if re.search(rx, line):
            print(f"FAIL ({console}): {e['file']}: {name} on its compile line"); sys.exit(1)
print(f"PASS ({console}): {len(entries)} compile lines, every one with {' '.join(need)}"
      + (f", none with {' or '.join(n for n, _ in refuse)}" if refuse else ""))
EOF
