#!/usr/bin/env bash
# The FFNx cast census: how many guest-address <-> host-pointer casts are left in FFNx's own
# sources (external/FFNx/src) and in the port (src/ffnx_port), the gate Tasks 5-7 of M2 drive
# to zero (docs/superpowers/plans/2026-12-02-nx-m2-switch2-boot.md; ruling M2-R5: two counts).
#
# What is counted, per file, each site once (a header's sites are counted once, not per TU):
#   - Apple clang, every translation unit of the ffnx target in base mode (the Mac/Switch
#     configuration of tools/build_headless_mac.sh --ffnx), -fsyntax-only with only
#     -Wint-to-pointer-cast -Wpointer-to-int-cast -Wvoid-pointer-to-int-cast on: a 32-bit guest
#     address used as a host pointer, or a host pointer squeezed into 32 bits;
#   - tools/lint_guest_casts.py's hex-literal-ptr rule over both trees: `(T *)0x9ADE28`, a game
#     address as a host pointer, which no compiler warning catches.
# A site is counted in the tree its file is in; one in another header (src/ffnx_bridge, ...)
# counts for the tree of the TU that reached it.
#
# Output: `census: ffnx=<n> port=<n>`, the top 20 files, and the whole per-file table in
# build/ffnx_census.txt. Compared with config/ffnx_cast_baseline.txt (`ffnx=<n> port=<n>`):
#   a count above its baseline fails (exit 1): new casts; once a baseline is 0, any cast fails;
#   a count below its baseline passes and says "lower the baseline" (so the gate keeps up).
# A TU that does not compile also fails (exit 1): the census would be short.
# usage: bash tools/ffnx_cast_census.sh       (macOS; configures build/ffnx-census, ~1 min)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$ROOT/tools/env.sh"
[ "$(uname -s)" = Darwin ] || { echo "error: macOS only (Apple clang)" >&2; exit 2; }
OUT="$ROOT/build/ffnx-census"
BASELINE="$ROOT/config/ffnx_cast_baseline.txt"

# Configure only: compile_commands.json gives each TU's exact flags. FF7_NO_GUEST: the lift is
# not needed to compile FFNx (nothing here builds).
cmake -S "$ROOT/tests/headless" -B "$OUT" -G Ninja \
  -DCMAKE_C_COMPILER="$HOST_CC" -DCMAKE_CXX_COMPILER="$HOST_CXX" \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo -DFF7_FLAT_MEMORY=OFF -DFF7_TRACE=OFF \
  -DFF7_HEADLESS_FFNX=ON -DFF7_NO_GUEST=ON -DCMAKE_EXPORT_COMPILE_COMMANDS=ON >"$OUT.configure.log" 2>&1 \
  || { echo "error: cmake configure failed (log: $OUT.configure.log)" >&2; tail -n 20 "$OUT.configure.log" >&2; exit 2; }

exec "$PY" -I - "$ROOT" "$OUT/compile_commands.json" "$BASELINE" "$ROOT/build/ffnx_census.txt" <<'PYEOF'
import collections, concurrent.futures, json, os, re, shlex, subprocess, sys

root, ccdb, baseline_path, table_path = sys.argv[1:5]
sys.path.insert(0, os.path.join(root, "tools"))
import lint_guest_casts as lint

# (tree, its directory as the repo names it, the real one: external/ is a link to the store volume)
TREES = [(name, d, os.path.realpath(os.path.join(root, d)))
         for name, d in (("ffnx", "external/FFNx/src"), ("port", "src/ffnx_port"))]
# other places a header may be, for display only
PLACES = [(d, os.path.realpath(os.path.join(root, d))) for d in ("external", "src", ".")]
FLAGS = ["-fsyntax-only", "-fno-color-diagnostics", "-fno-caret-diagnostics", "-ferror-limit=0",
         "-Wno-everything", "-Wint-to-pointer-cast", "-Wpointer-to-int-cast", "-Wvoid-pointer-to-int-cast",
         "-Wno-error", "-Wno-error=int-to-pointer-cast", "-Wno-error=pointer-to-int-cast"]
DIAG = re.compile(r"^(.+?):(\d+):(\d+): warning: .*\[-W(int-to-pointer-cast|int-to-void-pointer-cast|"
                  r"pointer-to-int-cast|void-pointer-to-int-cast)\]$")
ERROR = re.compile(r"^.+?:\d+:\d+: (?:fatal )?error: ")
KIND = {"int-to-pointer-cast": "int2ptr", "int-to-void-pointer-cast": "int2ptr",
        "pointer-to-int-cast": "ptr2int", "void-pointer-to-int-cast": "ptr2int"}


def tree_of(path):
    """(tree or None, the path as the repo names it)"""
    real = os.path.realpath(path)
    for name, d, top in TREES:
        if real.startswith(top + os.sep):
            return name, os.path.join(d, os.path.relpath(real, top))
    for d, top in PLACES:
        if real.startswith(top + os.sep):
            return None, os.path.normpath(os.path.join(d, os.path.relpath(real, top)))
    return None, real


def syntax_cmd(entry):
    args = shlex.split(entry["command"]) if "command" in entry else list(entry["arguments"])
    out, skip = [], 0
    for a in args:
        if skip:
            skip -= 1
            continue
        if a in ("-o", "-MT", "-MF"):
            skip = 1
            continue
        if a in ("-c", "-MD") or os.path.realpath(os.path.join(entry["directory"], a)) == os.path.realpath(entry["file"]):
            continue
        out.append(a)
    return out + FLAGS + [entry["file"]]


entries = [e for e in json.load(open(ccdb)) if "CMakeFiles/ffnx.dir/" in e.get("output", e.get("command", ""))]
tus = [(e, tree_of(e["file"])[0]) for e in entries]
tus = [(e, t) for e, t in tus if t]
if not tus:
    sys.exit("census: no ffnx translation units in " + ccdb)


def run(item):
    e, tree = item
    p = subprocess.run(syntax_cmd(e), cwd=e["directory"], capture_output=True, text=True)
    return e["file"], tree, p.returncode, p.stderr


sites = {}                         # (file, line, col, kind) -> tree it counts for
errors = []
with concurrent.futures.ThreadPoolExecutor(max_workers=int(os.environ.get("FF7NX_JOBS") or 0) or os.cpu_count() or 4) as ex:
    for tu, tu_tree, rc, err in ex.map(run, tus):
        n_errors = len(errors)
        for line in err.splitlines():
            m = DIAG.match(line)
            if m:
                f = os.path.realpath(os.path.join(os.path.dirname(tu), m.group(1)) if not os.path.isabs(m.group(1)) else m.group(1))
                tree, _ = tree_of(f)
                sites.setdefault((f, int(m.group(2)), int(m.group(3)), KIND[m.group(4)]), tree or tu_tree)
            elif ERROR.match(line):
                errors.append(line)
        if rc != 0 and len(errors) == n_errors:
            errors.append(f"{tu}: exit {rc}")
if errors:
    print(f"census: FAIL, {len(errors)} compile error(s); the census would be short:", file=sys.stderr)
    for line in errors[:40]:
        print("  " + line, file=sys.stderr)
    sys.exit(1)

# per file: [int2ptr, ptr2int, hex], and which tree it counts for
per_file = collections.defaultdict(lambda: [0, 0, 0])
file_tree = {}
for (f, _, _, kind), tree in sites.items():
    per_file[f][0 if kind == "int2ptr" else 1] += 1
    file_tree[f] = tree
for name, _, top in TREES:
    for path in lint.iter_files([top]):
        src = open(path, encoding="utf-8", errors="replace").read()
        n = sum(1 for _, rule, _ in lint.scan_findings(path, src) if rule == "hex-literal-ptr")
        if n:
            real = os.path.realpath(path)
            per_file[real][2] += n
            file_tree[real] = name

counts = {"ffnx": 0, "port": 0}
for f, c in per_file.items():
    counts[file_tree[f]] += sum(c)
rows = sorted(per_file.items(), key=lambda kv: (-sum(kv[1]), kv[0]))
rel = lambda f: tree_of(f)[1]
header = f"{'total':>6} {'int2ptr':>7} {'ptr2int':>7} {'hex':>4}  tree  file"
lines = [f"{sum(c):6d} {c[0]:7d} {c[1]:7d} {c[2]:4d}  {file_tree[f]:4}  {rel(f)}" for f, c in rows]
summary = f"census: ffnx={counts['ffnx']} port={counts['port']}"
os.makedirs(os.path.dirname(table_path), exist_ok=True)
with open(table_path, "w") as t:
    t.write(f"{summary}\n({len(tus)} translation units; clang -Wint-to-pointer-cast -Wpointer-to-int-cast "
            f"-Wvoid-pointer-to-int-cast, plus lint_guest_casts.py hex-literal-ptr)\n\n{header}\n")
    t.write("\n".join(lines) + "\n")
print(summary)
print(f"({len(tus)} translation units; per-file table: {os.path.relpath(table_path, root)})")
print(header)
print("\n".join(lines[:20]))

try:
    raw = open(baseline_path).read().strip()
    base = dict(kv.split("=", 1) for kv in raw.split())
    base = {k: int(base[k]) for k in ("ffnx", "port")}
except (OSError, ValueError, KeyError):
    print(f"census: FAIL, {os.path.relpath(baseline_path, root)} must hold one line `ffnx=<n> port=<n>`", file=sys.stderr)
    sys.exit(2)
fail = False
for k in ("ffnx", "port"):
    n, b = counts[k], base[k]
    if n > b:
        fail = True
        why = "the baseline is 0: no cast may come back" if b == 0 else "new casts (see the table)"
        print(f"census: FAIL {k}={n} is above its baseline {b}: {why}")
    elif n < b:
        print(f"census: {k}={n} is below its baseline {b}: lower the baseline ({os.path.relpath(baseline_path, root)})")
    else:
        print(f"census: {k}={n} at its baseline")
sys.exit(1 if fail else 0)
PYEOF
