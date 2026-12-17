#!/usr/bin/env bash
# The builder end to end (M4a Task 10; LLVM since the release MVP's Task 5): builder/ff7nx_build.py on the real FF7
# install, the console's newest engine kit and the release's LLVM (tools/nx/fetch_llvm.py into
# $FF7_NX_STORE/llvm/<version>, given as --llvm), twice, with --console, in build/builder-e2e-<console>/ (gitignored;
# started afresh each time). It stops at the first unmet expectation:
#   1. run 1: exit 0, the kit line names the console (`kit: version <V> for the Switch 1 (`), the toolchain line
#      (LLVM, clang and ld.lld from that folder; no $DEVKITPRO in the builder's environment), `lift: done`, `compile: N compiled, 0 reused` (N = the lift's recomp_*.c files), the NRO, and
#      the guest objects in the link (the map names the lift's recomp_dispatch.o and recomp_0100.o);
#   2. the lift is deterministic: it equals the in-tree generated/recomp (same exe, same manifests), file by file,
#      lift_stats.json aside (it holds the lift's time);
#   3. -g changes no instructions: recomp_0100.c compiled with and without -g has the same allocated sections; every
#      non-.text one (.rodata, ...) has equal bytes and relocations (offset, type, symbol, addend); each .text.* (of
#      -ffunction-sections) has the same size, the same multiset of 4-byte instruction words and the same multiset of
#      relocations (type, symbol, addend). Clang's scheduler may order a few functions' instructions differently with
#      debug info (R25), so the order, and with it the relocation offsets, may differ;
#   4. run 2: exit 0, `lift: cached`, `compile: 0 compiled, N reused`, and run 1's `.text sha256` (save states
#      survive a rebuild);
#      the NRO holds the launcher's romfs (nro_has_romfs: the NRO header's asset section, ASET, with a non-zero romfs
#      size) and its link map names the kit's link/runtime.o (the launcher is inside it); tests/nx/test_exit_path_guard.py's
#      ELF check (as build_switch2.sh makes it) runs on the ELF the builder linked, so a player's build is covered too;
#      on switch1, tools/nx/a57_scan.py on that ELF prints 0 (no ARMv8.1+ instruction: S1b P2, as build_nx.sh scans
#      its own);
#   5. the staged tree: sd-seed/ff7-recomp-nx/game/FFNx.toml exists, sd/ff7-recomp-nx/game/FFNx.toml doesn't; the
#      shaders staged are the console's set only (*.gles.* or *.vk.*), and out/.staged says `console: <console>`.
# usage: bash tools/nx/builder_e2e.sh [--console switch1|switch2]   (default switch2)
#   FF7_INSTALL  the FF7 Steam folder (no default: the environment or tools/env.local.sh)
#   the kit: the newest build/kit/kit-<console>-*.zip (bash tools/nx/build_kit.sh [--console switch1])
#   LLVM_ARCHIVE  optional: an already downloaded LLVM release archive for fetch_llvm.py --archive (else it downloads;
#                 nothing is fetched when $FF7_NX_STORE/llvm/<version> holds it already)
# A heavy job (a full guest compile, ~800 files at $FF7NX_JOBS): run it alone. No FTP.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
CONSOLE=switch2   # the shell's name for it (FF7NX_CONSOLE is the console's FTP address: tools/env.sh)
while [ $# -gt 0 ]; do
  case "$1" in
    --console) CONSOLE="${2:-}"; shift; [ $# -gt 0 ] && shift ;;
    *) echo "usage: bash tools/nx/builder_e2e.sh [--console switch1|switch2]" >&2; exit 64 ;;
  esac
done
case "$CONSOLE" in
  switch1) TITLE="Switch 1"; TAG=".gles." ;;
  switch2) TITLE="Switch 2"; TAG=".vk." ;;
  *) echo "usage: bash tools/nx/builder_e2e.sh [--console switch1|switch2] (not '$CONSOLE')" >&2; exit 64 ;;
esac
. "$ROOT/tools/env.sh"   # caps (FF7NX_JOBS, background QoS) and $PY
fail() { echo "[e2e] FAIL: $*" >&2; exit 1; }
[ -n "${FF7_INSTALL:-}" ] || fail "FF7_INSTALL is not set (the FF7 Steam install: tools/env.local.sh or the environment)"
[ -n "${FF7_NX_STORE:-}" ] || fail "FF7_NX_STORE is not set (tools/env.local.sh or the environment; the LLVM goes there)"
[ -d "$FF7_INSTALL" ] || fail "no FF7 install at $FF7_INSTALL (set FF7_INSTALL)"
KIT="$(ls -t "$ROOT"/build/kit/kit-"$CONSOLE"-*.zip 2>/dev/null | head -n 1 || true)"
[ -n "$KIT" ] || fail "no kit-$CONSOLE-*.zip in build/kit (bash tools/nx/build_kit.sh --console $CONSOLE)"
[ -d "$ROOT/generated/recomp" ] || fail "no generated/recomp to compare the lift with (bash tools/lift_local.sh \"$FF7_INSTALL\")"
# the exit-path guard's ELF check reads devkitA64's nm through $DEVKITPRO; the builder runs without it (env -u), as a
# player's shell would: it needs no devkitPro
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
LLVM_VERSION="$("$PY" -I -c 'import json, sys; print(json.load(open(sys.argv[1]))["version"])' "$ROOT/tools/release/llvm.json")"
LLVM="$FF7_NX_STORE/llvm/$LLVM_VERSION"
"$PY" -I "$ROOT/tools/nx/fetch_llvm.py" --dest "$LLVM" ${LLVM_ARCHIVE:+--archive "$LLVM_ARCHIVE"} \
  || fail "LLVM $LLVM_VERSION could not be fetched into $LLVM"
E2E="$ROOT/build/builder-e2e-$CONSOLE"
OUT="$E2E/out"
WORK="$OUT/.work"
rm -rf "$E2E"
mkdir -p "$E2E"
echo "[e2e] console $CONSOLE; kit $KIT; install $FF7_INSTALL; LLVM $LLVM; in $E2E; FF7NX_JOBS=$FF7NX_JOBS"

build() {   # build <log>: the builder, its output to the terminal and <log>; sets RC and SECS
  local t0
  t0=$(date +%s)
  set +e
  env -u DEVKITPRO -u FF7NX_LLVM "$PY" "$ROOT/builder/ff7nx_build.py" --console "$CONSOLE" --kit "$KIT" \
    --ff7 "$FF7_INSTALL" --out "$OUT" --llvm "$LLVM" 2>&1 | tee "$1"
  RC=${PIPESTATUS[0]}
  set -e
  SECS=$(( $(date +%s) - t0 ))
}
has() { grep -q -- "$1" "$2"; }     # a pattern (the builder's log lines)
hasf() { grep -qF -- "$1" "$2"; }   # a fixed string (a path)
text_sha() { sed -n 's/^\[builder\] link: .*, \.text sha256 \([0-9a-f]*\)$/\1/p' "$1"; }

# ---- 1. run 1 ----
build "$E2E/run1.log"
RUN1=$SECS
[ "$RC" = 0 ] || fail "run 1 exited $RC (see $E2E/run1.log)"
has "^\[builder\] kit: version .* for the $TITLE (" "$E2E/run1.log" || fail "run 1: the kit line does not name the $TITLE"
hasf "[builder] toolchain: LLVM $LLVM_VERSION (clang, ld.lld) from $LLVM" "$E2E/run1.log" \
  || fail "run 1: no 'toolchain: LLVM $LLVM_VERSION (clang, ld.lld) from $LLVM' line"
RECOMP="$(sed -n 's/^\[builder\] lift: done in [0-9]*s (\(.*\))$/\1/p' "$E2E/run1.log")"
[ -n "$RECOMP" ] && [ -d "$RECOMP" ] || fail "run 1: no 'lift: done' line naming the lift"
N=$(find "$RECOMP" -maxdepth 1 -name 'recomp_*.c' | wc -l | tr -d ' ')
has "^\[builder\] compile: $N compiled, 0 reused in " "$E2E/run1.log" || fail "run 1: not 'compile: $N compiled, 0 reused'"
NRO="$OUT/sd/switch/ff7-recomp-nx/ff7-recomp-nx.nro"
[ -s "$NRO" ] || fail "run 1: no NRO at $NRO"
MAP="$WORK/ff7-recomp-nx.map"
OBJ="$(sed -n 's/^\[builder\] compile: .* jobs (.*), objects in \(.*\)$/\1/p' "$E2E/run1.log")"
for o in recomp_dispatch.o recomp_0100.o; do
  hasf "$OBJ/$o" "$MAP" || fail "run 1: the link map $MAP does not name the guest object $OBJ/$o"
done
hasf "/link/runtime.o" "$MAP" || fail "run 1: the link map $MAP does not name the kit's link/runtime.o"
# nro_has_romfs: the launcher's romfs (M4b-R29): the NRO header's size field (0x18) is where the asset section ASET
# starts; its romfs {offset, size} sits at +0x28, after the version, the icon and the NACP
"$PY" -I - "$NRO" <<'PYEOF' || fail "run 1: the NRO holds no romfs (nro_has_romfs)"
import struct, sys
b = open(sys.argv[1], "rb").read()
assert b[0x10:0x14] == b"NRO0", "not an NRO"
end, = struct.unpack_from("<I", b, 0x18)
assert b[end:end + 4] == b"ASET", "no ASET asset section"
off, size = struct.unpack_from("<QQ", b, end + 0x28)
assert size > 0 and end + off + size <= len(b), f"romfs size {size}"
print(f"[e2e] nro_has_romfs: ASET romfs {size} bytes")
PYEOF
# the console-safety guard on the ELF a player's build links, the check build_switch2.sh makes on its own: a diagnostic
# build once broke KaiHEN until a reboot (nothing may be added after atexit). The builder keeps the ELF in its work dir.
"$PY" -I "$ROOT/tests/nx/test_exit_path_guard.py" "$WORK/ff7-recomp-nx.elf" \
  || fail "run 1: the exit-path guard refused the player's ELF $WORK/ff7-recomp-nx.elf"
if [ "$CONSOLE" = switch1 ]; then   # S1b P2: the A57 has no ARMv8.1+ instruction; the shared scanner, as build_nx.sh
  A57="$("$PY" -I "$ROOT/tools/nx/a57_scan.py" "$WORK/ff7-recomp-nx.elf")" \
    || fail "run 1: the A57 scan of $WORK/ff7-recomp-nx.elf: ${A57:-no count} ARMv8.1+ instruction(s), or it could not run"
  [ "$A57" = 0 ] || fail "run 1: the A57 scan of the player's ELF printed $A57, not 0"
  echo "[e2e] A57 scan of the player's ELF: 0 ARMv8.1+ instructions"
fi
SHA1=$(text_sha "$E2E/run1.log")
echo "[e2e] run 1: exit 0 in ${RUN1}s; lift done; $N compiled, 0 reused; NRO $(wc -c < "$NRO" | tr -d ' ') bytes; .text sha256 $SHA1"

# ---- 2. the lift is deterministic ----
"$PY" - "$RECOMP" "$ROOT/generated/recomp" <<'EOF' || fail "the lift differs from the in-tree generated/recomp: if that predates the manifests or the lifter, re-run bash tools/lift_local.sh \"$FF7_INSTALL\" and this check"
import hashlib, os, sys
SKIP = {"lift_stats.json"}   # the lift's counts and its time
def tree(d):
    return {n: hashlib.sha256(open(os.path.join(d, n), "rb").read()).hexdigest()
            for n in sorted(os.listdir(d)) if n not in SKIP and os.path.isfile(os.path.join(d, n))}
a, b = tree(sys.argv[1]), tree(sys.argv[2])
if a != b:
    diff = sorted(n for n in set(a) | set(b) if a.get(n) != b.get(n))
    print(f"[e2e] {len(diff)} files differ, e.g. {', '.join(diff[:8])}", file=sys.stderr)
    sys.exit(1)
h = hashlib.sha256("".join(f"{n} {s}\n" for n, s in a.items()).encode()).hexdigest()
print(f"[e2e] lift equals the in-tree lift ({len(a)} files, tree sha256 {h[:16]}; lift_stats.json aside)")
EOF

# ---- 3. -g changes no instructions ----
"$PY" - "$ROOT/builder" "$KIT" "$WORK" "$RECOMP" "$E2E/gcheck" "$LLVM" <<'EOF' || fail "-g changes recomp_0100.c's instructions"
import os, struct, subprocess, sys
sys.path.insert(0, sys.argv[1])
from ff7nx.kit import compile_cmd, open_kit
from ff7nx.toolchain import find_toolchain
kit, tc = open_kit(sys.argv[2], sys.argv[3]), find_toolchain({}, sys.argv[6])
gen, out = sys.argv[4], sys.argv[5]
os.makedirs(out, exist_ok=True)
src = os.path.join(gen, "recomp_0100.c")

def elf(path):
    """{allocated section: (bytes, [(offset, type, symbol, addend)])} of an ELF64 little-endian object."""
    b = open(path, "rb").read()
    assert b[:4] == b"\x7fELF" and b[4] == 2 and b[5] == 1, path
    shoff, = struct.unpack_from("<Q", b, 0x28)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", b, 0x3A)
    sh = [struct.unpack_from("<IIQQQQIIQQ", b, shoff + i * shentsize) for i in range(shnum)]
    def cstr(off):
        return b[off:b.index(b"\0", off)].decode()
    names = [cstr(sh[shstrndx][4] + h[0]) for h in sh]
    symtab = next(i for i, h in enumerate(sh) if h[1] == 2)
    so, ss, strtab = sh[symtab][4], sh[symtab][5], sh[sh[symtab][6]][4]
    syms = []
    for off in range(so, so + ss, 24):
        st_name, st_info, _o, st_shndx, _v, _s = struct.unpack_from("<IBBHQQ", b, off)
        syms.append(names[st_shndx] if (st_info & 0xF) == 3 else cstr(strtab + st_name))   # STT_SECTION: its name
    out = {}
    for i, h in enumerate(sh):
        if h[2] & 2:   # SHF_ALLOC
            data = b"" if h[1] == 8 else b[h[4]:h[4] + h[5]]   # SHT_NOBITS: size only
            out[names[i]] = [data, h[5], []]
    for h in sh:
        if h[1] == 4 and names[h[7]] in out:   # SHT_RELA for an allocated section
            for off in range(h[4], h[4] + h[5], 24):
                r_off, r_info, r_add = struct.unpack_from("<QQq", b, off)
                out[names[h[7]]][2].append((r_off, r_info & 0xFFFFFFFF, syms[r_info >> 32], r_add))
    return out

got = {}
for debug in (False, True):
    obj = os.path.join(out, f"recomp_0100.{'g' if debug else 'nog'}.o")
    cmd = compile_cmd(kit, tc, gen, src, obj, debug)
    assert ("-g" in cmd) == debug
    subprocess.run(cmd, check=True)
    got[debug] = elf(obj)
a, b = got[False], got[True]
from collections import Counter
bad = sorted(set(a) ^ set(b))   # sections only one build has
reordered = 0
for n in sorted(set(a) & set(b)):
    (da, sa, ra), (db, sb, rb) = a[n], b[n]
    if not n.startswith(".text"):
        if (da, sa, ra) != (db, sb, rb):
            bad.append(n)
        continue
    wa = Counter(struct.unpack(f"<{len(da) // 4}I", da)) if len(da) % 4 == 0 else None
    wb = Counter(struct.unpack(f"<{len(db) // 4}I", db)) if len(db) % 4 == 0 else None
    ka = Counter((t, s, ad) for _o, t, s, ad in ra)
    kb = Counter((t, s, ad) for _o, t, s, ad in rb)
    if sa != sb or wa is None or wa != wb or ka != kb:
        bad.append(n)
    elif (da, ra) != (db, rb):
        reordered += 1
if bad:
    print(f"[e2e] -g changes {len(bad)} sections' size, words or relocations: {', '.join(bad[:8])}", file=sys.stderr)
    sys.exit(1)
text = {n: v for n, v in a.items() if n.startswith(".text")}
print(f"[e2e] -g changes no instructions: recomp_0100.c's {len(a)} allocated sections ({len(text)} .text*, "
      f"{sum(v[1] for v in text.values())} bytes of code, {sum(len(v[2]) for v in a.values())} relocations); "
      f"{reordered} .text sections reordered by clang, same instructions")
EOF

# ---- 4. run 2 ----
build "$E2E/run2.log"
RUN2=$SECS
[ "$RC" = 0 ] || fail "run 2 exited $RC (see $E2E/run2.log)"
has "^\[builder\] lift: cached" "$E2E/run2.log" || fail "run 2: the lift was not cached"
has "^\[builder\] compile: 0 compiled, $N reused in " "$E2E/run2.log" || fail "run 2: not 'compile: 0 compiled, $N reused'"
SHA2=$(text_sha "$E2E/run2.log")
[ -n "$SHA1" ] && [ "$SHA1" = "$SHA2" ] || fail "run 2's .text sha256 $SHA2 is not run 1's $SHA1"
echo "[e2e] run 2: exit 0 in ${RUN2}s; lift cached; 0 compiled, $N reused; the same .text sha256"

# ---- 5. the staged tree ----
[ -f "$OUT/sd-seed/ff7-recomp-nx/game/FFNx.toml" ] || fail "no sd-seed/ff7-recomp-nx/game/FFNx.toml"
[ ! -e "$OUT/sd/ff7-recomp-nx/game/FFNx.toml" ] || fail "sd/ff7-recomp-nx/game/FFNx.toml exists (it is seed-only)"
OTHER="$(ls "$OUT/sd/ff7-recomp-nx/game/shaders" | grep -vF -- "$TAG" || true)"
[ -z "$OTHER" ] || fail "sd/ff7-recomp-nx/game/shaders holds shaders not the $TITLE's ($TAG): $(echo "$OTHER" | head -n 3)"
grep -qx "console: $CONSOLE" "$OUT/.staged" || fail "$OUT/.staged does not say console: $CONSOLE"
echo "[e2e] staged: FFNx.toml under sd-seed/ only; the $TITLE's shaders ($TAG) only; .staged console: $CONSOLE"
echo "[e2e] PASS ($CONSOLE: run 1 ${RUN1}s, run 2 ${RUN2}s)"
