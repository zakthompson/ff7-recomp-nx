#!/usr/bin/env bash
# The console's CPU flags reach every compile line of a Switch core build (S1a Task 1). It reads the build's
# compile_commands.json (src/nx/CMakeLists.txt turns CMAKE_EXPORT_COMPILE_COMMANDS on).
# Run by tools/nx_check.sh --full after tools/nx/build_switch1.sh --core.
# usage: bash tests/nx/test_console_flags.sh [--switch2]
#   default    build/nx1-core (tools/nx/build_switch1.sh --core, libnx): every line holds -mtune=cortex-a57, none holds
#              cortex-a78c or -D__SWITCH2__ (no Switch 2 instruction or libounce-only code reaches a Switch 1 object)
#   --switch2  build/nx-core (tools/nx/build_switch2.sh --core, libounce): every line holds -mcpu=cortex-a78c and
#              -D__SWITCH2__
# exit 0 = PASS and the line count; 1 = a line breaks the rule (the first offending file is named) or no build
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
CONSOLE=switch1
for a in "$@"; do
  case "$a" in
    --switch2) CONSOLE=switch2 ;;
    *) echo "usage: $0 [--switch2]" >&2; exit 64 ;;
  esac
done
if [ "$CONSOLE" = switch2 ]; then DB="$ROOT/build/nx-core/compile_commands.json"; BUILD=build_switch2.sh
else DB="$ROOT/build/nx1-core/compile_commands.json"; BUILD=build_switch1.sh; fi
if [ ! -f "$DB" ]; then
  echo "FAIL: $DB not found (build it: bash tools/nx/$BUILD --core)" >&2
  exit 1
fi
python3 -I - "$DB" "$CONSOLE" <<'EOF'
import json, shlex, sys
db, console = sys.argv[1], sys.argv[2]
entries = json.load(open(db))
if not entries:
    print(f"FAIL: {db} lists no compile line"); sys.exit(1)
if console == "switch2":
    need, refuse = ["-mcpu=cortex-a78c", "-D__SWITCH2__"], []
else:
    need, refuse = ["-mtune=cortex-a57"], ["cortex-a78c", "-D__SWITCH2__"]
for e in entries:
    line = e["command"] if "command" in e else " ".join(shlex.quote(a) for a in e["arguments"])
    for s in need:
        if s not in line:
            print(f"FAIL ({console}): {e['file']}: no {s} on its compile line"); sys.exit(1)
    for s in refuse:
        if s in line:
            print(f"FAIL ({console}): {e['file']}: {s} on its compile line"); sys.exit(1)
print(f"PASS ({console}): {len(entries)} compile lines, every one with {' '.join(need)}"
      + (f", none with {' or '.join(refuse)}" if refuse else ""))
EOF
