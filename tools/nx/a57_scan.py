#!/usr/bin/env python3
"""The A57 check for a Switch 1 ELF or object (S1b pre-flight P2): no ARMv8.1+ instruction, which the Switch 1's
Cortex-A57 (ARMv8.0 with CRC and the crypto extension) would fault on.

usage: a57_scan.py <elf|.o|.a> [--objdump PATH]
  --objdump  default $DEVKITPRO/devkitA64/bin/aarch64-none-elf-objdump (DEVKITPRO defaults to /opt/devkitpro)

It runs `objdump -d` and reads the mnemonic column only: a symbol name in an operand (`bl ... <swprintf>`) is not an
instruction. The plan's first command grepped whole lines, so swprintf counted as swp. The set is the ARMv8.1 and later
instructions a compiler or a hand-written kernel can emit at EL0: LSE (cas*, casp*, ld<op>*, swp* and the st<op>*
aliases), RDMA, LOR, RCpc (ldapr*, ldapur*, stlur*), dot product and i8mm, BF16, FCMA, JSCVT, FHM, SHA3/SHA512/SM3/SM4,
pointer authentication outside the hint space (paciasp and the other hints are NOPs on the A57), FlagM, FRINTTS and MTE,
and any SVE/SME code (an operand naming a z register). Not covered, so a 0 says nothing about them: FP16 (the half
precision forms of fadd and the like share their mnemonics with ARMv8.0's), SB, MOPS (cpy*, set*), LS64 (ld64b, st64b*),
CSSC (abs, cnt, ctz, smax and umax on w and x registers) and WFxT (wfet, wfit). The compiler's -march=armv8-a+crc+crypto
keeps all of them out of the code we compile; only assembly and a prebuilt library could bring one. ARMv8.0's exclusives and acquire/release (ldxr, ldaxr, ldar,
stlr) are the A57's own.

stdout's first line is the count. Each hit goes to stderr with its address, its function and the instruction (the
first 20). Exit 0: none; 1: some; 2: the scan could not run (no file, objdump failed, or no instruction line read).

Callers: tools/nx/build_nx.sh (every Switch 1 ELF it links), and the kit gate and builder_e2e's Switch 1 runs (S1b
Tasks 6 and 7), which import scan_file.
"""
import os
import re
import subprocess
import sys
import tempfile

_ORD = r"(?:a|l|al)?"
PATTERNS = (
    # LSE (ARMv8.1): compare-and-swap, the load-op family and their st* aliases, swap
    rf"cas{_ORD}[bh]?", rf"casp{_ORD}",
    rf"ld(?:add|clr|eor|set|smax|smin|umax|umin){_ORD}[bh]?",
    r"st(?:add|clr|eor|set|smax|smin|umax|umin)l?[bh]?",
    rf"swp{_ORD}[bh]?",
    # RDMA (8.1), LOR (8.1)
    r"sqrdml[as]h", r"ldlar[bh]?", r"stllr[bh]?",
    # RCpc (8.3) and its unscaled forms (8.4)
    r"ldapr[bh]?", r"ldapur(?:[bh]|s[bhw])?", r"stlur[bh]?",
    # dot product (8.2), i8mm and BF16 (8.6), FHM (8.2), FCMA and JSCVT (8.3)
    r"[su]dot", r"usdot", r"sudot", r"[su]mmla", r"usmmla",
    r"bfdot", r"bfmmla", r"bfmlal[bt]", r"bfcvtn?2?", r"fmlal2?", r"fmlsl2?",
    r"fcmla", r"fcadd", r"fjcvtzs",
    # SHA3, SHA512, SM3, SM4 (8.2)
    r"eor3", r"bcax", r"rax1", r"xar", r"sha512(?:h2?|su[01])", r"sm3(?:ss1|tt[12][ab]|partw[12])", r"sm4e(?:key)?",
    # pointer authentication outside the hint space (8.3)
    r"(?:pac|aut)(?:[id][ab]|[id]z[ab])", r"pacga", r"xpac[id]", r"(?:ret|eret)a[ab]", r"bl?ra(?:[ab]|[ab]z)",
    r"ldra[ab]",
    # FlagM (8.4/8.5), FRINTTS (8.5), MTE (8.5)
    r"cfinv", r"rmif", r"setf(?:8|16)", r"axflag", r"xaflag", r"frint(?:32|64)[xz]",
    r"irg", r"gmi", r"subps?", r"addg", r"subg", r"ldgm?", r"stz?2?g", r"stz?gm",
)
ARMV81_PLUS = re.compile(r"(?:%s)" % "|".join(PATTERNS))
# SVE/SME: their mnemonics overlap ARMv8.0's (add, mov, ...), so an operand naming a z register (z0-z31, with an
# element size or an index) marks them
SVE_OPERAND = re.compile(r"(?<![\w.])z(?:[0-9]|[12][0-9]|3[01])(?:\.[bhsdq]|\[)")
# An instruction line, tab-separated: "  4002d0:", the raw word "d10083ff " (absent with --no-show-raw-insn), the
# mnemonic, then the operands (devkitA64's binutils)
ADDR = re.compile(r"^\s*[0-9a-f]+:$")
RAW = re.compile(r"^(?:[0-9a-f]{8}|(?:[0-9a-f]{2} ?)+) ?$")
FUNC = re.compile(r"^[0-9a-f]+ <(.+)>:$")


def objdump_default():
    return os.path.join(os.environ.get("DEVKITPRO") or "/opt/devkitpro", "devkitA64", "bin", "aarch64-none-elf-objdump")


def _scan(lines):
    """(hits, instructions read) of an objdump -d listing's lines; a hit is (address, function, mnemonic, operands)."""
    hits, func, seen = [], "?", 0
    known = {}   # mnemonic -> ARMv8.1+ (a game ELF has millions of lines but a few hundred mnemonics)
    for raw in lines:
        raw = raw.rstrip("\n")
        parts = raw.split("\t")
        if len(parts) < 2 or not ADDR.match(parts[0]):
            f = FUNC.match(raw)
            if f:
                func = f.group(1)
            continue
        i = 2 if len(parts) > 2 and RAW.match(parts[1]) else 1
        mnem = parts[i].strip()
        if not mnem or mnem.startswith("."):   # .word, .inst: data, or a word objdump could not decode
            continue
        seen += 1
        bad = known.get(mnem)
        if bad is None:
            bad = known[mnem] = ARMV81_PLUS.fullmatch(mnem) is not None
        ops = "\t".join(parts[i + 1:])
        if bad or ("z" in ops and SVE_OPERAND.search(ops.split("//")[0])):
            hits.append((parts[0].strip().rstrip(":"), func, mnem, ops))
    return hits, seen


def scan_text(text):
    """(count, hits) of an objdump -d listing; a hit is (address, function, mnemonic, operands)."""
    hits, _ = _scan(text.splitlines())
    return len(hits), hits


def scan_file(path, objdump=None):
    """(count, hits) for an ELF, object or archive; raises RuntimeError when it cannot be scanned."""
    if not os.path.isfile(path):
        raise RuntimeError(f"{path}: no such file")
    od = objdump or objdump_default()
    # streamed: a game ELF's listing is ~40 million lines (GBs); read as objdump writes it
    with tempfile.TemporaryFile() as errf:   # a file, not a pipe: objdump's stderr can never block it
        try:
            p = subprocess.Popen([od, "-d", path], stdout=subprocess.PIPE, stderr=errf, text=True, errors="replace",
                                 bufsize=1 << 20)
        except OSError as e:
            raise RuntimeError(f"objdump {od} could not run: {e}")
        with p:
            hits, seen = _scan(p.stdout)
        errf.seek(0)
        err = errf.read().decode(errors="replace")
    if p.returncode != 0:
        raise RuntimeError(f"objdump {od} -d {path} failed (exit {p.returncode}): {err.strip()[:300]}")
    if not seen:
        raise RuntimeError(f"{path}: objdump printed no instruction line (no code, or the listing's format changed)")
    return len(hits), hits


def main(argv):
    args, od = [], None
    it = iter(argv)
    for a in it:
        if a == "--objdump":
            od = next(it, None)
            if od is None:
                print("usage: a57_scan.py <elf|.o|.a> [--objdump PATH]", file=sys.stderr)
                return 64
        elif a.startswith("-"):
            print("usage: a57_scan.py <elf|.o|.a> [--objdump PATH]", file=sys.stderr)
            return 64
        else:
            args.append(a)
    if len(args) != 1:
        print("usage: a57_scan.py <elf|.o|.a> [--objdump PATH]", file=sys.stderr)
        return 64
    try:
        n, hits = scan_file(args[0], od)
    except RuntimeError as e:
        print(f"a57_scan: {e}", file=sys.stderr)
        return 2
    print(n)
    for addr, func, mnem, ops in hits[:20]:
        print(f"a57_scan: ARMv8.1+ at 0x{addr} <{func}>: {mnem} {ops}".rstrip(), file=sys.stderr)
    if len(hits) > 20:
        print(f"a57_scan: ... and {len(hits) - 20} more", file=sys.stderr)
    return 1 if n else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
