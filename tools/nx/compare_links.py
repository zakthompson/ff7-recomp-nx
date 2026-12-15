#!/usr/bin/env python3
"""The go/no-go for the release's link (spec section 6.4.1): link the same game objects twice, with today's devkitA64
g++ link and with the kit's runtime block + ld.lld, and show the two ELFs are the same program.

usage: compare_links.py --objs DIR --block DIR --old-kit DIR --ld PATH --objdump PATH --out DIR
                        [--devkitpro DIR] [--ref-elf ELF --ref-map MAP]

  --objs     the game objects (*.o, linked in name order, as the builder's guest.rsp lists them)
  --block    tools/nx/make_runtime_block.py's output (runtime.o, module_name.o, switch.ld, final.args, WRAPPED)
  --old-kit  an unpacked kit of today's format (link.args, rt/): the reference link
  --ld       the new link's linker (ld.lld, or Arm GNU ld as the fallback)
  --objdump  llvm-objdump
  --out      ref/ and new/ (each ff7-recomp-nx.elf and .map), guest.rsp, report.md
  --ref-elf, --ref-map  an existing reference link of exactly these objects and this kit (skips relinking it)

The checks (each PASS or FAIL; a difference is allowed only where its mechanism is named and its size accounted for):
  1 alloc sections: sizes equal, or the difference accounted for byte by byte (dynamic sections; every input section
    and every other piece of linker output equal, apart from veneers/thunks in code; every gap between map entries
    smaller than the alignment of the entry after it; merged constant pools with the same contents; dead LSDAs; GOT
    slots; .eh_frame by check 9)
  2 defined function and object symbols: the same names, sizes and types; binding changes only hidden -> local; the
    --undefined=<sym> roots defined; the weak/weak pairs' definitions equal; every relocated pointer (RELR) the same
  3 the exit path's code (nx_exit.o's functions, every __wrap_*, exit, _exit, abort, __libnx_exit, __appExit,
    userAppExit, main), disassembled and normalised, identical
  4 every bl/b to exit, _exit, abort, threadCreate, threadClose or pthread_create is inside the matching __wrap_*, in
    both; the same calls to the six and their __wrap_s; no game object references one of the six
  5 no symbol is strongly defined both by a game object and by runtime.o
  6 .nx-module-name byte-equal; __nx_dynamic reads exactly DT_RELA/RELASZ/RELR/RELRSZ and in both links they point
    at the real .rela.dyn/.relr.dyn; ref's RELA relocations RELATIVE and made by new too; no PLT or JUMP_SLOT; the
    pre-init arrays the same size; only then may the tag sets differ (R14)
  7 TLS: .tdata/.tbss sizes, the TLS block's start, size and alignment, the runtime's __tls_align, STT_TLS values and
    every TP-relative offset as the code encodes it
  8 tests/nx/test_exit_path_guard.py <new elf> passes
  9 .eh_frame: ends in one zero terminator, the frame_dummy registration starts at .eh_frame, the same CIEs and FDEs
  10 the linker script's boundary symbols (the runtime's by name) and every NOTYPE symbol both links define mark the
    same place (an output section's start or end, or a place in an input section); the MOD0 header's words point at
    the same places, its other words the same bytes
Exit codes: 0 PASS; 1 FAIL (or a link or tool failed).
"""
import argparse
import bisect
import collections
import glob
import os
import re
import struct
import subprocess
import sys
import time
from dataclasses import dataclass, field

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "builder"))
from ff7nx import kitformat as kf  # noqa: E402
from ff7nx.elf import read_elf  # noqa: E402
from ff7nx.kit import substitute  # noqa: E402
from ff7nx.link import write_rsp  # noqa: E402

BASE = "ff7-recomp-nx"
GUARD = os.path.join(ROOT, "tests", "nx", "test_exit_path_guard.py")
WRAPPED = ("exit", "_exit", "abort", "threadCreate", "threadClose", "pthread_create")
EXIT_FUNCS = ("exit", "_exit", "abort", "__libnx_exit", "__appExit", "userAppExit", "main")

SHF_ALLOC, SHF_EXECINSTR, SHF_TLS = 0x2, 0x4, 0x400
SHT_NOBITS, SHT_RELA = 8, 4
STT_NOTYPE, STT_OBJECT, STT_FUNC, STT_TLS = 0, 1, 2, 6
STB_LOCAL, STB_GLOBAL, STB_WEAK = 0, 1, 2
STV_INTERNAL, STV_HIDDEN = 1, 2
SHN_LORESERVE = 0xff00
PT_LOAD, PT_TLS = 1, 7

DT_NAMES = {0: "NULL", 4: "HASH", 5: "STRTAB", 6: "SYMTAB", 7: "RELA", 8: "RELASZ", 9: "RELAENT", 10: "STRSZ",
            11: "SYMENT", 12: "INIT", 13: "FINI", 21: "DEBUG", 24: "BIND_NOW", 25: "INIT_ARRAY", 26: "FINI_ARRAY",
            27: "INIT_ARRAYSZ", 28: "FINI_ARRAYSZ", 30: "FLAGS", 32: "PREINIT_ARRAY", 33: "PREINIT_ARRAYSZ",
            35: "RELRSZ", 36: "RELR", 37: "RELRENT", 0x6ffffef5: "GNU_HASH", 0x6ffffffb: "FLAGS_1"}
DT_RELA, DT_RELASZ, DT_RELRSZ, DT_RELR = 7, 8, 35, 36
# libounce's crt0 relocates the NRO with __nx_dynamic, which reads these tags and no others (check 6 confirms it from
# __nx_dynamic's code in both ELFs). Nothing else on the console reads .dynamic: there is no dynamic linker.
LOADER_TAGS = (DT_RELA, DT_RELASZ, DT_RELRSZ, DT_RELR)

# Sections whose size is the dynamic linking metadata's, with the one-line reason a difference is allowed.
DYNAMIC_REASONS = {
    ".dynamic": "the DT_ tags; check 6 compares the ones the loader reads",
    ".dynsym": "GNU ld exports the .text and .data section symbols, ld.lld none; nothing binds dynamic symbols "
               "(no dynamic linker; __nx_dynamic reads only RELA/RELR)",
    ".dynstr": "the dynamic symbols' names",
    ".hash": "the SysV hash table of .dynsym, sized by it",
    ".gnu.hash": "ld.lld also writes a GNU hash table of .dynsym; nothing reads it",
    ".relr.dyn": "the relative relocations; check 2 compares every relocated pointer",
    ".rela.dyn": "the RELA relocations; check 2 compares every relocated pointer",
}

TLS_LE = {549: "hi12", 550: "lo12", 551: "lo12"} | {n: "lo12" for n in range(552, 560)} | {570: "lo12", 571: "lo12"}
TLS_IE = {541: "page", 542: "lo12"}
TLS_TCB = 16   # AArch64 TLS variant 1: the thread pointer is 16 bytes before the TLS block (aligned to the block's)


def log(msg):
    print("compare_links: " + msg, flush=True)


class CompareError(Exception):
    """A link or a tool failed: no verdict."""


# ---- llvm-objdump text ----

@dataclass
class Func:
    name: str
    addr: int
    insns: list   # (addr, mnemonic, operands)


_HEADER = re.compile(r"^([0-9a-f]+) <(.+)>:\s*$")
_ADDR = re.compile(r"^\s*([0-9a-f]+):")
_TARGET = re.compile(r"\b0x([0-9a-f]+) <([^>]*)>")


def _insn(line):
    """(addr, mnemonic, operands) of an `llvm-objdump -d` instruction line, or None. objdump's own // comment goes."""
    m = _ADDR.match(line)
    if not m:
        return None
    parts = line.rstrip("\n").split("\t")
    if len(parts) < 2 or not parts[1].strip():
        return None
    ops = parts[2] if len(parts) > 2 else ""
    if len(parts) > 3:
        ops = "\t".join(parts[2:])
    ops = re.sub(r"\s*//.*$", "", ops).strip()
    return int(m.group(1), 16), parts[1].strip(), ops


def parse_objdump(text):
    """The functions of `llvm-objdump -d` output: one Func per `<name>:` header, its instruction lines in order."""
    out = []
    for line in text.splitlines():
        h = _HEADER.match(line)
        if h:
            out.append(Func(h.group(2), int(h.group(1), 16), []))
            continue
        if out:
            i = _insn(line)
            if i:
                out[-1].insns.append(i)
    return out


_BRANCH = re.compile(r"^(b|bl|b\.\w+|cbn?z|tbn?z)$")
_STORE = re.compile(r"^(st|cmp$|cmn$|tst$|ret$|br$|blr$|b$|bl$|b\.|cbn?z$|tbn?z$|nop$|prfm$|dmb$|dsb$|isb$|hint$)")
_ADD_PAGE = re.compile(r"^((?:x|w)\d+|sp), (x\d+|sp), #0x([0-9a-f]+)$")
_ZERO_HI = re.compile(r"^(x\d+|sp), (x\d+|sp), #0x0, lsl #12$")
_MEM = re.compile(r"^(.*)\[(x\d+|sp)(?:, #(-?0x[0-9a-f]+))?\](.*)$")


def _xreg(r):
    return "x" + r[1:] if r[:1] in ("w", "x") and r[1:].isdigit() else r


def normalise(insns, ctx=None):
    """A function's instructions as layout-free text, and notes for each equivalence used.

    - A PC-relative target (`0x... <sym+off>`) becomes `<label>`: ctx.label(addr) with a ctx, objdump's annotation
      without one. A branch through a linker veneer or thunk (ctx.branch_target) becomes a branch to its target
      ("via <veneer>").
    - adrp's page is dropped (`adrp xN, <page>`); the add or load/store that completes it names the address it forms:
      `addr xD, <label>` for an add, `ldr ..., [xN, <label>]` for a load or store. A 64-bit ldr from a GOT slot
      (ctx.got_slot) is the same as an add of the slot's target: `addr xD, <label>` ("GOT load of ..."), which is what
      ld.lld's GOT relaxation turns the pair into.
    - `nop; adr xD, <target>` is ld.lld's relaxation of `adrp xD; add xD, xD, :lo12:target`: the same two lines
      ("adrp+add as nop+adr").
    - `add xN, xN, #0, lsl #12` changes nothing: `nop` ("add #0 as nop"; ld.lld writes a nop for a zero TPREL_HI12).
    Immediates that are not addresses are kept."""
    pages, out, notes = {}, [], []
    label = ctx.label if ctx else None
    for k, (_addr, mnem, ops) in enumerate(insns):
        if mnem == "nop" and k + 1 < len(insns) and insns[k + 1][1] == "adr":
            rd = insns[k + 1][2].partition(", ")[0]
            out.append(f"adrp {rd}, <page>")
            notes.append("adrp+add as nop+adr")
            continue
        if mnem == "adr" and k and insns[k - 1][1] == "nop":
            rd, _, rest = ops.partition(", ")
            m = _TARGET.match(rest)
            a = int(m.group(1), 16)
            out.append(f"addr {rd}, <{label(a) if label else m.group(2)}>")
            pages.pop(_xreg(rd), None)
            continue
        if mnem == "adrp":
            rd, _, rest = ops.partition(", ")
            m = re.match(r"0x([0-9a-f]+)", rest)
            pages[_xreg(rd)] = int(m.group(1), 16) if m else None
            out.append(f"adrp {rd}, <page>")
            continue
        m = _ZERO_HI.match(ops)
        if mnem == "add" and m and m.group(1) == m.group(2):
            out.append("nop")
            notes.append("add #0 as nop")
            continue
        m = _ADD_PAGE.match(ops)
        if mnem == "add" and m and pages.get(m.group(2)) is not None:
            a = pages[m.group(2)] + int(m.group(3), 16)
            if _xreg(m.group(1)) != m.group(2):
                pages.pop(_xreg(m.group(1)), None)
            else:
                pages.pop(m.group(2), None)
            out.append(f"addr {m.group(1)}, <{label(a) if label else hex(a)}>")
            continue
        m = _MEM.match(ops)
        if m and pages.get(m.group(2)) is not None and not m.group(4).startswith("!"):
            a = pages[m.group(2)] + int(m.group(3) or "0x0", 16)
            first = m.group(1).split(",")[0].strip()
            slot = ctx.got_slot(a) if ctx and mnem == "ldr" and first.startswith("x") else None
            if slot is not None:
                lab = label(slot)
                out.append(f"addr {first}, <{lab}>")
                notes.append(f"GOT load of {lab}")
            else:
                out.append(f"{mnem} {m.group(1)}[{m.group(2)}, <{label(a) if label else hex(a)}>]{m.group(4)}")
            if not _STORE.match(mnem):
                for r in m.group(1).split(","):
                    pages.pop(_xreg(r.strip()), None)
            continue

        def target(t):
            a = int(t.group(1), 16)
            if ctx and _BRANCH.match(mnem):
                a2, via = ctx.branch_target(a)
                if via:
                    notes.append(f"via {via}")
                    a = a2
            return "<" + (label(a) if label else t.group(2)) + ">"

        ops = _TARGET.sub(target, ops)
        if not _STORE.match(mnem) and ops:
            pages.pop(_xreg(ops.split(",")[0].strip()), None)
        out.append(f"{mnem} {ops}".strip())
    return out, notes


def scan_branches(lines):
    """(function header, site, mnemonic, target) for every `b`/`bl` with an immediate target in `llvm-objdump -d`
    lines (an iterator: the whole .text is streamed, not held)."""
    func = None
    for line in lines:
        if not line:
            continue
        if line[0] != " ":
            h = _HEADER.match(line)
            if h:
                func = h.group(2)
            continue
        if "\tb" not in line:
            continue
        parts = line.split("\t")
        if len(parts) < 3 or parts[1] not in ("b", "bl"):
            continue
        t = parts[2].split(" ", 1)[0]
        if t.startswith("0x"):
            yield func, int(line.split(":", 1)[0], 16), parts[1], int(t, 16)


# ---- link maps (GNU ld and ld.lld) ----

@dataclass
class MapEntry:
    name: str   # the input section's name
    addr: int
    size: int
    file: str   # the input file ("linker stubs" / "<internal>" for the linker's own)
    align: int = 0   # ld.lld's Align column (GNU ld's map has none)


@dataclass
class LinkMap:
    kind: str                                         # "gnu" or "lld"
    outputs: dict = field(default_factory=dict)       # output section -> (addr, size)
    inputs: dict = field(default_factory=lambda: collections.defaultdict(list))   # output section -> [MapEntry]


_SCRIPT_DATA = ("BYTE", "SHORT", "LONG", "QUAD", "SQUAD", "FILL")
_POOL = re.compile(r"\.(str(\d+)\.\d+|cst(\d+))$")


def linker_made(e):
    """The linker's own input (veneers, thunks, synthetic sections) or the script's data, not an input file's."""
    return e.file in ("linker stubs", "<internal>") or e.name.split("(")[0] in _SCRIPT_DATA


STUBS = (".text.stub", ".text.thunk")   # GNU ld's veneers, ld.lld's thunks


def padding(entries, start, size, align, extent=None):
    """The padding of an output section at start (size bytes, aligned align) around its map entries: (bytes, problems).
    Each gap, from the section's start to the first entry and between entries, must be smaller than the alignment of
    the entry after it (ld.lld's Align column, or the largest power of two its address allows where the map has none);
    the tail after the last entry smaller than the section's alignment. A larger gap is bytes the map does not
    account for, not padding. extent(entry), when given, is the bytes an entry occupies if more than the map's size
    says (GNU ld's stub section: see _stub_extent)."""
    pos, total, bad = start, 0, []
    for e in sorted((e for e in entries if e.size), key=lambda e: e.addr):
        gap = e.addr - pos
        bound = e.align or (e.addr & -e.addr) or 1 << 64
        if gap < 0:
            if e.addr + e.size > pos:
                bad.append(f"{e.name} at {e.addr:#x} overlaps what precedes it")
            continue
        if gap >= bound:
            bad.append(f"a gap of {gap:#x} before {e.name} at {e.addr:#x} (aligned {bound})")
        total += gap
        pos = e.addr + (extent(e) if extent else e.size)
    tail = start + size - pos
    if tail < 0 or tail >= max(align, 1):
        bad.append(f"a tail of {tail:#x} after the last input (the section is aligned {align})")
    return total + max(tail, 0), bad


def is_pool(name):
    """A mergeable constant pool's name: .str<char size>.<align> or .cst<size>."""
    return bool(_POOL.search(name))


def _gnu_map(text):
    m, cur, pend, out_pend = LinkMap("gnu"), None, None, None
    lines = text.splitlines()
    try:
        start = lines.index("Linker script and memory map") + 1
    except ValueError:
        raise CompareError("a GNU ld map without its memory map") from None
    two = re.compile(r"^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)(?:\s+(\S.*?))?\s*$")
    for line in lines[start:]:
        if line and not line[0].isspace():
            g = re.match(r"^(\S+)(?:\s+0x([0-9a-f]+)\s+0x([0-9a-f]+))?", line)
            cur, pend, out_pend = None, None, None
            if g.group(2):
                cur = g.group(1)
                m.outputs[cur] = (int(g.group(2), 16), int(g.group(3), 16))
            elif g.group(1).startswith("."):
                out_pend = g.group(1)
            continue
        if out_pend:
            g = two.match(line)
            if g:
                cur = out_pend
                m.outputs[cur] = (int(g.group(1), 16), int(g.group(2), 16))
            out_pend = None
            continue
        if cur is None:
            continue
        g = re.match(r"^ (\S+)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)(?:\s+(\S.*?))?\s*$", line)
        if g:
            pend = None
            if g.group(1) != "*fill*":
                m.inputs[cur].append(MapEntry(g.group(1), int(g.group(2), 16), int(g.group(3), 16),
                                              g.group(4) or ""))
            continue
        g = re.match(r"^ (\S+)\s*$", line)
        if g and not line.startswith(" *"):
            pend = g.group(1)
            continue
        g = two.match(line)
        if g and pend:
            m.inputs[cur].append(MapEntry(pend, int(g.group(1), 16), int(g.group(2), 16), g.group(3) or ""))
        pend = None
    return m


def _lld_map(text):
    m, cur = LinkMap("lld"), None
    row = re.compile(r"^\s*([0-9a-f]+)\s+[0-9a-f]+\s+([0-9a-f]+)\s+(\d+) (.*)$")
    for line in text.splitlines()[1:]:
        g = row.match(line)
        if not g:
            continue
        addr, size, align, rest = int(g.group(1), 16), int(g.group(2), 16), int(g.group(3)), g.group(4)
        indent = len(rest) - len(rest.lstrip(" "))
        body = rest.strip()
        if indent == 0:
            if "=" not in body and "(" not in body:
                cur = body
                m.outputs[cur] = (addr, size)
            continue
        if indent != 8 or cur is None:
            continue
        f = re.match(r"^(.*):\((.*)\)$", body)
        if f:
            m.inputs[cur].append(MapEntry(f.group(2), addr, size, f.group(1), align))
        elif body.split("(")[0] in _SCRIPT_DATA:
            m.inputs[cur].append(MapEntry(body, addr, size, "<script>", align))
    return m


def parse_map(text):
    """A GNU ld (-Map) or ld.lld (-Map) link map: the output sections and their input sections, in order."""
    return _lld_map(text) if text.lstrip().startswith("VMA") else _gnu_map(text)


def pool_items(data, name):
    """The distinct constants of a merged pool: NUL-terminated strings of its character size (terminator dropped), or
    its fixed-size constants."""
    g = _POOL.search(name)
    if g.group(3):
        n = int(g.group(3))
        return {bytes(data[i:i + n]) for i in range(0, len(data) - n + 1, n)}
    n, zero, out, cur = int(g.group(2)), b"\0" * int(g.group(2)), set(), bytearray()
    for i in range(0, len(data) - n + 1, n):
        unit = data[i:i + n]
        if unit == zero:
            out.add(bytes(cur))
            cur = bytearray()
        else:
            cur += unit
    return out


# ---- .eh_frame ----

@dataclass
class Cie:
    off: int
    length: int
    aug: str
    fde_enc: int
    lsda_enc: int
    shape: tuple   # what does not depend on layout: aug, alignment factors, return register, initial instructions


@dataclass
class Fde:
    off: int
    length: int
    cie: int
    pc: int
    range: int
    lsda: object   # its address, or None
    insns: bytes   # the CFA program without its trailing DW_CFA_nop padding


@dataclass
class EhFrame:
    cies: dict
    fdes: list
    terminators: list   # offsets of zero length words


def _uleb(d, o):
    r = s = 0
    while True:
        b = d[o]
        o += 1
        r |= (b & 0x7f) << s
        s += 7
        if not b & 0x80:
            return r, o


def _sleb(d, o):
    r = s = 0
    while True:
        b = d[o]
        o += 1
        r |= (b & 0x7f) << s
        s += 7
        if not b & 0x80:
            return (r - (1 << s) if b & 0x40 else r), o


def _encoded(d, o, enc, base):
    """A DW_EH_PE-encoded pointer at d[o] (d's first byte at address base): (value, next offset)."""
    fmt = enc & 0x0f
    size = {0x00: 8, 0x02: 2, 0x03: 4, 0x04: 8, 0x0a: 2, 0x0b: 4, 0x0c: 8}.get(fmt)
    if size is None:
        raise CompareError(f".eh_frame: pointer encoding {enc:#x} is not handled")
    signed = fmt & 0x08
    v = int.from_bytes(d[o:o + size], "little", signed=bool(signed))
    if enc & 0x70 == 0x10:   # pcrel
        v = (v + base + o) & 0xffffffffffffffff
    return v, o + size


def walk_eh_frame(d, base):
    """The CIEs, FDEs and zero terminators of an .eh_frame section's bytes d at address base."""
    eh, off = EhFrame({}, [], []), 0
    while off + 4 <= len(d):
        ln = struct.unpack_from("<I", d, off)[0]
        if ln == 0:
            eh.terminators.append(off)
            off += 4
            continue
        if ln == 0xffffffff:
            raise CompareError(".eh_frame: a 64-bit record is not handled")
        end = off + 4 + ln
        cid = struct.unpack_from("<I", d, off + 4)[0]
        if cid == 0:
            o = off + 9
            z = d.index(b"\0", o)
            aug = d[o:z].decode("ascii", "replace")
            o = z + 1
            ca, o = _uleb(d, o)
            da, o = _sleb(d, o)
            ra, o = (d[o], o + 1) if d[off + 8] == 1 else _uleb(d, o)
            fde_enc, lsda_enc, pers = 0, 0xff, None
            if aug.startswith("z"):
                _alen, o = _uleb(d, o)
                for c in aug[1:]:
                    if c == "R":
                        fde_enc, o = d[o], o + 1
                    elif c == "L":
                        lsda_enc, o = d[o], o + 1
                    elif c == "P":
                        pe = d[o]
                        pers, o = _encoded(d, o + 1, pe, base)
                    elif c in "SB":
                        continue
                    else:
                        raise CompareError(f".eh_frame: CIE augmentation {aug!r} is not handled")
            eh.cies[off] = Cie(off, ln, aug, fde_enc, lsda_enc,
                               (aug, ca, da, ra, fde_enc, lsda_enc, pers is not None, bytes(d[o:end]).rstrip(b"\0")))
        else:
            cie = eh.cies.get(off + 4 - cid)
            if cie is None:
                raise CompareError(f".eh_frame: the FDE at {off:#x} names no CIE before it")
            pc, o = _encoded(d, off + 8, cie.fde_enc, base)
            rng, o = _encoded(d, o, cie.fde_enc & 0x0f, base)
            lsda = None
            if cie.aug.startswith("z"):
                alen, o = _uleb(d, o)
                if "L" in cie.aug and cie.lsda_enc != 0xff:
                    lsda, _ = _encoded(d, o, cie.lsda_enc, base)
                    if lsda == 0:
                        lsda = None
                o += alen
            eh.fdes.append(Fde(off, ln, cie.off, pc, rng, lsda, bytes(d[o:end]).rstrip(b"\0")))
        off = end
    return eh


# ---- instruction words ----

def decode(w):
    """What a TLS access's instruction word encodes: (kind, immediate). kind is add (the immediate after its shift),
    ldst (the scaled unsigned offset), movz/movk (the 16 bits at their position), adrp (the page offset), nop, other."""
    if w == 0xd503201f:
        return "nop", 0
    if w & 0x7f800000 == 0x11000000:   # ADD (immediate), 32/64-bit
        return "add", ((w >> 10) & 0xfff) << (12 if w & (1 << 22) else 0)
    if w & 0x7f800000 == 0x52800000:
        return "movz", ((w >> 5) & 0xffff) << (16 * ((w >> 21) & 3))
    if w & 0x7f800000 == 0x72800000:
        return "movk", ((w >> 5) & 0xffff) << (16 * ((w >> 21) & 3))
    if w & 0x3b000000 == 0x39000000:   # LDR/STR (unsigned immediate), integer
        return "ldst", ((w >> 10) & 0xfff) << (w >> 30)
    if w & 0x9f000000 == 0x90000000:
        imm = ((w >> 29) & 3) | (((w >> 5) & 0x7ffff) << 2)
        return "adrp", (imm - (1 << 21) if imm & (1 << 20) else imm) << 12
    return "other", w


def _text(b):
    """A constant's bytes as a quoted UTF-8 string, or hex."""
    try:
        t = b.decode("utf-8")
    except UnicodeDecodeError:
        return b.hex()
    return '"' + t + '"' if all(c >= " " or c in "\t\n\r" for c in t) else b.hex()


def _sext(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


# ---- a linked ELF ----

def _visibilities(elf):
    """st_other & 3 for each symbol, in elf.symbols() order."""
    tab = next((s for s in elf.sections if s.type == 2), None)
    if tab is None:
        return []
    return [elf.raw[tab.offset + n * 24 + 5] & 3 for n in range(1, tab.size // 24)]


_VENEER = re.compile(r"(_veneer$|^__AArch64\w*Thunk_)")


class Link:
    """A linked ELF, read once: its sections, symbols, and labels for addresses that do not depend on layout."""

    def __init__(self, path, link_map=None):
        self.path, self.map = path, link_map
        self.elf = read_elf(path)
        self.sections = [s for s in self.elf.sections if s.flags & SHF_ALLOC]
        # .tbss has an address but no memory of its own (it overlaps what follows it): left out
        self.mem = sorted((s for s in self.sections if s.size and not (s.flags & SHF_TLS and s.type == SHT_NOBITS)),
                          key=lambda s: s.addr)
        self._mem_at = [s.addr for s in self.mem]
        self.syms = self.elf.symbols()
        self.vis = _visibilities(self.elf)
        self.by_name = collections.defaultdict(list)
        for s in self.syms:
            if s.shndx and s.shndx < SHN_LORESERVE:
                self.by_name[s.name].append(s)
        self.veneers = {}   # veneer address -> (target address, veneer name)
        for s in self.syms:
            if s.type == STT_FUNC and s.shndx and _VENEER.search(s.name):
                t = self._veneer_target(s.value)
                if t is not None:
                    self.veneers[s.value] = (t, s.name)
        self._cand = []
        self._pools = self._inputs = None

    def section(self, name):
        return self.elf.section(name)

    def section_at(self, addr):
        i = bisect.bisect_right(self._mem_at, addr) - 1
        if i >= 0 and addr < self.mem[i].addr + self.mem[i].size:
            return self.mem[i]
        return None

    def read(self, addr, n):
        s = self.section_at(addr)
        if s is None:
            raise CompareError(f"{self.path}: {addr:#x} is in no section")
        if s.type == SHT_NOBITS:
            return bytes(n)
        o = s.offset + addr - s.addr
        return self.elf.raw[o:o + n]

    def u32(self, addr):
        return struct.unpack("<I", self.read(addr, 4))[0]

    def u64(self, addr):
        return struct.unpack("<Q", self.read(addr, 8))[0]

    def _veneer_target(self, a):
        """The destination of a veneer or thunk at a: `b target`, or `adrp x16; add x16, x16; br x16`."""
        w = self.u32(a)
        if w & 0xfc000000 == 0x14000000:
            return a + 4 * _sext(w & 0x3ffffff, 26)
        k, page = decode(w)
        if k == "adrp" and w & 0x1f == 16:
            w2, w3 = self.u32(a + 4), self.u32(a + 8)
            k2, lo = decode(w2)
            if k2 == "add" and w2 & 0x3ff == (16 << 5) | 16 and w3 == 0xd61f0200:
                return (a & ~0xfff) + page + lo
        return None

    def index(self, names):
        """Label addresses only by names in names (the symbols both links have, so neither picks a name the other
        lacks)."""
        cand = [s for s in self.syms
                if s.shndx and s.shndx < SHN_LORESERVE and s.type in (STT_NOTYPE, STT_OBJECT, STT_FUNC)
                and s.name and not s.name.startswith("$") and s.name in names]
        cand.sort(key=lambda s: s.value)
        self._cand, self._vals, self._ends, top = cand, [s.value for s in cand], [], 0
        for s in cand:
            top = max(top, s.value + s.size)
            self._ends.append(top)

    def _covering(self, addr):
        i = bisect.bisect_right(self._vals, addr) - 1
        best, steps = None, 0
        while i >= 0 and (self._ends[i] > addr or self._vals[i] == addr) and steps < 50000:
            s = self._cand[i]
            if s.value <= addr < s.value + s.size or (s.size == 0 and s.value == addr):
                key = (s.size == 0, s.size, s.type == STT_NOTYPE, s.name)
                if best is None or key < best[0]:
                    best = (key, s)
            i -= 1
            steps += 1
        return best[1] if best else None

    def label(self, addr):
        """sym or sym+off for an address in a symbol both links have; otherwise what is there: a .text address by its
        function, a merged pool's constant by its bytes, other data by its input section (the map's) and offset, or
        failing that by its text or first bytes."""
        s = self._covering(addr)
        if s is not None:
            return s.name if s.value == addr else f"{s.name}+{addr - s.value:#x}"
        sec = self.section_at(addr)
        if sec is None:
            return f"abs:{addr:#x}"
        if sec.flags & SHF_EXECINSTR:
            i = bisect.bisect_right(self._vals, addr) - 1
            while i >= 0 and self._cand[i].type != STT_FUNC:
                i -= 1
            return f"{self._cand[i].name}+{addr - self._cand[i].value:#x}" if i >= 0 else f"{sec.name}?"
        if sec.name in (".got", ".got.plt"):
            return sec.name
        pool = self._pool_at(addr)
        if pool is not None:
            kind, n = pool
            if kind == "cst":
                return f"{sec.name} cst{n} {self.read(addr, n).hex()}"
            raw, i = self.read(addr, min(4096, sec.addr + sec.size - addr)), 0
            while i + n <= len(raw) and raw[i:i + n] != b"\0" * n:
                i += n
            return f"{sec.name} str{n} {_text(raw[:i])}"
        e = self._input_at(addr)
        if e is not None:
            return f"{sec.name} [{e.name}+{addr - e.addr:#x}]"
        raw = self.read(addr, min(160, sec.addr + sec.size - addr))
        z = raw.find(b"\0")
        if z >= 0 and _text(raw[:z]).startswith('"'):
            return f"{sec.name} {_text(raw[:z])}"
        return f"{sec.name} {raw[:16].hex()}"

    def _pool_at(self, addr):
        """("str" or "cst", unit size) if addr is in a merged constant pool (the map's), else None."""
        if self._pools is None:
            ps = []
            for es in (self.map.inputs.values() if self.map else ()):
                for e in es:
                    g = _POOL.search(e.name)
                    if g and e.size:
                        unit = int(g.group(2) or g.group(3))
                        ps.append((e.addr, e.addr + e.size, "str" if g.group(2) else "cst", unit))
            self._pools = sorted(ps)
        i = bisect.bisect_right(self._pools, (addr, float("inf"))) - 1
        if i >= 0 and self._pools[i][0] <= addr < self._pools[i][1]:
            return self._pools[i][2:]
        return None

    def _input_at(self, addr):
        """The map's input section (not the linker's own) holding addr, or None."""
        if self._inputs is None:
            es = [e for v in (self.map.inputs.values() if self.map else ()) for e in v if e.size and not linker_made(e)]
            self._inputs = sorted(es, key=lambda e: e.addr)
            self._input_addrs = [e.addr for e in self._inputs]
        i = bisect.bisect_right(self._input_addrs, addr) - 1
        if i >= 0 and addr < self._inputs[i].addr + self._inputs[i].size:
            return self._inputs[i]
        return None

    def func_label(self, addr):
        return self.label(addr).split("+0x")[0]

    def got_slot(self, addr):
        sec = self.section_at(addr)
        if sec is not None and sec.name in (".got", ".got.plt") and addr % 8 == 0:
            return self.u64(addr)
        return None

    def branch_target(self, addr):
        return self.veneers.get(addr, (addr, None))

    def defined(self, name, types=(STT_FUNC,)):
        return [s for s in self.by_name.get(name, []) if s.type in types]

    def dynamic(self):
        d = self.elf.data(self.section(".dynamic"))
        return [struct.unpack_from("<qQ", d, i) for i in range(0, len(d) - 15, 16)]

    def relr(self):
        """The addresses .relr.dyn relocates."""
        s = self.section(".relr.dyn")
        out, base = [], 0
        if s is None:
            return out
        for (e,) in struct.iter_unpack("<Q", self.elf.data(s)):
            if not e & 1:
                out.append(e)
                base = e + 8
            else:
                for i in range(1, 64):
                    if (e >> i) & 1:
                        out.append(base + (i - 1) * 8)
                base += 63 * 8
        return out


# ---- the report ----

@dataclass
class Check:
    num: int
    title: str
    ok: bool = True
    lines: list = field(default_factory=list)     # what was compared and found
    allowed: list = field(default_factory=list)   # each allowed difference with its reason

    def fail(self, msg):
        self.ok = False
        self.lines.append("FAIL: " + msg)


@dataclass
class Report:
    checks: list = field(default_factory=list)
    facts: list = field(default_factory=list)

    @property
    def ok(self):
        return all(c.ok for c in self.checks)


def _hx(n):
    return f"{n:#x}" if n is not None else "-"


def _some(xs, n=12):
    xs = list(xs)
    return ", ".join(str(x) for x in xs[:n]) + (f" (+{len(xs) - n} more)" if len(xs) > n else "")


# ---- check 9: .eh_frame (first: check 1 uses its accounting) ----

def _lsda_callsites(link, addr):
    """An LSDA's call-site table: (ttype encoding, call-site encoding, the table's bytes), which hold offsets from the
    function's start only."""
    d = link.read(addr, 64)
    o = 0
    lp = d[o]
    o += 1
    if lp != 0xff:
        _, o = _encoded(d, o, lp, addr)
    tt = d[o]
    o += 1
    if tt != 0xff:
        _, o = _uleb(d, o)
    cs = d[o]
    o += 1
    n, o = _uleb(d, o)
    return tt, cs, bytes(link.read(addr + o, n))


def check_eh_frame(ref, new):
    c = Check(9, ".eh_frame: the terminator, the registration, the CIEs and FDEs")
    res = {}
    for tag, link in (("ref", ref), ("new", new)):
        s = link.section(".eh_frame")
        d = link.elf.data(s)
        eh = walk_eh_frame(d, s.addr)
        res[tag] = (s, d, eh)
        c.lines.append(f"{tag}: .eh_frame at {s.addr:#x}, {s.size:#x} bytes: {len(eh.cies)} CIEs, {len(eh.fdes)} FDEs, "
                       f"zero terminators at {[_hx(t) for t in eh.terminators]}")
        if d[-4:] != b"\0\0\0\0" or eh.terminators != [len(d) - 4]:
            c.fail(f"{tag}: .eh_frame does not end in exactly one 4-byte zero terminator (__register_frame_info walks "
                   "to it: the first C++ throw would walk off the section)")
        reg = _registration(link)
        beg = [x.value for x in link.defined("__EH_FRAME_BEGIN__", (STT_NOTYPE, STT_OBJECT))]
        c.lines.append(f"{tag}: frame_dummy passes {_hx(reg)} to __register_frame_info; __EH_FRAME_BEGIN__ "
                       f"{_some(_hx(b) for b in beg)}")
        if reg != s.addr:
            c.fail(f"{tag}: frame_dummy registers {_hx(reg)}, not .eh_frame's start {s.addr:#x}")
    (rs, _, reh), (ns, _, neh) = res["ref"], res["new"]
    rc = collections.Counter(x.shape for x in reh.cies.values())
    nc = collections.Counter(x.shape for x in neh.cies.values())
    if rc != nc:
        c.fail(f"the CIEs differ: ref {len(reh.cies)}, new {len(neh.cies)}")
    rshape = {o: x.shape for o, x in reh.cies.items()}
    nshape = {o: x.shape for o, x in neh.cies.items()}

    def keys(link, eh, shapes):
        out = collections.Counter()
        for f in eh.fdes:
            lsda = _lsda_callsites(link, f.lsda) if f.lsda is not None else None
            out[(link.label(f.pc), f.range, f.insns, shapes[f.cie], lsda)] += 1
        return out

    rk, nk = keys(ref, reh, rshape), keys(new, neh, nshape)
    if rk != nk:
        a, b = rk - nk, nk - rk
        c.fail(f"the FDEs differ: {sum(a.values())} only in ref ({_some(k[0] for k in a)}), {sum(b.values())} only in "
               f"new ({_some(k[0] for k in b)})")
    else:
        c.lines.append(f"the {len(reh.fdes)} FDEs are the same (function, range, CFA program without padding, CIE, "
                       "LSDA call-site table), and the CIEs are the same")
    pad = sum(f.length for f in neh.fdes) - sum(f.length for f in reh.fdes)
    cie = sum(x.length + 4 for x in neh.cies.values()) - sum(x.length + 4 for x in reh.cies.values())
    term = 4 * (len(neh.terminators) - len(reh.terminators))
    diff = ns.size - rs.size
    changed = sum(1 for a, b in zip(sorted(reh.fdes, key=lambda f: ref.label(f.pc)),
                                    sorted(neh.fdes, key=lambda f: new.label(f.pc))) if a.length != b.length)
    reason = (f".eh_frame {rs.size:#x} -> {ns.size:#x} ({diff:+#x}): FDE lengths {pad:+#x} (trailing DW_CFA_nop "
              f"padding only, which the unwinder skips: {changed} FDEs are padded differently, their CFA programs are "
              f"equal), CIEs {cie:+#x}, terminators {term:+#x}")
    if diff != pad + cie + term:
        c.fail(f"the size difference {diff:+#x} is not the records' {pad + cie + term:+#x}")
    elif diff:
        c.allowed.append(reason)
    return c, (reh, neh)


def _registration(link):
    """The address frame_dummy passes to __register_frame_info (x0 from its adrp/add pair), read from the code."""
    fd = link.defined("frame_dummy")
    rfi = {s.value for s in link.defined("__register_frame_info")}
    rfi |= {a for a, (t, _) in link.veneers.items() if t in rfi}
    if not fd or not rfi:
        return None
    a, x0 = fd[0].value, None
    for i in range(16):
        w = link.u32(a + 4 * i)
        k, v = decode(w)
        if k == "adrp" and w & 0x1f == 0:
            x0 = ((a + 4 * i) & ~0xfff) + v
        elif k == "add" and w & 0x3ff == 0 and x0 is not None and not w & (1 << 22):
            x0 += v
        elif w & 0x7c000000 == 0x14000000 and (a + 4 * i + 4 * _sext(w & 0x3ffffff, 26)) in rfi:
            return x0
    return None


# ---- check 1: alloc sections ----

def _pool_contents(link, link_map, out_sec):
    by_kind = collections.defaultdict(lambda: (set(), bytearray()))
    for e in link_map.inputs.get(out_sec, []):
        if e.size and is_pool(e.name):
            g = _POOL.search(e.name)
            kind = f"str{g.group(2)}" if g.group(2) else f"cst{g.group(3)}"
            data = link.read(e.addr, e.size)
            items, blob = by_kind[kind]
            items |= pool_items(data, e.name)
            blob += b"\1" + data
    return by_kind


def _pools_equal(ref, new, out_sec):
    """Whether every constant of new's merged pools in out_sec is in ref's (a string tail-merged into a longer one
    counts). Constants only ref has are allowed: ld.lld's --gc-sections drops unreferenced pieces of a mergeable
    section one by one, GNU ld keeps a live mergeable section whole. Returns (problems, ref-only counts, counts)."""
    rp, npl = _pool_contents(ref, ref.map, out_sec), _pool_contents(new, new.map, out_sec)
    bad, extra = [], {}
    for kind in sorted(set(rp) | set(npl)):
        (ri, rb), (ni, nb) = rp.get(kind, (set(), b"")), npl.get(kind, (set(), b""))
        if kind.startswith("cst"):
            miss_r, miss_n = ni - ri, ri - ni
        else:
            term = b"\0" * int(kind[3:])
            miss_r = [x for x in ni - ri if bytes(rb).find(x + term) < 0]
            miss_n = [x for x in ri - ni if bytes(nb).find(x + term) < 0]
        if miss_r:
            bad.append(f"{kind}: {len(miss_r)} constants only in new ({_some(repr(x[:40]) for x in list(miss_r)[:5])})")
        extra[kind] = (len(miss_n), len(ri), len(ni))
    return bad, extra


def _stub_extent(link, e):
    """The bytes GNU ld's stub section occupies. It sizes the section for every stub it planned, then the map prints
    the size of the stubs it built; the section still opens with a branch over everything it laid out (b, nop) and
    the stubs it did not build are left zero. So the extent is the branch's distance, if every byte past the map's
    size up to there is zero; otherwise the map's size (and any gap shows up as unaccounted)."""
    w = link.u32(e.addr)
    if w >> 26 != 0b000101 or link.u32(e.addr + 4) != 0xd503201f:
        return e.size
    far = (w & 0x3ffffff) * 4
    if far <= e.size or any(link.read(e.addr + e.size, far - e.size)):
        return e.size
    return far


def check_sections(ref, new, eh):
    c = Check(1, "alloc sections: sizes")
    rsec = {s.name: s for s in ref.sections}
    nsec = {s.name: s for s in new.sections}
    order = sorted(set(rsec) | set(nsec), key=lambda n: (rsec.get(n) or nsec.get(n)).addr)
    reh, neh = eh
    for name in order:
        r, n = rsec.get(name), nsec.get(name)
        rs, ns = (r.size if r else None), (n.size if n else None)
        row = f"{name}: ref {_hx(rs)}, new {_hx(ns)}"
        if rs == ns:
            c.lines.append(row)
            continue
        if not rs and not ns:
            c.lines.append(row + " (empty)")
            c.allowed.append(f"{name}: present and empty in only one link")
            continue
        if name in DYNAMIC_REASONS or name.startswith(".note."):
            c.lines.append(row)
            c.allowed.append(f"{name} {_hx(rs)} -> {_hx(ns)}: " + DYNAMIC_REASONS.get(name, "a note"))
            continue
        if name == ".eh_frame":
            c.lines.append(row + " (check 9 accounts for it)")
            continue
        if name == ".got.plt" and not (rsec.get(".plt") and rsec[".plt"].size) and not (
                nsec.get(".plt") and nsec[".plt"].size):
            c.lines.append(row)
            c.allowed.append(f".got.plt {_hx(rs)} -> {_hx(ns)}: there is no PLT; GNU ld reserves .got.plt's three "
                             "header words regardless, ld.lld does not")
            continue
        if name == ".got":
            why = _explain_got(ref, new)
            c.lines.append(row)
            if why.startswith("FAIL"):
                c.fail(why[6:])
            else:
                c.allowed.append(f".got {_hx(rs)} -> {_hx(ns)}: " + why)
            continue
        why = _explain_by_inputs(ref, new, name, r, n, reh, neh)
        c.lines.append(row)
        if why.startswith("FAIL"):
            c.fail(f"{name}: " + why[6:])
        else:
            c.allowed.append(f"{name} {_hx(rs)} -> {_hx(ns)}: " + why)
    return c


def _explain_got(ref, new):
    def slots(link):
        s = link.section(".got")
        return [link.u64(s.addr + i) for i in range(0, s.size, 8)]
    rs, ns = slots(ref), slots(new)
    rl = collections.Counter(ref.label(v) if v else "0" for v in rs)
    nl = collections.Counter(new.label(v) if v else "0" for v in ns)
    a, b = rl - nl, nl - rl
    dyn = ref.section(".dynamic").addr
    if b or sum(a.values()) > 1 or (a and not (rs[0] == dyn and ref.label(dyn) in a)):
        return f"FAIL: GOT slots differ: only ref {_some(a.items())}; only new {_some(b.items())}"
    return (f"the same {len(ns)} slot targets; GNU ld's GOT[0] holds _DYNAMIC ({len(rs)} slots), ld.lld reserves no "
            "such slot (nothing reads it: no dynamic linker)" if a else "the same slot targets")


def _explain_by_inputs(ref, new, name, r, n, reh, neh):
    """An output section's size difference, from the maps: the same input sections (name, size) apart from the
    linker's own (veneers, thunks), merged pools with the same contents and LSDAs of functions in neither link."""
    if r is None or n is None:
        return "FAIL: in only one link"
    rin = [e for e in ref.map.inputs.get(name, []) if e.size]
    nin = [e for e in new.map.inputs.get(name, []) if e.size]
    if not rin or not nin:
        return "FAIL: no input sections in a map"
    exe = bool(r.flags & SHF_EXECINSTR) and bool(n.flags & SHF_EXECINSTR)

    def stub(e):   # the only linker output allowed to differ: veneers / thunks in code
        return exe and linker_made(e) and e.name in STUBS

    def real(es):   # input sections and the linker's other output (script data, synthetic sections) alike
        return collections.Counter((e.name, e.size) for e in es if not stub(e) and not is_pool(e.name))
    rk, nk = real(rin), real(nin)
    only_r, only_n = rk - nk, nk - rk
    notes = []
    if name == ".gcc_except_table":
        # an LSDA no FDE points into is dead data: GNU ld drops it with its function, ld.lld keeps an ungrouped
        # .gcc_except_table an FDE of a dropped function named
        def live(link, es, eh):
            starts = sorted(f.lsda for f in eh.fdes if f.lsda is not None)
            out, dead = collections.Counter(), []
            for e in es:
                i = bisect.bisect_left(starts, e.addr)
                if i < len(starts) and starts[i] < e.addr + e.size:
                    out[(e.name, e.size)] += 1
                else:
                    dead.append(e)
            return out, dead
        rk, rdead = live(ref, [e for e in rin if not is_pool(e.name)], reh)
        nk, ndead = live(new, [e for e in nin if not is_pool(e.name)], neh)
        only_r, only_n = rk - nk, nk - rk
        for tag, dead in (("ref", rdead), ("new", ndead)):
            if dead:
                notes.append(f"{tag} holds {len(dead)} LSDAs ({sum(e.size for e in dead):#x} bytes) no FDE points "
                             "into (dead: --gc-sections dropped their functions and FDEs; ld.lld keeps an ungrouped "
                             ".gcc_except_table, GNU ld drops it with its function)")
    if only_r or only_n:
        return (f"FAIL: input sections differ: only ref {_some(f'{k[0]} {k[1]:#x}' for k in only_r)}; only new "
                f"{_some(f'{k[0]} {k[1]:#x}' for k in only_n)}")
    pools_r = sum(e.size for e in rin if is_pool(e.name))
    pools_n = sum(e.size for e in nin if is_pool(e.name))
    if pools_r or pools_n:
        bad, extra = _pools_equal(ref, new, name)
        if bad:
            return "FAIL: merged pools: " + "; ".join(bad)
        if pools_r != pools_n:
            gone = ", ".join(f"{k} {v[0]} of {v[1]}" for k, v in sorted(extra.items()) if v[0])
            notes.append(f"merged constant pools {pools_r:#x} -> {pools_n:#x} bytes: every constant of new's is in "
                         f"ref's; ref's extra ones ({gone}) are pieces no live code refers to: ld.lld's "
                         "--gc-sections drops a mergeable section's unreferenced pieces one by one, GNU ld keeps a "
                         "live mergeable section whole")
    rl = [(e.name, e.size) for e in rin if stub(e)]
    nl = [(e.name, e.size) for e in nin if stub(e)]
    if rl != nl:
        nv = sum(1 for s in ref.syms if s.type == STT_FUNC and _VENEER.search(s.name) and
                 r.addr <= s.value < r.addr + r.size)
        nt = sum(1 for s in new.syms if s.type == STT_FUNC and _VENEER.search(s.name) and
                 n.addr <= s.value < n.addr + n.size)
        notes.append(f"linker-made code: ref {_some(f'{a} {b:#x}' for a, b in rl) or 'none'} ({nv} veneers), new "
                     f"{_some(f'{a} {b:#x}' for a, b in nl) or 'none'} ({nt} thunks): range-extension branches for "
                     "calls over 128 MB, placed by each linker's layout (checks 3 and 4 follow them to their targets)")
    unbuilt = []

    def extent(link, tag):
        def f(e):
            x = _stub_extent(link, e) if stub(e) else e.size
            if x != e.size:
                unbuilt.append(f"{tag}: {e.name} at {e.addr:#x}: {x:#x} bytes laid out (its opening branch jumps "
                               f"over them), {e.size:#x} built, the {x - e.size:#x} after the last stub all zero")
            return x
        return f
    pad_r, bad_r = padding(rin, r.addr, r.size, r.align, extent(ref, "ref"))
    pad_n, bad_n = padding(nin, n.addr, n.size, n.align, extent(new, "new"))
    if bad_r or bad_n:
        return f"FAIL: bytes the map does not account for: ref {_some(bad_r) or 'none'}; new {_some(bad_n) or 'none'}"
    if unbuilt:
        notes.append("stub space GNU ld laid out for stubs it then did not build: " + "; ".join(unbuilt))
    notes.append(f"alignment padding {pad_r:#x} -> {pad_n:#x}, every gap smaller than the alignment of the input "
                 "after it")
    return f"{sum(rk.values())} live input sections the same (name and size); " + "; ".join(notes)


# ---- check 2: symbols and pointers ----

def _sym_key(s):
    return s.name, s.size, s.type


def check_symbols(ref, new, final_undefs, overlaps, merge_ranges):
    c = Check(2, "defined function and object symbols")
    want = (STT_OBJECT, STT_FUNC)

    def table(link):
        out = collections.Counter()
        binds = {}
        for i, s in enumerate(link.syms):
            if s.type in want and s.shndx and s.shndx < SHN_LORESERVE:
                out[_sym_key(s)] += 1
                binds.setdefault(_sym_key(s), []).append((s.bind, link.vis[i] if i < len(link.vis) else 0, s))
        return out, binds

    (rt, rb), (nt, nb) = table(ref), table(new)
    c.lines.append(f"ref {sum(rt.values())} defined function/object symbols, new {sum(nt.values())}")
    only_r, only_n = rt - nt, nt - rt
    veneers_r = [k for k in only_r if _VENEER.search(k[0])]
    veneers_n = [k for k in only_n if _VENEER.search(k[0])]
    merged = []
    for k in list(only_r):
        if k in veneers_r:
            continue
        syms = [b for b in rb[k]]
        if all((b[0] == STB_LOCAL or b[1] in (STV_HIDDEN, STV_INTERNAL)) and
               any(lo <= b[2].value < hi for lo, hi in merge_ranges) for b in syms):
            merged.append(k)
    rest_r = [k for k in only_r if k not in veneers_r and k not in merged]
    rest_n = [k for k in only_n if k not in veneers_n]
    if veneers_r or veneers_n:
        c.allowed.append(f"linker-made branch veneers: {sum(only_r[k] for k in veneers_r)} GNU ld `*_veneer` symbols "
                         f"only in ref, {sum(only_n[k] for k in veneers_n)} ld.lld `__AArch64*Thunk_*` only in new")
    if merged:
        c.allowed.append(f"{sum(only_r[k] for k in merged)} local (or hidden) symbols in merged constant pools only "
                         f"in ref ({_some(k[0] for k in merged[:3])}): with -X ld.lld discards local symbols in "
                         "SHF_MERGE sections (symbol table only; the constants are compared in check 1)")
    if rest_r or rest_n:
        c.fail(f"symbols differ: only ref {_some(f'{k[0]} ({k[1]})' for k in rest_r)}; only new "
               f"{_some(f'{k[0]} ({k[1]})' for k in rest_n)}")
    flips, bad = 0, []
    for k in set(rt) & set(nt):
        rbs = sorted(b[0] for b in rb[k])
        nbs = sorted(b[0] for b in nb[k])
        if rbs == nbs:
            continue
        # a hidden global (or weak) becomes local in ld.lld's output; anything else is a change
        rh = sorted(b[0] if b[1] not in (STV_HIDDEN, STV_INTERNAL) else STB_LOCAL for b in rb[k])
        if rh == nbs:
            flips += sum(1 for x, y in zip(rbs, nbs) if x != y)
        else:
            bad.append(k[0])
    if flips:
        c.allowed.append(f"{flips} hidden global/weak symbols are local in new: ld.lld's output makes hidden "
                         "symbols local (the binding of a hidden symbol has no meaning outside the link)")
    if bad:
        c.fail(f"bindings differ for {_some(bad)}")
    for u in final_undefs:
        rd, nd = [s for s in ref.by_name.get(u, [])], [s for s in new.by_name.get(u, [])]
        c.lines.append(f"--undefined={u}: defined in ref {bool(rd)}, in new {bool(nd)}")
        if not rd or not nd:
            c.fail(f"{u} is not defined in both (final.args' --undefined=, for today's --require-defined)")
    for name in overlaps:
        rd, nd = ref.by_name.get(name, []), new.by_name.get(name, [])
        if not rd and not nd:
            c.lines.append(f"weak {name}: in neither link (--gc-sections)")
            continue
        if len(rd) != 1 or len(nd) != 1:
            c.fail(f"{name}: {len(rd)} definitions in ref, {len(nd)} in new")
            continue
        r, n = rd[0], nd[0]
        rv, nv = ref.read(r.value, r.size), new.read(n.value, n.size)
        rf, nf = _definer(ref, r.value), _definer(new, n.value)
        rsn, nsn = ref.elf.sections[r.shndx].name, new.elf.sections[n.shndx].name
        same = rv == nv and r.size == n.size and rsn == nsn
        c.lines.append(f"weak {name}: ref from {rf} ({rsn}, {r.size} bytes), new from {nf} ({nsn}, {n.size} bytes): "
                       f"initial bytes {'equal' if rv == nv else 'DIFFER'} ({rv[:8].hex() or 'none'})")
        if not same:
            c.fail(f"{name}: the weak definition the link picked differs in value, size or section")
        elif rf != nf:
            c.allowed.append(f"{name}: defined from {rf} in ref, {nf} in new (runtime.o now precedes the game objects, "
                             "so its weak copy wins); same size, section and initial bytes: only the address differs")
    _check_pointers(c, ref, new)
    _check_ctor_order(c, ref, new)
    return c


def _definer(link, addr):
    for es in link.map.inputs.values():
        for e in es:
            if e.addr <= addr < e.addr + e.size and not linker_made(e):
                return os.path.basename(e.file)
    return "?"


def _wherer(ref, new):
    """A relocated place, comparable across the links: the sized symbol covering it (+offset), or its section
    (+offset where the section is the same size in both)."""
    same_size = {s.name for s in ref.sections if (new.section(s.name) and new.section(s.name).size == s.size)}

    def where(link, a):
        s = link._covering(a)
        if s is not None and s.size:
            return s.name if s.value == a else f"{s.name}+{a - s.value:#x}"
        sec = link.section_at(a)
        if sec is None:
            return f"abs:{a:#x}"
        return f"{sec.name}+{a - sec.addr:#x}" if sec.name in same_size and sec.name != ".got" else sec.name
    return where


def _check_pointers(c, ref, new):
    """Every pointer the loader relocates (RELR): where it is and what it points to, by label."""
    where = _wherer(ref, new)

    def table(link):
        return collections.Counter((where(link, a), link.label(link.u64(a))) for a in link.relr())

    rt, nt = table(ref), table(new)
    c.lines.append(f"relocated pointers (RELR): ref {sum(rt.values())}, new {sum(nt.values())}")
    a, b = rt - nt, nt - rt
    if a or b:
        c.fail(f"relocated pointers differ: only ref {_some(f'{k[0]} -> {k[1]}' for k in a)}; only new "
               f"{_some(f'{k[0]} -> {k[1]}' for k in b)}")
    else:
        c.lines.append("every relocated pointer has the same place (symbol+offset, or section+offset) and target")


def _check_ctor_order(c, ref, new):
    for sec in (".preinit_array", ".init_array", ".fini_array"):
        def entries(link):
            s = link.section(sec)
            return [link.label(link.u64(s.addr + i)) for i in range(0, s.size, 8)] if s else []
        r, n = entries(ref), entries(new)
        c.lines.append(f"{sec}: {len(r)} entries in ref, {len(n)} in new, {'same' if r == n else 'DIFFERENT'} order")
        if r != n:
            c.fail(f"{sec} differs (constructor/destructor order)")


# ---- check 3: the exit path's code ----

def exit_path_names(nx_exit_o, links):
    o = read_elf(nx_exit_o)
    names = {s.name for s in o.symbols() if s.type == STT_FUNC and s.shndx and s.name}
    for link in links:
        names |= {s.name for s in link.syms if s.type == STT_FUNC and s.name.startswith("__wrap_") and s.shndx}
    return sorted(names | set(EXIT_FUNCS))


def _disassemble(objdump, link, names):
    r = subprocess.run([objdump, "-d", "--no-show-raw-insn", "--disassemble-symbols=" + ",".join(names), link.path],
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise CompareError(f"{objdump} failed: {r.stderr.strip()[-500:]}")
    blocks = {}
    for f in parse_objdump(r.stdout):
        if len(f.insns) > len(blocks.get(f.addr, [])):
            blocks[f.addr] = f.insns
    return blocks


def check_exit_code(ref, new, names, objdump):
    c = Check(3, "the exit path's code, normalised")
    blocks = {"ref": _disassemble(objdump, ref, names), "new": _disassemble(objdump, new, names)}
    same = 0
    for name in names:
        got = {}
        for tag, link in (("ref", ref), ("new", new)):
            fs = link.defined(name)
            texts = []
            for s in fs:
                ins = [i for i in blocks[tag].get(s.value, []) if s.size == 0 or i[0] < s.value + s.size]
                texts.append(normalise(ins, link))
            got[tag] = texts
        if not got["ref"] and not got["new"]:
            c.lines.append(f"{name}: in neither link")
            continue
        rt = sorted(tuple(t[0]) for t in got["ref"])
        nt = sorted(tuple(t[0]) for t in got["new"])
        if rt != nt:
            c.fail(f"{name}: the code differs")
            c.lines.extend(_listing(name, got))
            continue
        same += 1
        notes = sorted({n for t in got["ref"] + got["new"] for n in t[1]})
        n_ins = sum(len(t[0]) for t in got["ref"])
        c.lines.append(f"{name}: {len(got['ref'])} definition(s), {n_ins} instructions, identical")
        for tag in ("ref", "new"):
            ns = sorted({n for t in got[tag] for n in t[1]})
            if ns:
                c.allowed.append(f"{name} ({tag}): " + "; ".join(ns))
    c.lines.append(f"{same} of {len(names)} functions identical")
    return c


def _listing(name, got):
    out = []
    for tag in ("ref", "new"):
        for i, (text, _) in enumerate(got[tag]):
            out.append(f"  {tag} {name} #{i}:")
            out.extend("    " + x for x in text)
    return out


# ---- check 4: the wraps ----

def _branches_to(objdump, link, watched):
    """(caller function, target name, mnemonic) for every bl/b in .text to a watched address, directly or through a
    veneer; and the number of bl/b scanned."""
    p = subprocess.Popen([objdump, "-d", "--no-show-raw-insn", "--section=.text", link.path], stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE, text=True, bufsize=1 << 20)
    hits, n = collections.Counter(), 0
    for func, site, mnem, t in scan_branches(p.stdout):
        n += 1
        real, via = link.branch_target(t)
        if real in watched:
            hits[(link.func_label(site), watched[real], mnem, bool(via))] += 1
    err = p.stderr.read()
    if p.wait() != 0:
        raise CompareError(f"{objdump} failed on {link.path}: {err.strip()[-500:]}")
    return hits, n


def check_wraps(ref, new, objs, objdump):
    c = Check(4, "the wrap resolutions")
    names = list(WRAPPED) + ["__wrap_" + w for w in WRAPPED]
    res = {}
    for tag, link in (("ref", ref), ("new", new)):
        watched = {}
        for nm in names:
            fs = link.defined(nm)
            if len(fs) != 1:
                c.fail(f"{tag}: {len(fs)} definitions of {nm}")
            for s in fs:
                watched[s.value] = nm
        t0 = time.monotonic()
        hits, n = _branches_to(objdump, link, watched)
        log(f"check 4: {tag}: {n} b/bl scanned in {time.monotonic() - t0:.0f} s")
        res[tag] = hits
        c.lines.append(f"{tag}: {n} b/bl in .text scanned")
        for (caller, target, mnem, via), cnt in sorted(hits.items()):
            if target in WRAPPED:
                line = f"{tag}: {mnem} {target} from {caller}{' (via veneer)' if via else ''}"
                if caller != "__wrap_" + target:
                    c.fail(line + f": not from __wrap_{target}")
                else:
                    c.lines.append(line)
        for w in WRAPPED:
            if not any(t == w and caller == "__wrap_" + w for caller, t, _, _ in hits):
                c.lines.append(f"{tag}: no direct b/bl to {w} (its __wrap_ reaches it otherwise, or not at all)")
    sr, sn = collections.Counter(), collections.Counter()
    for k, v in res["ref"].items():
        sr[k[:3]] += v
    for k, v in res["new"].items():
        sn[k[:3]] += v
    if sr != sn:
        a, b = sr - sn, sn - sr
        c.fail(f"calls to the six and their wraps differ: only ref {_some(a.items())}; only new {_some(b.items())}")
    else:
        per = collections.Counter()
        for (caller, target, _), v in sr.items():
            per[target] += v
        c.lines.append("the same b/bl sites (caller, target) in both: " +
                       ", ".join(f"{t} {per[t]}" for t in names))
    bad = []
    for o in objs:
        e = read_elf(o)
        und = {s.name for s in e.symbols() if s.shndx == 0 and s.bind != STB_LOCAL and s.name}
        hit = und & set(WRAPPED)
        if hit:
            bad.append(f"{os.path.basename(o)}: {', '.join(sorted(hit))}")
    c.lines.append(f"{len(objs)} game objects: {len(bad)} reference one of the six")
    if bad:
        c.fail("game objects reference a wrapped name: " + _some(bad))
    return c


# ---- check 5: duplicate definitions ----

def _definitions(path):
    e = read_elf(path)
    return {s.name: s.bind for s in e.symbols()
            if s.shndx and s.bind in (STB_GLOBAL, STB_WEAK) and s.name and s.type != 4}


def check_duplicates(runtime_o, objs):
    c = Check(5, "no symbol strongly defined by both a game object and runtime.o")
    rt = _definitions(runtime_o)
    game = {}
    for o in objs:
        for name, bind in _definitions(o).items():
            if game.get(name) != STB_GLOBAL:
                game[name] = bind
    both = sorted(set(rt) & set(game))
    strong = [n for n in both if rt[n] == STB_GLOBAL and game[n] == STB_GLOBAL]
    weak = [n for n in both if n not in strong]
    c.lines.append(f"runtime.o defines {len(rt)} global/weak symbols, the {len(objs)} game objects {len(game)}; "
                   f"{len(both)} in both, {len(strong)} strong in both")
    if strong:
        c.fail("strong in both: " + _some(strong))
    for n in weak:
        how = lambda b: "weak" if b == STB_WEAK else "strong"  # noqa: E731
        c.allowed.append(f"{n}: {how(rt[n])} in runtime.o, {how(game[n])} in the game objects (as in today's link; "
                         "check 2 compares the definition each link picked)")
    return c, weak


# ---- check 6: module name and dynamic tags ----

def loader_read_problem(read):
    """None if the tags __nx_dynamic compares against are exactly RELA, RELASZ, RELR and RELRSZ, else why not. An
    empty set fails: a jump table or tags compared in registers would hide what it reads."""
    want = set(LOADER_TAGS)
    if read == want:
        return None
    name = lambda t: DT_NAMES.get(t, hex(t))  # noqa: E731
    return (f"__nx_dynamic compares against {', '.join(name(t) for t in sorted(read)) or 'no tags found'}, not exactly "
            + ", ".join(name(t) for t in LOADER_TAGS))


R_AARCH64_RELATIVE, R_AARCH64_JUMP_SLOT = 1027, 1026
DT_PLTRELSZ, DT_PLTGOT, DT_JMPREL = 2, 3, 23


def _rela(link, name):
    s = link.section(name)
    return list(struct.iter_unpack("<QQq", link.elf.data(s))) if s is not None and s.size else []


def check_module_and_dynamic(ref, new, objdump):
    c = Check(6, ".nx-module-name and the DT_ tags")
    rm, nm = ref.elf.data(ref.section(".nx-module-name")), new.elf.data(new.section(".nx-module-name"))
    c.lines.append(f".nx-module-name: ref {rm.hex()}, new {nm.hex()}")
    if rm != nm:
        c.fail(".nx-module-name differs")
    rd = {t: v for t, v in ref.dynamic() if t}
    nd = {t: v for t, v in new.dynamic() if t}
    name = lambda t: DT_NAMES.get(t, hex(t))  # noqa: E731
    c.lines.append("ref tags: " + ", ".join(name(t) for t in rd))
    c.lines.append("new tags: " + ", ".join(name(t) for t in nd))

    # (a) what the loader reads: exactly the four tags
    read = set()
    for tag, link, d in (("ref", ref, rd), ("new", new, nd)):
        fs = link.defined("__nx_dynamic")
        if len(fs) != 1:
            c.fail(f"{tag}: {len(fs)} definitions of __nx_dynamic")
            return c
        b = _disassemble(objdump, link, ["__nx_dynamic"])
        imms = {int(m.group(1), 16) for _, mn, ops in b.get(fs[0].value, []) if mn == "cmp"
                for m in [re.match(r"^x\d+, #0x([0-9a-f]+)$", ops)] if m}
        mine = (imms & (set(rd) | set(nd) | set(DT_NAMES))) - {0}
        c.lines.append(f"{tag}: __nx_dynamic (crt0's relocation, the only reader of .dynamic) compares against "
                       + (", ".join(name(t) for t in sorted(mine)) or "no tags"))
        why = loader_read_problem(mine)
        if why:
            c.fail(f"{tag}: {why}")
        read |= mine

    # (b) in both links, those tags say where the relocations are
    for tag, link, d in (("ref", ref, rd), ("new", new, nd)):
        for sec, at, sz in ((".rela.dyn", DT_RELA, DT_RELASZ), (".relr.dyn", DT_RELR, DT_RELRSZ)):
            s = link.section(sec)
            real = (s.addr, s.size) if s is not None and s.size else None
            said = (d[at], d.get(sz, 0)) if at in d else None
            if said is not None and not said[1]:
                said = None if real is None else said
            c.lines.append(f"{tag}: DT_{name(at)}/DT_{name(sz)} "
                           f"{f'{said[0]:#x}/{said[1]:#x}' if said else 'absent (or size 0)'}; {sec} "
                           f"{f'{real[0]:#x}/{real[1]:#x}' if real else 'absent or empty'}")
            if said != real:
                c.fail(f"{tag}: DT_{name(at)}/DT_{name(sz)} do not match {sec}")

    # (c) every RELA relocation of ref's is RELATIVE and new relocates the same place to the same target
    where = _wherer(ref, new)
    rrela = _rela(ref, ".rela.dyn")
    bad = [o for o, i, _ in rrela if i & 0xffffffff != R_AARCH64_RELATIVE]
    if bad:
        c.fail(f"ref: {len(bad)} .rela.dyn relocations not R_AARCH64_RELATIVE")
    have = collections.Counter((where(new, a), new.label(new.u64(a))) for a in new.relr())
    have += collections.Counter((where(new, o), new.label(a)) for o, i, a in _rela(new, ".rela.dyn")
                                if i & 0xffffffff == R_AARCH64_RELATIVE)
    want = collections.Counter((where(ref, o), ref.label(a)) for o, i, a in rrela
                               if i & 0xffffffff == R_AARCH64_RELATIVE)
    miss = want - have
    c.lines.append(f"ref .rela.dyn: {len(rrela)} relocations; new relocates {sum((want - miss).values())} of them "
                   "(same place, same target, by RELR or RELA)")
    if miss:
        c.fail(f"ref RELA relocations new does not make: {_some(f'{k[0]} -> {k[1]}' for k in miss)}")

    # (d) no PLT, no lazy binding: what makes BIND_NOW's absence harmless
    for tag, link, d in (("ref", ref, rd), ("new", new, nd)):
        plt = [x for x in (".plt", ".iplt", ".rela.plt") if link.section(x) is not None and link.section(x).size]
        tags = [name(t) if t in DT_NAMES else {2: "PLTRELSZ", 3: "PLTGOT", 23: "JMPREL"}[t]
                for t in (DT_PLTRELSZ, DT_PLTGOT, DT_JMPREL) if d.get(t)]
        slots = sum(1 for s in link.elf.sections if s.type == SHT_RELA and s.flags & SHF_ALLOC
                    for _, i, _ in struct.iter_unpack("<QQq", link.elf.data(s))
                    if i & 0xffffffff == R_AARCH64_JUMP_SLOT)
        c.lines.append(f"{tag}: PLT sections with contents {plt or 'none'}; PLT tags {tags or 'none'}; "
                       f"JUMP_SLOT relocations {slots}")
        if plt or tags or slots:
            c.fail(f"{tag}: a PLT or lazily bound relocations, so BIND_NOW matters")

    # (e) the pre-init array is the same size (crt0 walks it by its boundary symbols)
    def preinit(link):
        a, b = (link.defined(x, (STT_NOTYPE, STT_OBJECT)) for x in ("__preinit_array_start", "__preinit_array_end"))
        return (b[0].value - a[0].value) if len(a) == 1 and len(b) == 1 else None
    pr, pn = preinit(ref), preinit(new)
    c.lines.append(f"pre-init array (__preinit_array_end - __preinit_array_start): ref {_hx(pr)}, new {_hx(pn)}"
                   + (f"; new's DT_PREINIT_ARRAYSZ {nd[33]:#x}" if 33 in nd else ""))
    if pr is None or pr != pn or (33 in nd and nd[33] != pn) or (33 in rd and rd[33] != pr):
        c.fail("the pre-init arrays differ")

    if set(rd) != set(nd) and c.ok:
        c.allowed.append(f"DT_ tags only in ref: {', '.join(name(t) for t in sorted(set(rd) - set(nd))) or 'none'}; "
                         f"only in new: {', '.join(name(t) for t in sorted(set(nd) - set(rd))) or 'none'} (R14): "
                         "__nx_dynamic reads exactly RELA/RELASZ/RELR/RELRSZ; in both links they point at the real "
                         ".rela.dyn/.relr.dyn; every ref RELA relocation is RELATIVE and new makes it too; there is "
                         "no PLT or JUMP_SLOT relocation in either (BIND_NOW changes nothing); the pre-init arrays are "
                         "the same size")
    return c


# ---- check 7: TLS ----

def _tls_sites(runtime_o):
    """Each TP-relative access in runtime.o: (function, its size, offset in it, relocation type, TLS symbol)."""
    e = read_elf(runtime_o)
    syms = e.symbols()
    funcs = collections.defaultdict(list)
    for s in syms:
        if s.type == STT_FUNC and s.shndx:
            funcs[s.shndx].append(s)
    out = []
    for s in e.sections:
        if s.type != SHT_RELA:
            continue
        rels = [r for r in struct.iter_unpack("<QQq", e.data(s)) if (r[1] & 0xffffffff) in TLS_LE or
                (r[1] & 0xffffffff) in TLS_IE]
        for off, info, _add in rels:
            f = next((x for x in funcs.get(s.info, []) if x.value <= off < x.value + max(x.size, 1)), None)
            if f is None:
                raise CompareError(f"runtime.o: a TLS relocation in {e.sections[s.info].name}+{off:#x} is in no "
                                   "function")
            out.append((f.name, f.size, off - f.value, info & 0xffffffff, syms[(info >> 32) - 1].name))
    return out


def _tls_encoded(link, sites):
    """TLS symbol -> sorted thread-pointer offsets the code encodes, from every site in every copy of its function."""
    by_func = collections.defaultdict(list)
    for fn, size, off, rtype, sym in sites:
        by_func[(fn, size)].append((off, rtype, sym))
    enc, missing = collections.defaultdict(list), []
    for (fn, size), ss in by_func.items():
        copies = [s for s in link.defined(fn) if s.size == size]
        if not copies:
            missing.append(fn)
            continue
        for f in copies:
            words = {off: decode(link.u32(f.value + off)) for off, _, _ in ss}
            if not all(_tls_kind_ok(rtype, words[off][0]) for off, rtype, _ in ss):
                continue
            page = {}
            for off, rtype, sym in sorted(ss):
                k, v = words[off]
                if rtype == 549 or (rtype == 541 and k == "movz"):
                    page[sym] = v
                elif rtype == 541:   # adrp of the GOT slot holding the offset
                    page[sym] = ((f.value + off) & ~0xfff) + v
                elif rtype in TLS_LE:
                    enc[sym].append(page.pop(sym, 0) + v)
                elif rtype == 542:
                    base = page.pop(sym, 0)
                    enc[sym].append(base | v if k == "movk" else link.u64(base + v))
    return {k: sorted(v) for k, v in enc.items()}, sorted(set(missing))


def _tls_kind_ok(rtype, kind):
    if rtype == 549:
        return kind in ("add", "nop")
    if rtype in TLS_LE:
        return kind in ("add", "ldst")
    return kind in (("adrp", "movz") if rtype == 541 else ("ldst", "movk"))


def check_tls(ref, new, runtime_o):
    c = Check(7, "TLS")
    rt, nt = {}, {}
    for tag, link, d in (("ref", ref, rt), ("new", new, nt)):
        td, tb = link.section(".tdata"), link.section(".tbss")
        d["tdata"] = (td.size, td.align) if td else None
        d["tbss"] = (tb.size, tb.align) if tb else None
        start = td.addr if td else tb.addr
        end = max((x.addr + x.size for x in (td, tb) if x), default=start)
        pt = [p for p in link.elf.segments if p.type == PT_TLS]
        d["block"] = (start, end - start, max(x.align for x in (td, tb) if x))
        d["pt_tls"] = (pt[0].vaddr, pt[0].memsz, pt[0].filesz, pt[0].align) if pt else None
        al = link.section(".tls.align")
        d["tls_align"] = link.u64(al.addr) if al else None
        relr = set(link.relr())
        d["tdata_bytes"] = [link.label(link.u64(a)) if a in relr else link.read(a, 8).hex()
                            for a in range(td.addr, td.addr + td.size, 8)] if td else []
        d["syms"] = collections.Counter((s.name, s.value, s.size) for s in link.syms if s.type == STT_TLS and s.shndx
                                        and s.name != "_TLS_MODULE_BASE_")
        pts = f"memsz {pt[0].memsz:#x} filesz {pt[0].filesz:#x} align {pt[0].align:#x}" if pt else "none"
        c.lines.append(f"{tag}: .tdata {d['tdata'][0]:#x} align {d['tdata'][1]}, .tbss {d['tbss'][0]:#x} align "
                       f"{d['tbss'][1]}; TLS block at {d['block'][0]:#x}, {d['block'][1]:#x} bytes, alignment "
                       f"{d['block'][2]}; PT_TLS {pts}; __tls_align (.tls.align) {d['tls_align']}; "
                       f"{sum(d['syms'].values())} STT_TLS symbols")
    if rt["tdata"][0] != nt["tdata"][0] or rt["tbss"] != nt["tbss"]:
        c.fail(".tdata or .tbss differ in size, or .tbss in alignment")
    if rt["tdata"][1] != nt["tdata"][1]:
        c.allowed.append(f".tdata sh_addralign {rt['tdata'][1]} -> {nt['tdata'][1]}: its inputs ask for 8; GNU ld "
                         "raises the section to the TLS block's alignment, ld.lld gives the block its alignment "
                         "through PT_TLS p_align. The block's start alignment, size and alignment, the runtime's "
                         "__tls_align and every encoded offset (below) are the same")
    rb, nb = rt["block"], nt["block"]
    for tag, b in (("ref", rb), ("new", nb)):
        if b[0] % b[2]:
            c.fail(f"{tag}: the TLS block starts at {b[0]:#x}, not aligned to {b[2]}")
    if (rb[1], rb[2]) != (nb[1], nb[2]):
        c.fail(f"the TLS block differs: ref size {rb[1]:#x} align {rb[2]}, new size {nb[1]:#x} align {nb[2]}")
    if rt["tls_align"] != nt["tls_align"]:
        c.fail(f"__tls_align differs: {rt['tls_align']} / {nt['tls_align']}")
    for tag, d in (("ref", rt), ("new", nt)):
        if d["pt_tls"] is None:
            c.lines.append(f"{tag}: no PT_TLS (GNU ld needs none; offsets come from .tdata's start)")
            continue
        v, memsz, filesz, align = d["pt_tls"]
        if (v, memsz, filesz) != (d["block"][0], d["block"][1], d["tdata"][0]) or align != max(16, d["block"][2]):
            c.fail(f"{tag}: PT_TLS does not cover .tdata+.tbss exactly with the block's alignment")
    if rt["pt_tls"] is None and nt["pt_tls"] is not None:
        c.allowed.append("a PT_TLS program header in new only (derived switch.ld: ld.lld requires one); it covers "
                         ".tdata+.tbss exactly; the NRO packs only the PT_LOADs")
    if rt["tdata_bytes"] != nt["tdata_bytes"]:
        c.fail(f".tdata's initial contents differ: {rt['tdata_bytes']} / {nt['tdata_bytes']}")
    else:
        c.lines.append(f".tdata's initial contents (relocated words by target): {', '.join(rt['tdata_bytes'])}")
    if rt["syms"] != nt["syms"]:
        a, b = rt["syms"] - nt["syms"], nt["syms"] - rt["syms"]
        c.fail(f"STT_TLS symbols differ: only ref {_some(a)}; only new {_some(b)}")
    else:
        c.lines.append(f"the {sum(rt['syms'].values())} STT_TLS symbols have the same values and sizes "
                       "(_TLS_MODULE_BASE_, GNU ld's, aside)")
    sites = _tls_sites(runtime_o)
    re_, rmiss = _tls_encoded(ref, sites)
    ne_, nmiss = _tls_encoded(new, sites)
    c.lines.append(f"runtime.o: {len(sites)} TLS relocations in {len({(s[0], s[1]) for s in sites})} functions; "
                   f"functions in neither link (--gc-sections): {len(set(rmiss) & set(nmiss))}")
    if set(rmiss) != set(nmiss):
        c.fail(f"TLS-using functions in only one link: {_some(set(rmiss) ^ set(nmiss))}")
    if re_ != ne_:
        diff = [s for s in set(re_) | set(ne_) if re_.get(s) != ne_.get(s)]
        c.fail("encoded TP offsets differ: " + _some(f"{s} {re_.get(s)} / {ne_.get(s)}" for s in diff))
    else:
        tls_vals = {}
        for s in ref.syms:
            if s.type == STT_TLS and s.shndx:
                tls_vals.setdefault(s.name, set()).add(s.value)
        a = rt["block"][2]
        tp0 = -(-TLS_TCB // a) * a   # the block starts at tp + 16 rounded up to its alignment
        odd = [s for s, vs in re_.items() if not set(vs) <= {tp0 + v for v in tls_vals.get(s, ())}]
        c.lines.append(f"{sum(len(v) for v in re_.values())} TP-relative offsets for {len(re_)} TLS symbols, the same "
                       "in both: " + ", ".join(f"{s} {sorted(set(v))[0]:#x}" for s, v in sorted(re_.items())))
        if odd:
            c.fail(f"offsets that are not the symbol's value + {tp0}: {_some(odd)}")
    return c


# ---- check 8: the exit-path guard ----

def check_guard(new_elf, devkitpro):
    c = Check(8, "tests/nx/test_exit_path_guard.py on the new ELF")
    r = subprocess.run([sys.executable, "-I", GUARD, new_elf], capture_output=True, text=True,
                       env=dict(os.environ, DEVKITPRO=devkitpro))
    c.lines.append((r.stdout + r.stderr).strip())
    if r.returncode != 0:
        c.fail(f"exit {r.returncode}")
    return c


# ---- the comparison ----

def _merge_ranges(link):
    return [(e.addr, e.addr + e.size) for es in link.map.inputs.values() for e in es if is_pool(e.name) and e.size]


# ---- check 10: the linker script's boundary symbols and the MOD0 header ----

# The boundary symbols the runtime reads: crt0's MOD0 header points at them (below), and libnx's init/fini code walks
# the arrays between them. A wrong one in the derived switch.ld would pass checks 1-9.
RUNTIME_BOUNDS = ("_DYNAMIC", "__bss_start__", "__bss_end__", "__relro_start", "__data_start", "__got_start__",
                  "__got_end__", "__eh_frame_hdr_start", "__eh_frame_hdr_end", "__tdata_lma", "__tdata_lma_end",
                  "__tls_start", "__tls_end", "__tls_align", "__preinit_array_start", "__preinit_array_end",
                  "__init_array_start", "__init_array_end", "__fini_array_start", "__fini_array_end", "__argdata__",
                  "__start__")
# libounce's switch_crt0.o header at __nx_mod0, from its relocations: PREL32 words (offset from __nx_mod0 to the
# symbol); every other word up to MOD0_SIZE (the MOD0/LNY0/LNY1/LNY2/OUN0/OTL0/OTL1/OTL2 magics, the constants and
# the ABS32 __ounce_platform) must be the same bytes.
MOD0_FIELDS = {0x04: "_DYNAMIC", 0x08: "__bss_start__", 0x0c: "__bss_end__", 0x10: "__eh_frame_hdr_start",
               0x14: "__eh_frame_hdr_end", 0x20: "__got_start__", 0x24: "__got_end__", 0x2c: "__relro_start",
               0x30: "__data_start", 0x50: "__tdata_lma", 0x54: "__tdata_lma_end", 0x5c: "__tls_start",
               0x60: "__tls_end", 0x68: "__tls_align"}
MOD0_SIZE = 0x70


def boundary_facts(addr, secs, inside=()):
    """Where addr is, in terms that survive a different layout: for each output section (name, address, size) it is
    in or at the edge of, (name, "start", offset) and (name, "end", offset back from the end); past a section's end,
    (name, "past", p) for the smallest power of two p that rounds the end up to it (a script's ALIGN after it); and
    inside, its places in input sections (in it, or at its end)."""
    out = set()
    best = None
    for name, a, size in secs:
        if a <= addr <= a + size:
            out |= {(name, "start", addr - a), (name, "end", a + size - addr)}
        if size and a + size < addr and (best is None or a + size > best[1]):
            best = (name, a + size)
    if best is not None and not out:
        name, end = best
        p = 2
        while p <= 1 << 16 and (end + p - 1) & -p != addr:
            p <<= 1
        if p <= 1 << 16:
            out.add((name, "past", p))
    out |= set(inside)
    return frozenset(out)


def same_place(a, b):
    """Whether two boundary_facts describe the same place."""
    return bool(a & b)


def _fact_text(f):
    if f[0] == "in":
        return f"{f[2]} {f[3]:#x} + {f[4]:#x}"
    name, kind, v = f
    return {"start": f"{name} start + {v:#x}", "end": f"{name} end - {v:#x}",
            "past": f"{name} end rounded up to {v:#x}"}[kind]


def _places(link):
    secs = [(s.name, s.addr, s.size) for s in link.sections]

    def facts(addr):
        ins = {("in", "", e.name, e.size, addr - e.addr) for e in (link._input_at(addr), link._input_at(addr - 1))
               if e is not None and e.addr <= addr <= e.addr + e.size}
        return boundary_facts(addr, secs, ins)
    return facts


def check_boundaries(ref, new):
    c = Check(10, "the linker script's boundary symbols and the MOD0 header")
    rf, nf = _places(ref), _places(new)

    def common(a, b):
        both = a & b
        pick = sorted(both, key=lambda f: (f[0] == "in", f[-1], f[1] != "start", str(f)))
        return _fact_text(pick[0]) if pick else None

    def by_name(link, types):
        out = collections.defaultdict(list)
        for x in link.syms:
            if x.type in types and x.shndx and x.name and not x.name.startswith("$"):
                out[x.name].append(x)
        return out
    # the runtime-critical ones, whatever their type
    rall, nall = by_name(ref, (STT_NOTYPE, STT_OBJECT, STT_FUNC)), by_name(new, (STT_NOTYPE, STT_OBJECT, STT_FUNC))
    for n in RUNTIME_BOUNDS:
        r, w = rall.get(n, []), nall.get(n, [])
        if len(r) != 1 or len(w) != 1:
            c.fail(f"{n}: {len(r)} definitions in ref, {len(w)} in new")
            continue
        at = common(rf(r[0].value), nf(w[0].value))
        c.lines.append(f"{n}: ref {r[0].value:#x}, new {w[0].value:#x}: {at or 'NOT the same place'}")
        if at is None:
            c.fail(f"{n} marks a different place: ref {_some(_fact_text(f) for f in rf(r[0].value))}; new "
                   f"{_some(_fact_text(f) for f in nf(w[0].value))}")
    # every other NOTYPE symbol both links define
    rn, nn = by_name(ref, (STT_NOTYPE,)), by_name(new, (STT_NOTYPE,))
    names = sorted((set(rn) & set(nn)) - set(RUNTIME_BOUNDS))
    bad, kinds = [], collections.Counter()
    for n in names:
        rs, ns = [rf(x.value) for x in rn[n]], [nf(x.value) for x in nn[n]]
        if len(rs) != len(ns):
            bad.append(f"{n}: {len(rs)} definitions in ref, {len(ns)} in new")
            continue
        free = list(ns)
        for a in rs:
            j = next((j for j, b in enumerate(free) if same_place(a, b)), None)
            if j is None:
                bad.append(f"{n}: ref {_some(_fact_text(f) for f in a)}; new "
                           f"{_some(_fact_text(f) for f in nf(nn[n][0].value))}")
                break
            kinds["an input section's place" if all(f[0] == "in" for f in a & free[j]) else "a section edge"] += 1
            free.pop(j)
    c.lines.append(f"the other NOTYPE symbols both links define: {len(names)} names, every one at the same place "
                   f"({', '.join(f'{v} by {k}' for k, v in sorted(kinds.items()))})" if not bad else
                   f"the other NOTYPE symbols both links define: {len(names)} names")
    if bad:
        c.fail("NOTYPE symbols at different places: " + _some(bad))
    only = sorted((set(rn) ^ set(nn)) - set(RUNTIME_BOUNDS))
    if only:
        c.lines.append(f"NOTYPE symbols in one link only: {_some(only)}")
    # the MOD0 header as written
    heads = {}
    for tag, link in (("ref", ref), ("new", new)):
        m = link.defined("__nx_mod0", (STT_NOTYPE, STT_OBJECT, STT_FUNC))
        if len(m) != 1:
            c.fail(f"{tag}: {len(m)} definitions of __nx_mod0")
            return c
        heads[tag] = (m[0].value, link.read(m[0].value, MOD0_SIZE))
    (ra, rb), (na, nb) = heads["ref"], heads["new"]
    c.lines.append(f"MOD0 header: ref at {ra:#x}, new at {na:#x}, {MOD0_SIZE:#x} bytes")
    for off in range(0, MOD0_SIZE, 4):
        rw, nw = struct.unpack_from("<I", rb, off)[0], struct.unpack_from("<I", nb, off)[0]
        if off not in MOD0_FIELDS:
            if rw != nw:
                c.fail(f"MOD0 +{off:#x}: {rw:#010x} / {nw:#010x}")
            continue
        sym = MOD0_FIELDS[off]
        rt, nt = (ra + _sext(rw, 32)) & (1 << 64) - 1, (na + _sext(nw, 32)) & (1 << 64) - 1
        rv = [x.value for x in rall.get(sym, [])]
        nv = [x.value for x in nall.get(sym, [])]
        at = common(rf(rt), nf(nt))
        c.lines.append(f"MOD0 +{off:#x} -> {sym}: ref {rt:#x}, new {nt:#x}: {at or 'NOT the same place'}")
        if rv != [rt] or nv != [nt]:
            c.fail(f"MOD0 +{off:#x} does not point at {sym}")
        if at is None:
            c.fail(f"MOD0 +{off:#x} ({sym}) points at different places")
    if c.ok:
        c.lines.append("every other header word (magics, constants) the same bytes")
    return c


def compare(ref_elf, ref_map, new_elf, new_map, objs, *, block, old_kit, objdump, devkitpro="/opt/devkitpro"):
    """The ten checks of the two links (paths), the game objects objs, the block, the old kit and llvm-objdump."""
    rep = Report()
    with open(ref_map, encoding="utf-8", errors="replace") as f:
        rmap = parse_map(f.read())
    with open(new_map, encoding="utf-8", errors="replace") as f:
        nmap = parse_map(f.read())
    ref, new = Link(ref_elf, rmap), Link(new_elf, nmap)
    common = set(ref.by_name) & set(new.by_name)
    ref.index(common)
    new.index(common)
    rep.facts.append(f"maps: ref {rmap.kind}, new {nmap.kind}")
    with open(os.path.join(block, "final.args"), encoding="utf-8") as f:
        undefs = [a[len("--undefined="):] for a in f.read().split() if a.startswith("--undefined=")]
    runtime_o = os.path.join(block, "runtime.o")
    c9, eh = check_eh_frame(ref, new)
    log("check 1")
    rep.checks.append(check_sections(ref, new, eh))
    log("check 5")
    c5, overlaps = check_duplicates(runtime_o, objs)
    log("check 2")
    rep.checks.append(check_symbols(ref, new, undefs, overlaps, _merge_ranges(ref)))
    log("check 3")
    names = exit_path_names(os.path.join(old_kit, "rt", "nx_exit.o"), (ref, new))
    rep.checks.append(check_exit_code(ref, new, names, objdump))
    log("check 4 (two full disassemblies)")
    rep.checks.append(check_wraps(ref, new, objs, objdump))
    rep.checks.append(c5)
    log("check 6")
    rep.checks.append(check_module_and_dynamic(ref, new, objdump))
    log("check 7")
    rep.checks.append(check_tls(ref, new, runtime_o))
    log("check 8")
    rep.checks.append(check_guard(new_elf, devkitpro))
    rep.checks.append(c9)
    log("check 10")
    rep.checks.append(check_boundaries(ref, new))
    return rep


def render(rep, scrub=()):
    """The report as Markdown; each (path, placeholder) in scrub is replaced."""
    out = [f"Verdict: **{'PASS' if rep.ok else 'FAIL'}**", ""]
    out += [f"- {f}" for f in rep.facts]
    out.append("")
    for c in sorted(rep.checks, key=lambda c: c.num):
        out.append(f"### Check {c.num}: {c.title}: {'PASS' if c.ok else 'FAIL'}")
        out.append("")
        out += [f"- {x}" if not x.startswith("  ") else "  " + x for x in c.lines]
        if c.allowed:
            out += ["", "Allowed differences:", ""] + [f"- {x}" for x in c.allowed]
        out.append("")
    text = "\n".join(out)
    for path, ph in sorted(scrub, key=lambda p: -len(p[0])):
        if path:
            text = text.replace(path, ph)
    return text


# ---- the two links ----

def _run(cmd, what, env=None):
    t0 = time.monotonic()
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    if r.returncode != 0:
        raise CompareError(f"{what} failed (exit {r.returncode}): {(r.stdout + r.stderr).strip()[-2000:]}")
    for w in (r.stdout + r.stderr).strip().splitlines()[:20]:
        log(f"{what}: {w}")
    log(f"{what}: {time.monotonic() - t0:.0f} s")


def link_reference(old_kit, devkitpro, rsp, out_dir):
    """Today's link: devkitA64 g++ with the old kit's link.args."""
    os.makedirs(out_dir, exist_ok=True)
    base = os.path.join(out_dir, BASE)
    with open(os.path.join(old_kit, "link.args"), encoding="utf-8") as f:
        args = [a for a in f.read().splitlines() if a]
    gxx = os.path.join(devkitpro, "devkitA64", "bin", "aarch64-none-elf-g++")
    cmd = [gxx] + substitute(args, {kf.KIT: old_kit, kf.DEVKITPRO: devkitpro, kf.GUEST_RSP: "@" + rsp, kf.OUT: base})
    _run(cmd, "the reference link (g++)", dict(os.environ, DEVKITPRO=devkitpro))
    return base + ".elf", base + ".map"


def link_new(block, ld, rsp, out_dir):
    """The release's link: ld with the block's final.args, @KIT@/link/ being the block folder."""
    os.makedirs(out_dir, exist_ok=True)
    base = os.path.join(out_dir, BASE)
    with open(os.path.join(block, "final.args"), encoding="utf-8") as f:
        args = [a for a in f.read().splitlines() if a]
    prefix = kf.KIT + "/link/"
    args = [os.path.join(block, a[len(prefix):]) if a.startswith(prefix) else a for a in args]
    if [a for a in args if kf.KIT in a]:
        raise CompareError("final.args names the kit outside @KIT@/link/")
    cmd = [ld] + substitute(args, {kf.GUEST_RSP: "@" + rsp, kf.OUT: base})
    _run(cmd, f"the new link ({os.path.basename(ld)})")
    return base + ".elf", base + ".map"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--objs", required=True)
    ap.add_argument("--block", required=True)
    ap.add_argument("--old-kit", required=True)
    ap.add_argument("--ld", required=True)
    ap.add_argument("--objdump", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--devkitpro", default=os.environ.get("DEVKITPRO") or "/opt/devkitpro")
    ap.add_argument("--ref-elf")
    ap.add_argument("--ref-map")
    a = ap.parse_args(argv)
    if bool(a.ref_elf) != bool(a.ref_map):
        ap.error("--ref-elf and --ref-map go together")
    objs = sorted(glob.glob(os.path.join(os.path.abspath(a.objs), "*.o")))
    if not objs:
        print(f"compare_links: no objects in {a.objs}", file=sys.stderr)
        return 1
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    rsp = os.path.join(out, "guest.rsp")
    write_rsp(objs, rsp)
    try:
        if a.ref_elf:
            ref_elf, ref_map = a.ref_elf, a.ref_map
            log(f"reference: {ref_elf} (given)")
        else:
            ref_elf, ref_map = link_reference(os.path.abspath(a.old_kit), a.devkitpro, rsp, os.path.join(out, "ref"))
        new_elf, new_map = link_new(os.path.abspath(a.block), a.ld, rsp, os.path.join(out, "new"))
        rep = compare(ref_elf, ref_map, new_elf, new_map, objs, block=os.path.abspath(a.block),
                      old_kit=os.path.abspath(a.old_kit), objdump=a.objdump, devkitpro=a.devkitpro)
    except CompareError as e:
        print(f"compare_links: {e}", file=sys.stderr)
        return 1
    rep.facts.insert(0, f"new linker: {os.path.basename(a.ld)}; {len(objs)} game objects")
    text = render(rep)
    with open(os.path.join(out, "report.md"), "w", encoding="utf-8", newline="\n") as f:
        f.write(text + "\n")
    for c in sorted(rep.checks, key=lambda c: c.num):
        log(f"check {c.num} {'PASS' if c.ok else 'FAIL'}: {c.title}")
    log(f"{'PASS' if rep.ok else 'FAIL'}: {os.path.join(out, 'report.md')}")
    return 0 if rep.ok else 1


if __name__ == "__main__":
    sys.exit(main())
