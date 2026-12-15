#!/usr/bin/env python3
"""Generates the launcher placement tests' archives (tests/launcher/test_place.cpp; no game bytes, no network, M4b-R16):
.iro mods from tests/mods/make_test_mods.py's writer, .zip archives from Python's zipfile and .7z archives from py7zr
0.22.0 (tools/nx_workspace.sh). Each archive's expected contents are written beside it, under expected/.
usage: make_archives.py <outdir>"""
import os
import random
import sys
import zipfile

import py7zr

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "mods"))
from make_test_mods import write_iro  # noqa: E402

MB = 1 << 20


def iro_bytes(out, name, payload):
    """An IRO archive holding one raw entry, as bytes."""
    p = os.path.join(out, name + ".tmp")
    write_iro(p, [("data\\" + name + ".bin", 0, payload)])
    b = open(p, "rb").read()
    os.remove(p)
    return b


def put(out, rel, data):
    p = os.path.join(out, rel)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, "wb").write(data)
    return p


def make_zip(path, entries):
    """entries: [(name, bytes or None for a folder)]"""
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in entries:
            if data is None:
                z.writestr(zipfile.ZipInfo(name), b"")
            else:
                z.writestr(zipfile.ZipInfo(name), data, compress_type=zipfile.ZIP_DEFLATED)


def make_7z(path, src_dir, names, filters):
    """names (relative to src_dir, in order) into one solid block with the given coders"""
    with py7zr.SevenZipFile(path, "w", filters=filters) as z:
        for n in names:
            z.write(os.path.join(src_dir, n), n)


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    exp = os.path.join(out, "expected")
    rng = random.Random(7)

    # a plain .iro download
    put(out, "plain.iro", iro_bytes(out, "plain", b"plain mod " * 100))

    # zip: the first .iro, files before subfolders, recursively (x/sub/m.iro, not x/sub/a_dir/early.iro)
    m_iro = iro_bytes(out, "m", b"m mod " * 50)
    put(exp, "m.iro", m_iro)
    make_zip(os.path.join(out, "first_iro.zip"), [
        ("x/", None), ("x/readme.txt", b"read me\n"), ("x/aaa/notes.txt", b"notes\n"),
        ("x/sub/a_dir/early.iro", iro_bytes(out, "early", b"early")), ("x/sub/m.iro", m_iro)])

    # zip: the folder holding mod.xml, wherever it is
    make_zip(os.path.join(out, "mod_xml.zip"), [
        ("Wrapper/readme.txt", b"outside the mod\n"),
        ("Wrapper/Mod/mod.xml", b"<ModInfo><ID>11111111-0000-0000-0000-000000000001</ID><Name>Folder</Name></ModInfo>\n"),
        ("Wrapper/Mod/data/file.bin", bytes(range(256)) * 4)])

    # zip: no mod.xml, one top folder (Windows separators in the names)
    make_zip(os.path.join(out, "sole.zip"), [("Top\\a.txt", b"a\n"), ("Top\\b\\c.txt", b"c\n")])

    # zip: a folder mod in two versions (the crash-point tests swap one for the other)
    for v in (1, 2):
        make_zip(os.path.join(out, "folder_v%d.zip" % v), [
            ("Mod/mod.xml", b"<ModInfo><Name>Folder</Name><Version>%d</Version></ModInfo>\n" % v),
            ("Mod/v.txt", b"version %d\n" % v)])

    # zip: an entry that climbs out of the unpack folder
    make_zip(os.path.join(out, "evil.zip"), [("ok.txt", b"ok\n"), ("../evil.txt", b"evil\n")])

    # 7z: one .iro in one LZMA2 block with a 64 MB dictionary (the usual catalog mod)
    one = iro_bytes(out, "one", rng.randbytes(2 * MB) + b"tail" * 1000)
    put(exp, "one/One.iro", one)
    make_7z(os.path.join(out, "one.7z"), os.path.join(exp, "one"), ["One.iro"],
            [{"id": py7zr.FILTER_LZMA2, "preset": 1, "dict_size": 64 * MB}])

    # 7z: 20 files in one solid LZMA2 block (split from the block file by reads)
    names = []
    for i in range(20):
        n = "Multi/part%02d.bin" % i if i % 4 else "Multi/sub/part%02d.bin" % i
        put(exp, "multi/" + n, rng.randbytes(rng.randint(1, 300_000)) + bytes(rng.randint(0, 200_000)))
        names.append(n)
    put(exp, "multi/Multi/mod.xml", b"<ModInfo><Name>Multi</Name></ModInfo>\n")
    names.append("Multi/mod.xml")
    make_7z(os.path.join(out, "multi.7z"), os.path.join(exp, "multi"), names,
            [{"id": py7zr.FILTER_LZMA2, "preset": 1, "dict_size": 4 * MB}])

    # 7z: BCJ (x86) + LZMA2, 2 MB in one block: not streamable, decoded on the heap
    code = bytearray(rng.randbytes(2 * MB))
    for k in range(0, len(code) - 5, 97):
        code[k] = 0xE8   # x86 CALLs, which the BCJ filter rewrites
    put(exp, "bcj/Bcj.iro", bytes(code))
    make_7z(os.path.join(out, "bcj.7z"), os.path.join(exp, "bcj"), ["Bcj.iro"],
            [{"id": py7zr.FILTER_X86}, {"id": py7zr.FILTER_LZMA2, "preset": 1}])

    # 7z: 32 MB in one LZMA2 block with a 1 MB dictionary, so its decode takes many steps (the cancel test)
    big = rng.randbytes(32 * MB).translate(bytes(i & 15 for i in range(256)))
    put(exp, "big/Big.iro", big)
    make_7z(os.path.join(out, "big.7z"), os.path.join(exp, "big"), ["Big.iro"],
            [{"id": py7zr.FILTER_LZMA2, "preset": 0, "dict_size": 1 * MB}])
    os.remove(os.path.join(exp, "big", "Big.iro"))   # only its size matters (32 MB)

    # 7z: two blocks with their own dictionaries (1 MB, then 8 MB): py7zr's append mode adds a block (L8's log test)
    put(exp, "two/Two/mod.xml", b"<ModInfo><Name>Two</Name></ModInfo>\n")
    put(exp, "two/Two/a.bin", rng.randbytes(1 * MB))
    put(exp, "two/Two/b.bin", rng.randbytes(2 * MB))
    make_7z(os.path.join(out, "two_blocks.7z"), os.path.join(exp, "two"), ["Two/mod.xml", "Two/a.bin"],
            [{"id": py7zr.FILTER_LZMA2, "preset": 1, "dict_size": 1 * MB}])
    with py7zr.SevenZipFile(os.path.join(out, "two_blocks.7z"), "a",
                            filters=[{"id": py7zr.FILTER_LZMA2, "preset": 1, "dict_size": 8 * MB}]) as z:
        z.write(os.path.join(exp, "two", "Two/b.bin"), "Two/b.bin")

    # 7z: names that would leave the unpack folder. py7zr's public writers refuse them, so its _writestr (no check)
    # writes them as given (a backslash stays in the name on POSIX)
    for i, name in enumerate(("..\\evil.txt", "/abs.txt", "../x.txt")):
        with py7zr.SevenZipFile(os.path.join(out, "evil%d.7z" % i), "w") as z:
            z._writestr(b"evil\n", name)

    # not archives
    put(out, "rar.bin", b"Rar!\x1a\x07\x00")
    put(out, "html.bin", b"<!DOCTYPE html><html></html>")
    put(out, "html2.bin", b"<HTML><body>")
    put(out, "short.bin", b"PK\x03")
    put(out, "other.bin", b"hello world")
    put(out, "sevenz_sig.bin", bytes([0x37, 0x7A, 0xBC, 0xAF, 0x27, 0x1C]))
    print("archives ok")


if __name__ == "__main__":
    main()
