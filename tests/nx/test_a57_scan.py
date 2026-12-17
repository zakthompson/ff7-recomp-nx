"""tools/nx/a57_scan.py: the one A57 check (S1b pre-flight P2). It reads objdump -d's mnemonic column only, so a symbol
name in an operand (`bl ... <swprintf>`) never counts, and it knows the whole ARMv8.1+ set the A57 lacks (LSE with its
st* aliases, RCpc's ldapr and ldapur, and the rest), not the four names the plan's grep had.

The objdump here is a stand-in: a script that prints a fixed listing in devkitA64 objdump's layout
("<addr>:\t<raw> \t<mnemonic>\t<operands>"), so the test needs no devkitPro.
"""
import os
import stat
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCAN = ROOT / "tools/nx/a57_scan.py"
sys.path.insert(0, str(ROOT / "tools/nx"))
import a57_scan  # noqa: E402

HEAD = "\nf.o:     file format elf64-littleaarch64\n\n\nDisassembly of section .text:\n\n0000000000000000 <f>:\n"


def line(addr, raw, mnem, ops=""):
    return f"  {addr:x}:\t{raw} \t{mnem}" + (f"\t{ops}" if ops else "")


CLEAN = HEAD + "\n".join([
    line(0x0, "94000000", "bl", "0 <swprintf>"),          # the plan's grep counted this (swp...)
    line(0x4, "94000000", "bl", "0 <cas_helper>"),        # and this (cas...)
    line(0x8, "885f7c20", "ldxr", "w0, [x1]"),            # ARMv8.0 exclusives: the A57's atomics
    line(0xc, "88007c20", "stxr", "w0, w0, [x1]"),
    line(0x10, "88dffc20", "ldar", "w0, [x1]"),           # ARMv8.0 acquire (not RCpc's ldapr)
    line(0x14, "d503233f", "paciasp"),                    # hint space: a NOP on the A57
    line(0x18, "1ac04c00", "crc32x", "w0, w0, x0"),       # +crc: the A57 has it
    line(0x1c, "4e284800", "aese", "v0.16b, v0.16b"),     # +crypto: the A57 has it
    line(0x20, "d65f03c0", "ret"),
]) + "\n"


def stand_in(tmp_path, listing):
    out = tmp_path / "listing.txt"
    out.write_text(listing)
    exe = tmp_path / "objdump"
    exe.write_text(f"#!/bin/sh\ncat '{out}'\n")
    exe.chmod(exe.stat().st_mode | stat.S_IXUSR)
    elf = tmp_path / "x.elf"
    elf.write_bytes(b"\x7fELF")
    return exe, elf


def run(exe, elf):
    return subprocess.run([sys.executable, "-I", str(SCAN), str(elf), "--objdump", str(exe)], capture_output=True,
                          text=True)


def test_symbol_names_do_not_count(tmp_path):
    exe, elf = stand_in(tmp_path, CLEAN)
    r = run(exe, elf)
    assert r.returncode == 0, r.stdout + r.stderr
    assert r.stdout.splitlines()[0] == "0"


def test_one_ldaddal_counts_one(tmp_path):
    exe, elf = stand_in(tmp_path, CLEAN + line(0x24, "b8e00041", "ldaddal", "w0, w1, [x2]") + "\n")
    r = run(exe, elf)
    assert r.returncode == 1
    assert r.stdout.splitlines()[0] == "1"
    assert "ldaddal" in r.stderr and "<f>" in r.stderr   # what and where


def test_the_whole_set(tmp_path):
    bad = [("ldaddal", "w0, w1, [x2]"), ("stadd", "w0, [x1]"), ("staddlb", "w0, [x1]"), ("casal", "x0, x1, [x2]"),
           ("caspal", "x0, x1, x2, x3, [x4]"), ("swpb", "w0, w1, [x2]"), ("ldsetl", "w0, w1, [x2]"),
           ("ldclrah", "w0, w1, [x2]"), ("ldeor", "w0, w1, [x2]"), ("ldsmaxal", "x0, x1, [x2]"),
           ("ldumin", "w0, w1, [x2]"), ("stumaxl", "w0, [x1]"), ("ldapr", "w0, [x1]"), ("ldaprb", "w0, [x1]"),
           ("ldapur", "w0, [x1, #4]"), ("ldapursw", "x0, [x1]"), ("stlur", "w0, [x1]"), ("ldlar", "w0, [x1]"),
           ("sqrdmlah", "v0.4s, v1.4s, v2.4s"), ("sdot", "v0.4s, v1.16b, v2.16b"), ("fjcvtzs", "w0, d0"),
           ("fcmla", "v0.4s, v1.4s, v2.4s, #0"), ("retaa", ""), ("eor3", "v0.16b, v1.16b, v2.16b, v3.16b"),
           ("bfdot", "v0.4s, v1.8h, v2.8h"), ("smmla", "v0.4s, v1.16b, v2.16b"), ("cfinv", ""),
           ("frint32x", "s0, s1"), ("add", "z0.d, z1.d, z2.d")]   # the last one: SVE, by its z registers
    listing = HEAD + "\n".join(line(4 * i, "00000000", m, o) for i, (m, o) in enumerate(bad)) + "\n"
    n, hits = a57_scan.scan_text(listing)
    assert n == len(bad), [h for h in hits]
    good = ["ldxr", "stlxr", "ldaxr", "ldar", "stlr", "ldxp", "casino_helper", "swprintf", "ldadd_helper"]
    listing = HEAD + "\n".join(line(4 * i, "00000000", m, "w0, [x1]") for i, m in enumerate(good)) + "\n"
    assert a57_scan.scan_text(listing)[0] == 0


def test_missing_file_is_an_error(tmp_path):
    exe, _ = stand_in(tmp_path, CLEAN)
    r = run(exe, tmp_path / "nope.elf")
    assert r.returncode == 2 and "nope.elf" in r.stderr


def test_objdump_failure_is_an_error(tmp_path):
    exe = tmp_path / "objdump"
    exe.write_text("#!/bin/sh\necho broken >&2\nexit 1\n")
    exe.chmod(exe.stat().st_mode | stat.S_IXUSR)
    elf = tmp_path / "x.elf"
    elf.write_bytes(b"\x7fELF")
    r = run(exe, elf)
    assert r.returncode == 2 and "objdump" in r.stderr


def test_empty_listing_is_an_error(tmp_path):
    exe, elf = stand_in(tmp_path, HEAD)   # no instruction line: the format changed, or the file has no code
    r = run(exe, elf)
    assert r.returncode == 2 and "no instruction" in r.stderr
