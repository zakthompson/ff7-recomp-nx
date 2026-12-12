#!/usr/bin/env python3
"""Compare two save states of the same moment taken at different guest-window bases
(FF7_SAVESTATE_TEST=1 slot 99, src/host/ff7_savestate.c): a state must hold guest addresses only.

usage: ss_compare.py STATE_A.ff7s STATE_B.ff7s [--max-words N]

Each state's base is read from the .sum beside it (slot99.sum: "crc .. ranges .. bytes .. base 0x..").
Fails (exit 1) when
  - the record lists differ, or any record other than guest memory (R_MEM) differs at all
    (CPU, config, heap free list, VirtualAlloc table, sound, files, cwd, hooks);
  - an R_MEM range differs in address or size;
  - more than N 4-byte words of guest memory differ (default 64; a run is not deterministic:
    tick counts, SYSTEMTIME, timestamps differ by a dozen or so words);
  - a differing word looks like a host pointer:
      * it is half of a 64-bit value inside either state's host window [base, base + 2 GB);
      * or it differs by exactly the difference of the two bases' low 32 bits (a host
        address truncated to 32 bits where a guest address belonged).
"""
import argparse
import re
import struct
import sys
import zlib
from pathlib import Path

R_MEM, R_END = 2, 0xFFFF
NAMES = {1: "R_CPU", 2: "R_MEM", 3: "R_FREE", 4: "R_VREGIONS", 5: "R_DSOUND", 6: "R_FILES", 7: "R_CWD",
         8: "R_HOOK", 9: "R_CONFIG", 10: "R_SHIMS", R_END: "R_END"}
WINDOW = 0x80000000


def load(path):
    d = Path(path).read_bytes()
    if d[:8] != b"FF7RSS\x1a\x01":
        sys.exit(f"ss_compare: {path}: not a save state")
    header_size, = struct.unpack_from("<I", d, 12)
    raw = zlib.decompress(d[header_size:])
    recs, at = [], 0
    while at + 8 <= len(raw):
        rid, n = struct.unpack_from("<II", raw, at)
        recs.append((rid, raw[at + 8:at + 8 + n]))
        if rid == R_END:
            break
        at += 8 + n
    s = Path(path).with_suffix(".sum").read_text()
    m = re.search(r"base 0x([0-9A-Fa-f]+)", s)
    if not m:
        sys.exit(f"ss_compare: {path}: no base in its .sum")
    return recs, int(m.group(1), 16)


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0] if 0 <= o and o + 4 <= len(b) else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--max-words", type=int, default=64)
    args = ap.parse_args()
    (ra, base_a), (rb, base_b) = load(args.a), load(args.b)
    print(f"ss_compare: A {args.a} (base 0x{base_a:X})")
    print(f"ss_compare: B {args.b} (base 0x{base_b:X})")
    fails = []
    if base_a == base_b:
        fails.append("both states were saved at the same base")
    if [r[0] for r in ra] != [r[0] for r in rb]:
        print("  records A", [NAMES.get(r[0], r[0]) for r in ra])
        print("  records B", [NAMES.get(r[0], r[0]) for r in rb])
        fails.append("the record lists differ")
        ra = rb = []
    windows = [(base_a, base_a + WINDOW), (base_b, base_b + WINDOW)]
    trunc = ((base_b & 0xFFFFFFFF) - (base_a & 0xFFFFFFFF)) & 0xFFFFFFFF
    words = 0
    for (rid, x), (_, y) in zip(ra, rb):
        name = NAMES.get(rid, str(rid))
        if rid != R_MEM:
            same = x == y
            print(f"  {name:10s} {len(x):8d} bytes  {'identical' if same else 'DIFFERENT'}")
            if not same:
                fails.append(f"{name} differs")
                for o in range(0, min(len(x), len(y)), 4):
                    if x[o:o + 4] != y[o:o + 4]:
                        print(f"      +{o}: {x[o:o + 4].hex()} {y[o:o + 4].hex()}")
            continue
        va_a, va_b = u32(x, 0), u32(y, 0)
        if va_a != va_b or len(x) != len(y):
            fails.append(f"R_MEM 0x{va_a:08X}+0x{len(x) - 4:X} vs 0x{va_b:08X}+0x{len(y) - 4:X}")
            continue
        ma, mb = x[4:], y[4:]
        diffs = [o for o in range(0, len(ma) - 3, 4) if ma[o:o + 4] != mb[o:o + 4]]
        words += len(diffs)
        print(f"  R_MEM      [0x{va_a:08X},+0x{len(ma):X})  {len(diffs)} word(s) differ")
        for o in diffs:
            a, b = u32(ma, o), u32(mb, o)
            why = []
            for mem in (ma, mb):
                for lo_o in (o - 4, o):           # the word as the high or the low half
                    lo, hi = u32(mem, lo_o), u32(mem, lo_o + 4)
                    if lo is None or hi is None:
                        continue
                    v = hi << 32 | lo
                    if any(w0 <= v < w1 for w0, w1 in windows):
                        why.append(f"64-bit 0x{v:X} in a host window")
            if trunc and a < WINDOW and (b - a) & 0xFFFFFFFF == trunc:
                why.append("a truncated host address (B - A = the bases' low-32 difference)")
            flag = "  HOST POINTER: " + "; ".join(sorted(set(why))) if why else ""
            if len(diffs) <= 32 or why:
                print(f"      0x{va_a + o:08X}  A {a:08X}  B {b:08X}{flag}")
            if why:
                fails.append(f"host pointer at guest 0x{va_a + o:08X}")
    print(f"ss_compare: {words} word(s) of guest memory differ (limit {args.max_words})")
    if words > args.max_words:
        fails.append(f"{words} words differ, more than {args.max_words}")
    if fails:
        print("ss_compare: FAIL: " + "; ".join(fails))
        return 1
    print("ss_compare: OK: only guest memory differs, in a few words, none of them a host pointer")
    return 0


if __name__ == "__main__":
    sys.exit(main())
