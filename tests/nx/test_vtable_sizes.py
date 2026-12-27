"""tools/nx/vtable_sizes.py: a program with one class's table in two sizes is found, from its link map. Two tiny copies of a
class are compiled and linked by devkitA64, as a library's two versions met in 0.2.1 (its crash at Play).
"""
import importlib.util
import os
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
TOOL = ROOT / "tools/nx/vtable_sizes.py"
BIN = Path(os.environ.get("DEVKITPRO") or "/opt/devkitpro") / "devkitA64" / "bin"
pytestmark = pytest.mark.skipif(not (BIN / "aarch64-none-elf-g++").is_file(), reason="needs devkitA64")

# node: the class; with MORE its other version, with one virtual function more
SOURCE = """
struct node { virtual int kind() { return 1; }
#ifdef MORE
    virtual int line() { return 2; }
#endif
};
struct plain { virtual int kind() { return 3; } };
int ask(node *n);
int NAME() { node n; plain p; return ask(&n) + p.kind(); }
"""
MAIN = "struct node; int ask(node *) { return 0; } int one(); int two(); extern \"C\" void _start() { one(); two(); }"


def a64(tool, *args, cwd):
    subprocess.run([str(BIN / f"aarch64-none-elf-{tool}"), *args], cwd=cwd, check=True, capture_output=True, text=True)


def compile_(folder, name, *flags, source=SOURCE):
    (folder / f"{name}.cpp").write_text(source)
    a64("g++", "-c", "-fno-exceptions", "-fno-rtti", *flags, f"{name}.cpp", "-o", f"{name}.o", cwd=folder)


def program(folder, *two_flags, link=()):
    """main.o and one.o, and two.o from libtwo.a, which also has spare.o: the class's other version, that nothing asks for"""
    compile_(folder, "main", source=MAIN)
    compile_(folder, "one", "-DNAME=one")
    compile_(folder, "two", "-DNAME=two", *two_flags)
    compile_(folder, "spare", "-DNAME=spare", "-DMORE")
    a64("ar", "rcs", "libtwo.a", "two.o", "spare.o", cwd=folder)
    a64("ld", *link, "-Map=out.map", "main.o", "one.o", "libtwo.a", "-o", "out.elf", cwd=folder)
    return folder / "out.map"


def run(*args):
    return subprocess.run([sys.executable, "-I", str(TOOL), *map(str, args)], capture_output=True, text=True)


@pytest.mark.parametrize("link", [(), ("-r",)])   # a program, and the kit's runtime block
def test_two_versions_of_a_class_are_found(tmp_path, link):
    r = run(program(tmp_path, "-DMORE", link=link))
    assert r.returncode == 1, r.stdout + r.stderr
    assert r.stdout == "FAIL _ZTV4node: 24 bytes in one.o; 32 bytes in libtwo.a(two.o)\n"   # and nothing of plain


def test_one_version_passes(tmp_path):
    """The other version in the archive's spare.o, and in more.o beside it, is not in the program."""
    link_map = program(tmp_path)
    compile_(tmp_path, "more", "-DNAME=more", "-DMORE")
    with open(link_map, "a") as f:   # as in the game's map: data that the linker script writes itself
        f.write("                0x0000000000000010       0x10 QUAD 0x10 MAX (ALIGNOF (.tdata), ALIGNOF (.tbss))\n")
    r = run(link_map)
    assert r.returncode == 0, r.stdout + r.stderr
    assert r.stdout == "PASS  2 classes' tables in 2 objects and 1 archives: one size each\n"


def test_the_links_own_folder(tmp_path):
    (tmp_path / "block").mkdir()
    program(tmp_path, "-DMORE").rename(tmp_path / "block" / "out.map")
    assert run(tmp_path / "block" / "out.map").returncode == 2
    assert run(tmp_path / "block" / "out.map", "--dir", tmp_path).returncode == 1


def test_what_cannot_be_read_does_not_pass(tmp_path):
    link_map = program(tmp_path)
    assert run(tmp_path / "none.map").returncode == 2
    assert run(link_map, "--nm", tmp_path / "none").returncode == 2
    (tmp_path / "one.o").unlink()
    r = run(link_map)
    assert r.returncode == 2 and "one.o" in r.stderr
    link_map.write_text("LOAD main.o\n")   # no class in it
    assert run(link_map).returncode == 2


def test_a_map_not_understood_does_not_pass(tmp_path):
    """The archives' list under another heading: the objects alone have a table, and it has one size."""
    link_map = program(tmp_path, "-DMORE")
    text = link_map.read_text()
    assert text.startswith("Archive member included")
    link_map.write_text(text.replace("Archive member included", "Members taken from archives", 1))
    r = run(link_map)
    assert r.returncode == 2 and "libtwo.a(two.o)" in r.stderr, r.stdout + r.stderr
    link_map.write_text(text.replace(" 0x", " "))   # and no section's line known
    assert run(link_map).returncode == 2


def test_a_cut_map_does_not_pass(tmp_path):
    """Cut inside the list of the objects: what is left of it is whole in itself, and names one size"""
    link_map = program(tmp_path, "-DMORE", link=("-r",))
    text = link_map.read_text()
    link_map.write_text(text[:text.index("LOAD one.o\n")])
    r = run(link_map)
    assert r.returncode == 2 and "cut" in r.stderr, r.stdout + r.stderr


def test_an_nm_not_understood_does_not_pass(tmp_path):
    """An nm that names an archive's members another way, and one that gives a table no size"""
    link_map = program(tmp_path, "-DMORE")
    nm = tmp_path / "nm"
    for change, said in (("s/\\[/</; s/\\]/>/", "libtwo.a(two.o)"), ("s/\\(_ZTV[^ ]* V [0-9a-f]*\\).*/\\1/", "_ZTV")):
        nm.write_text(f"#!/bin/sh\n'{BIN}/aarch64-none-elf-nm' \"$@\" | sed '{change}'\n")
        nm.chmod(0o755)
        r = run(link_map, "--nm", nm)
        assert r.returncode == 2 and said in r.stderr, r.stdout + r.stderr


def test_a_thin_archive_before_the_mismatch(tmp_path):
    """Its member is listed by its own file, without the archive's name; the archives after it are read all the same."""
    program(tmp_path, "-DMORE")
    compile_(tmp_path, "thin", source="int thin() { return 4; }")
    compile_(tmp_path, "main", source=MAIN.replace("one(); two();", "thin(); one(); two();").replace("int one();", "int one(); int thin();"))
    a64("ar", "rcsT", "libthin.a", "thin.o", cwd=tmp_path)
    a64("ld", "-Map=out.map", "main.o", "one.o", "libthin.a", "libtwo.a", "-o", "out.elf", cwd=tmp_path)
    r = run(tmp_path / "out.map")
    assert r.returncode == 1, r.stdout + r.stderr
    assert r.stdout == "FAIL _ZTV4node: 24 bytes in one.o; 32 bytes in libtwo.a(two.o)\n"


def test_the_runtime_block_refuses_it(tmp_path):
    spec = importlib.util.spec_from_file_location("make_runtime_block", ROOT / "tools/nx/make_runtime_block.py")
    block = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(block)
    nm = str(BIN / "aarch64-none-elf-nm")
    link_map = program(tmp_path, "-DMORE", link=("-r",))
    with pytest.raises(block.KitError, match=r"two versions of one C\+\+ class.*_ZTV4node: 24 bytes in one\.o"):
        block.check_tables(nm, str(link_map), str(tmp_path))
    program(tmp_path, link=("-r",))
    block.check_tables(nm, str(link_map), str(tmp_path))
    with pytest.raises(block.KitError, match="cannot be checked"):
        block.check_tables(nm, str(tmp_path / "none.map"), str(tmp_path))
