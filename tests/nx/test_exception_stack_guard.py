"""Guard: __libnx_exception_handler (src/nx/nx_initheap.c) has a stack it fits in.

libnx runs the handler on __nx_exception_stack, whose weak default is 0x400 bytes (1 KB). nx_logf's frame alone is
0x520 bytes (`sub sp, sp, #0x520`), and vsnprintf and the fflush/fsync below it go deeper, so on the default the handler
wrote below its stack, into __nx_exceptiondump, argv and service state. nx_initheap.c (the nx_entry object every NRO
links, both consoles) defines strong __nx_exception_stack (16-byte aligned) and __nx_exception_stack_size as libnx
does: u8 array and u64 size = sizeof the array. The built ELFs are checked with nm when present (both symbols global,
the stack at least 16 KB): the weak libnx copies must lose.

Run by pytest (tools/nx_check.sh).
"""
import os
import re
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
MIN = 16 * 1024


def source():
    text = (ROOT / "src/nx/nx_initheap.c").read_text()
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def test_stack_defined_strong_and_large():
    s = source()
    m = re.search(r"#define\s+NX_EXCEPTION_STACK_SIZE\s+\(?\s*(\d+)\s*\*\s*1024\s*\)?", s)
    assert m, "NX_EXCEPTION_STACK_SIZE (<n> * 1024) not found in nx_initheap.c"
    assert int(m.group(1)) * 1024 >= MIN
    stack = re.search(r"^\s*(?:[\w()]+\s+)*u8\s+__nx_exception_stack\s*\[\s*NX_EXCEPTION_STACK_SIZE\s*\]\s*"
                      r"__attribute__\s*\(\(\s*aligned\s*\(\s*16\s*\)\s*\)\)\s*;", s, re.M)
    assert stack, "u8 __nx_exception_stack[NX_EXCEPTION_STACK_SIZE] __attribute__((aligned(16))); not found"
    assert "weak" not in stack.group(0) and "static" not in stack.group(0)
    size = re.search(r"^\s*u64\s+__nx_exception_stack_size\s*=\s*sizeof\s*\(?\s*__nx_exception_stack\s*\)?\s*;", s, re.M)
    assert size, "u64 __nx_exception_stack_size = sizeof(__nx_exception_stack); not found"


ELFS = ["build/nx1-game-s1a3/ff7-recomp-nx.elf", "build/nx2-game-t4/ff7-recomp-nx.elf"]
NM = os.path.join(os.environ.get("DEVKITPRO", "/opt/devkitpro"), "devkitA64/bin/aarch64-none-elf-nm")


@pytest.mark.parametrize("elf", ELFS)
def test_built_elf_uses_the_strong_stack(elf):
    path = ROOT / elf
    if not path.exists() or not os.path.exists(NM):
        pytest.skip(f"{elf} or nm not present")
    if path.stat().st_mtime < (ROOT / "src/nx/nx_initheap.c").stat().st_mtime:
        pytest.skip(f"{elf} is older than nx_initheap.c")
    out = subprocess.run([NM, "-S", str(path)], capture_output=True, text=True, check=True).stdout
    syms = {}
    for line in out.splitlines():
        f = line.split()
        if len(f) == 4 and f[3] in ("__nx_exception_stack", "__nx_exception_stack_size"):
            syms[f[3]] = (int(f[1], 16), f[2])
    assert syms["__nx_exception_stack"][1] in ("B", "D"), syms   # global, not V/v (weak)
    assert syms["__nx_exception_stack"][0] >= MIN, syms
    assert syms["__nx_exception_stack_size"][1] in ("D", "R"), syms
