"""tools/nx/freeze_names.py: the freeze watcher's lines (src/nx/nx_freeze_rules.h, whose own test pins their text) read back, and their
addresses looked up in an ELF: a return address one instruction back, where the call is."""
import importlib.util
import os
import subprocess
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOL = os.path.join(ROOT, "tools", "nx", "freeze_names.py")
GCC = os.path.join(os.environ.get("DEVKITPRO", "/opt/devkitpro"), "devkitA64/bin/aarch64-none-elf-gcc")
spec = importlib.util.spec_from_file_location("freeze_names", TOOL)
fn = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fn)

LOG = """nx: frames: mode 3 n 280 p50 16.7ms
nx: perf: freeze watcher: on: a picture of every thread when ...
nx: perf: freeze play 1 of 20 at 123.5 s: mode 3, stood still: game 312 ms, render 300 ms, mixer 0 ms; load steps 2; 3 thread(s) in 210 us
nx: perf: freeze thread main id 80 entry +0x0: pc +0x{pc:x} lr +0x{lr:x} sp 0x7f00 fp 0x7f20 from +0x{r1:x} 0x12345678
nx: perf: freeze thread game id 91 entry +0x{entry:x}: pc +0x{pc:x} lr +0x{r1:x} sp 0x7f00 fp 0x7f20 from +0x{r1:x}
nx: perf: freeze thread other id 94 entry +0x{entry:x}: not running
nx: perf: freeze: 1 picture(s) not taken: 8 waited to be written
"""


def test_lines_and_addresses():
    pics, other = fn.pictures(LOG.format(pc=0x100, lr=0x204, r1=0x308, entry=0x400).splitlines())
    assert len(pics) == 1 and len(other) == 2 and "not taken" in other[1]
    head, threads = pics[0]
    assert head.startswith("nx: perf: freeze play 1 of 20 at 123.5 s: mode 3") and [t["who"] for t in threads] == ["main id 80", "game id 91", "other id 94"]
    assert [t["running"] for t in threads] == [True, True, False]
    assert fn.frames(threads[0]) == [("at", "+0x100", False), ("lr", "+0x204", True), ("from", "+0x308", True), ("from", "0x12345678", True)]
    assert fn.frames(threads[1]) == [("at", "+0x100", False), ("from", "+0x308", True)], "lr once"
    assert (fn.offset("+0x100", False), fn.offset("+0x308", True), fn.offset("0x12345678", True)) == (0x100, 0x304, None)
    text = fn.report(pics, other, {0x100: "fsFileRead (a.c:1)", 0x304: "fill (b.c:2)", 0x400: "feeder (b.c:9)"})
    assert "  game id 91, began in feeder (b.c:9)\n    at   +0x100       fsFileRead (a.c:1)\n    from +0x308       fill (b.c:2)" in text
    assert "    from 0x12345678   outside the program" in text and "  other id 94, began in feeder (b.c:9): not running" in text


def test_an_elf(tmp_path):
    if not os.path.isfile(GCC):
        pytest.skip(f"devkitA64 is not at {GCC} (set DEVKITPRO)")
    src = tmp_path / "t.c"
    src.write_text("volatile int v;\n__attribute__((noinline)) void inner(void) { v = 1; }\n__attribute__((noinline)) void outer(void) { inner(); v = 2; }\n"
                   "void _start(void) { outer(); v = 3; }\n")
    elf = str(tmp_path / "t.elf")
    subprocess.run([GCC, "-g", "-O1", "-nostdlib", "-ffreestanding", "-Wl,-Ttext=0", str(src), "-o", elf], check=True, capture_output=True)
    nm = subprocess.run([GCC[:-3] + "nm", elf], check=True, capture_output=True, text=True).stdout
    at = {ln.split()[2]: int(ln.split()[0], 16) for ln in nm.splitlines() if len(ln.split()) == 3}
    dis = subprocess.run([GCC[:-3] + "objdump", "-d", elf], check=True, capture_output=True, text=True).stdout
    ret = [int(ln.split(":")[0], 16) + 4 for ln in dis.splitlines() if "\tbl\t" in ln]   # the two calls' return addresses
    in_outer = next(r for r in ret if at["outer"] < r <= at["outer"] + 0x20)
    in_start = next(r for r in ret if at["_start"] < r <= at["_start"] + 0x20)
    log = tmp_path / "nx.log"
    log.write_text(LOG.format(pc=at["inner"], lr=in_outer, r1=in_start, entry=at["_start"]))
    r = subprocess.run([sys.executable, "-I", TOOL, str(log), elf], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    rows = [ln.split() for ln in r.stdout.splitlines() if ln.startswith("    ")]
    assert [(x[0], x[2]) for x in rows[:3]] == [("at", "inner"), ("lr", "outer"), ("from", "_start")], r.stdout
    assert "(t.c:3)" in r.stdout and "began in _start (t.c:4)" in r.stdout


def test_no_picture_and_no_file(tmp_path):
    log = tmp_path / "nx.log"
    log.write_text("nx: frames: mode 3\n")
    elf = tmp_path / "x.elf"
    elf.write_text("")
    run = lambda *a: subprocess.run([sys.executable, "-I", TOOL, *map(str, a)], capture_output=True, text=True)
    r = run(log, elf)
    assert r.returncode == 1 and "no picture in this log" in r.stderr
    assert run(log, tmp_path / "none.elf").returncode == 2 and run(tmp_path / "none.log", elf).returncode == 2
