"""The ELF reader and NRO writer against devkitPro's elf2nro, objcopy and readelf (fixtures from
tools/nx/make_nro_golden.sh; see tests/builder/data/nro/README.md)."""
import hashlib
import json
import os
import subprocess

import pytest

from ff7nx import nro
from ff7nx.elf import ElfError, read_elf, text_sha256
from ff7nx.nro import write_nro

DATA = os.path.join(os.path.dirname(__file__), "data", "nro")
TINY_TEXT_SHA256 = "28c73258cae5067b4137debb45c71921ccdddb123100f054fd8579b236b6a53a"   # from the README
# read at import: conftest's autouse fixture removes $DEVKITPRO from every test's environment
REAL_ELF = os.environ.get("FF7NX_REAL_ELF")
REAL_KIT = os.environ.get("FF7NX_REAL_KIT")
REAL_DKP = os.environ.get("DEVKITPRO")
RUNTIME_O = os.environ.get("FF7NX_RUNTIME_O")
TINY_BUILD_ID = "fbfc0042b2f48120b5a0ca935f6fe5e1581fa2fa"


def d(name):
    return os.path.join(DATA, name)


def read(path):
    with open(path, "rb") as f:
        return f.read()


def test_nro_matches_elf2nro(tmp_path):
    out = str(tmp_path / "out.nro")
    write_nro(d("tiny.elf"), out, d("tiny.icon.jpg"), d("tiny.nacp"), None)
    assert read(out) == read(d("tiny.nro"))


def test_nro_with_romfs_matches_elf2nro(tmp_path):
    out = str(tmp_path / "out.nro")
    write_nro(d("tiny.elf"), out, d("tiny.icon.jpg"), d("tiny.nacp"), d("tiny.romfs"))
    assert read(out) == read(d("tiny-romfs.nro"))


def test_text_sha256_matches_objcopy():
    assert text_sha256(d("tiny.elf")) == TINY_TEXT_SHA256


def test_build_id_read():
    assert read_elf(d("tiny.elf")).build_id == bytes.fromhex(TINY_BUILD_ID)


def test_sections_segments_and_symbols():
    e = read_elf(d("tiny.elf"))
    text = e.section(".text")
    assert text and text.addr == 0 and text.size == 0x48 and e.data(text)[:4] == bytes.fromhex("02000014")
    assert e.section(".nope") is None
    assert e.data(e.section(".bss")) == b""
    assert [s.type for s in e.segments].count(1) == 3
    syms = {s.name: s for s in e.symbols()}
    assert syms["tiny_main"].shndx != 0 and syms["tiny_main"].type == 2


def test_relocatable_object_lists_undefined_symbols():
    e = read_elf(d("tiny-undef-exit.o"))
    by_name = {s.name: s for s in e.symbols()}
    assert by_name["exit"].shndx == 0
    assert by_name["tiny_undef_caller"].shndx != 0
    assert e.segments == []


def test_rejects_non_elf_and_truncated(tmp_path):
    junk = tmp_path / "junk"
    junk.write_bytes(os.urandom(256))
    with pytest.raises(ElfError):
        read_elf(str(junk))
    raw = bytearray(read(d("tiny.elf")))
    raw[4] = 1   # ELFCLASS32
    elf32 = tmp_path / "elf32"
    elf32.write_bytes(bytes(raw))
    with pytest.raises(ElfError):
        read_elf(str(elf32))
    cut = tmp_path / "cut"
    cut.write_bytes(read(d("tiny.elf"))[:100])
    with pytest.raises(ElfError):
        read_elf(str(cut))
    with pytest.raises(ElfError):
        read_elf(str(tmp_path / "missing"))


def test_write_nro_errors(tmp_path):
    with pytest.raises(nro.NroError):   # a relocatable object has no loadable segments
        write_nro(d("tiny-undef-exit.o"), str(tmp_path / "o.nro"), d("tiny.icon.jpg"), d("tiny.nacp"), None)
    with pytest.raises(nro.NroError):
        write_nro(d("tiny.elf"), str(tmp_path / "o.nro"), str(tmp_path / "no-icon"), d("tiny.nacp"), None)


@pytest.mark.skipif(not (REAL_ELF and REAL_KIT and REAL_DKP),
                    reason="needs FF7NX_REAL_ELF (a game ELF), FF7NX_REAL_KIT (its kit folder) and DEVKITPRO")
def test_real_game_elf_matches_elf2nro(tmp_path):
    elf, kit = REAL_ELF, REAL_KIT
    tools = os.path.join(REAL_DKP, "tools", "bin")
    with open(os.path.join(kit, "nacp.json")) as f:
        meta = json.load(f)
    nacp = str(tmp_path / "game.nacp")
    romfs = str(tmp_path / "game.romfs")
    icon = os.path.join(kit, "sd", "icon.jpg")
    subprocess.run([os.path.join(tools, "nacptool"), "--create", meta["name"], meta["author"], meta["version"], nacp],
                   check=True, capture_output=True)
    subprocess.run([os.path.join(tools, "build_romfs"), os.path.join(kit, "romfs"), romfs],
                   check=True, capture_output=True)
    want = str(tmp_path / "want.nro")
    subprocess.run([os.path.join(tools, "elf2nro"), elf, want, f"--icon={icon}", f"--nacp={nacp}",
                    f"--romfs={romfs}"], check=True, capture_output=True)
    got = str(tmp_path / "got.nro")
    write_nro(elf, got, icon, nacp, romfs)
    assert hashlib.sha256(read(got)).hexdigest() == hashlib.sha256(read(want)).hexdigest()
    assert read(got) == read(want)


def _extended_object(n_sections=0xFF10):
    """A hand-built ET_REL with extended numbering: e_shnum 0 and e_shstrndx 0xffff (the count in section 0's size,
    the name table index in its link), n_sections sections, a symtab with one symbol whose shndx is 0xffff (its real
    index in a SYMTAB_SHNDX table)."""
    import struct
    shstr = b"\0.shstrtab\0.symtab\0.strtab\0.symtab_shndx\0"
    nm = {k: shstr.index(b"\0" + k.encode() + b"\0") + 1 for k in (".shstrtab", ".symtab", ".strtab", ".symtab_shndx")}
    strtab = b"\0foo\0"
    symtab = bytes(24) + struct.pack("<IBBHQQ", 1, 0x12, 0, 0xFFFF, 0, 0)
    shndx = struct.pack("<II", 0, n_sections - 1)
    blobs = [shstr, symtab, strtab, shndx]
    off = 64
    offs = []
    for b in blobs:
        offs.append(off)
        off += len(b)
    shoff = (off + 7) & ~7

    def sh(name=0, typ=0, offset=0, size=0, link=0, info=0, entsize=0):
        return struct.pack("<IIQQQQIIQQ", name, typ, 0, 0, offset, size, link, info, 1, entsize)[:64]
    heads = [sh(typ=0, size=n_sections, link=1)]   # section 0 carries the count and the name table index
    heads.append(sh(nm[".shstrtab"], 3, offs[0], len(shstr)))                      # 1
    heads.append(sh(nm[".symtab"], 2, offs[1], len(symtab), link=3, info=1, entsize=24))   # 2
    heads.append(sh(nm[".strtab"], 3, offs[2], len(strtab)))                       # 3
    heads.append(sh(nm[".symtab_shndx"], 18, offs[3], len(shndx), link=2, entsize=4))      # 4
    heads += [sh(nm[".strtab"], 1) for _ in range(n_sections - 5)]
    ehdr = struct.pack("<16sHHIQQQIHHHHHH", b"\x7fELF\x02\x01\x01" + bytes(9), 1, 183, 1, 0, 0, shoff, 0, 64, 0, 0, 64,
                       0, 0xFFFF)
    return ehdr + b"".join(blobs) + bytes(shoff - (64 + sum(len(b) for b in blobs))) + b"".join(heads)


def test_extended_section_numbering(tmp_path):
    p = tmp_path / "ext.o"
    p.write_bytes(_extended_object())
    e = read_elf(str(p))
    assert len(e.sections) == 0xFF10
    assert e.sections[1].name == ".shstrtab" and e.sections[4].name == ".symtab_shndx"
    assert [(s.name, s.shndx) for s in e.symbols()] == [("foo", 0xFF0F)]


def test_extended_numbering_without_table_is_an_error(tmp_path):
    raw = bytearray(_extended_object(8))
    p = tmp_path / "bad.o"
    # a section count larger than the file can hold must not read as an empty object
    import struct
    sh0 = struct.unpack_from("<Q", raw, 40)[0]
    struct.pack_into("<Q", raw, sh0 + 32, 10 ** 9)
    p.write_bytes(bytes(raw))
    with pytest.raises(ElfError):
        read_elf(str(p))


@pytest.mark.skipif(not os.environ.get("FF7NX_RUNTIME_O"), reason="needs FF7NX_RUNTIME_O (spike runtime.o)")
def test_real_runtime_o_reads_all_sections():
    e = read_elf(RUNTIME_O)
    assert len(e.sections) > 279000
    assert any(s.name == "main" and s.shndx != 0 for s in e.symbols())
