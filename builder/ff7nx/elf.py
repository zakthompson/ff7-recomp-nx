"""A small ELF64 reader (AArch64, little-endian) for the builder: the section and segment tables, the symbol table, the
GNU build id and the sha256 of .text. It reads both linked images (the game ELF the NRO writer packs) and relocatable
objects (ET_REL: Symbols there include the undefined ones, shndx 0), which is all the kit tools and the link checks
need, so the builder needs no objcopy or readelf from devkitPro.

Objects with more than 0xff00 sections (ELF extended numbering: e_shnum 0, e_shstrndx 0xffff, SHT_SYMTAB_SHNDX) are
read in full.

Standard library only. Anything that is not a well-formed ELF64 AArch64 file, or whose tables point outside the file,
raises ElfError.
"""
import hashlib
import struct
from dataclasses import dataclass, field

ELFCLASS64 = 2
ELFDATA2LSB = 1
EM_AARCH64 = 183

SHT_SYMTAB = 2
SHT_STRTAB = 3
SHT_NOTE = 7
SHT_NOBITS = 8
SHT_SYMTAB_SHNDX = 18

SHN_XINDEX = 0xFFFF   # e_shstrndx / st_shndx: the real value is in section 0's sh_link / the SYMTAB_SHNDX table

NT_GNU_BUILD_ID = 3

_EHDR = struct.Struct("<16sHHIQQQIHHHHHH")   # e_ident .. e_shstrndx: 64 bytes
_PHDR = struct.Struct("<IIQQQQQQ")           # 56 bytes
_SHDR = struct.Struct("<IIQQQQIIQQ")         # 64 bytes
_SYM = struct.Struct("<IBBHQQ")              # 24 bytes
_NHDR = struct.Struct("<III")


class ElfError(Exception):
    """The file is not a readable ELF64 AArch64 little-endian file."""


@dataclass
class Section:
    name: str
    type: int
    flags: int
    addr: int
    offset: int
    size: int
    align: int
    link: int = 0
    info: int = 0
    entsize: int = 0


@dataclass
class Segment:
    type: int
    flags: int
    offset: int
    vaddr: int
    filesz: int
    memsz: int
    align: int


@dataclass
class Symbol:
    name: str
    value: int
    size: int
    bind: int
    type: int
    shndx: int   # 0: undefined


@dataclass
class Elf:
    path: str
    etype: int
    entry: int
    raw: bytes = field(repr=False)
    sections: list = field(default_factory=list)
    segments: list = field(default_factory=list)

    def section(self, name):
        for s in self.sections:
            if s.name == name:
                return s
        return None

    def data(self, section) -> bytes:
        """The section's bytes (empty for NOBITS)."""
        if section.type == SHT_NOBITS:
            return b""
        return self.raw[section.offset:section.offset + section.size]

    def symbols(self) -> list:
        """The .symtab entries (without the null symbol at index 0), in table order."""
        tab_idx = next((i for i, s in enumerate(self.sections) if s.type == SHT_SYMTAB), None)
        if tab_idx is None:
            return []
        tab = self.sections[tab_idx]
        if tab.link >= len(self.sections) or self.sections[tab.link].type != SHT_STRTAB:
            raise ElfError(f"{self.path}: .symtab does not link to a string table")
        strs = self.data(self.sections[tab.link])
        body = self.data(tab)
        xndx = None
        for s in self.sections:
            if s.type == SHT_SYMTAB_SHNDX and s.link == tab_idx:
                xndx = self.data(s)
                break
        out = []
        for n in range(1, len(body) // _SYM.size):
            name, info, _other, shndx, value, size = _SYM.unpack_from(body, n * _SYM.size)
            if shndx == SHN_XINDEX:
                if xndx is None or (n + 1) * 4 > len(xndx):
                    raise ElfError(f"{self.path}: a symbol needs an extended section index but there is no table for it")
                shndx = struct.unpack_from("<I", xndx, n * 4)[0]
            out.append(Symbol(_cstr(strs, name, self.path), value, size, info >> 4, info & 0xF, shndx))
        return out

    @property
    def build_id(self):
        """The GNU build id (NT_GNU_BUILD_ID), or None. Like elf2nro, the first note of each SHT_NOTE section counts
        and the last such section wins."""
        found = None
        for s in self.sections:
            if s.type != SHT_NOTE:
                continue
            body = self.data(s)
            if len(body) < _NHDR.size:
                continue
            namesz, descsz, ntype = _NHDR.unpack_from(body, 0)
            name = body[_NHDR.size:_NHDR.size + namesz]
            desc_at = _NHDR.size + namesz
            if ntype == NT_GNU_BUILD_ID and namesz == 4 and name == b"GNU\0" and desc_at + descsz <= len(body):
                found = bytes(body[desc_at:desc_at + descsz])
        return found


def _cstr(table: bytes, off: int, path: str) -> str:
    if off >= len(table) and off != 0:
        raise ElfError(f"{path}: a name points outside its string table")
    end = table.find(b"\0", off)
    if end < 0:
        raise ElfError(f"{path}: an unterminated name in a string table")
    return table[off:end].decode("utf-8", errors="replace")


def _table(raw, off, count, entsize, minsize, what, path):
    if count and (entsize < minsize or off + count * entsize > len(raw)):
        raise ElfError(f"{path}: the {what} table lies outside the file")


def read_elf(path: str) -> Elf:
    try:
        with open(path, "rb") as f:
            raw = f.read()
    except OSError as e:
        raise ElfError(f"{path}: {e.strerror}") from None
    if len(raw) < _EHDR.size:
        raise ElfError(f"{path}: too short for an ELF header")
    (ident, etype, machine, _ver, entry, phoff, shoff, _flags, _ehsize, phentsize, phnum, shentsize, shnum,
     shstrndx) = _EHDR.unpack_from(raw, 0)
    if ident[:4] != b"\x7fELF":
        raise ElfError(f"{path}: not an ELF file")
    if ident[4] != ELFCLASS64 or ident[5] != ELFDATA2LSB:
        raise ElfError(f"{path}: not a 64-bit little-endian ELF file")
    if machine != EM_AARCH64:
        raise ElfError(f"{path}: expected AArch64 (machine {EM_AARCH64}), got machine {machine}")
    elf = Elf(path=path, etype=etype, entry=entry, raw=raw)

    _table(raw, phoff, phnum, phentsize, _PHDR.size, "program header", path)
    for i in range(phnum):
        p_type, p_flags, p_offset, p_vaddr, _paddr, p_filesz, p_memsz, p_align = _PHDR.unpack_from(
            raw, phoff + i * phentsize)
        elf.segments.append(Segment(p_type, p_flags, p_offset, p_vaddr, p_filesz, p_memsz, p_align))

    if shoff == 0:
        shnum = 0   # no section header table (the counts are then meaningless)
    elif shnum == 0:   # extended numbering: the count is section 0's sh_size
        _table(raw, shoff, 1, shentsize, _SHDR.size, "section header", path)
        shnum = _SHDR.unpack_from(raw, shoff)[5]
        if shnum >= 1 << 32 or shnum * _SHDR.size > len(raw):
            raise ElfError(f"{path}: the extended section count is larger than the file")
    _table(raw, shoff, shnum, shentsize, _SHDR.size, "section header", path)
    heads = [_SHDR.unpack_from(raw, shoff + i * shentsize) for i in range(shnum)]
    if heads and shstrndx == SHN_XINDEX:   # extended numbering: the index is section 0's sh_link
        shstrndx = heads[0][6]
    names = b""
    if heads and shstrndx != 0:   # 0: no name table, every name is empty
        if shstrndx >= len(heads):
            raise ElfError(f"{path}: the section name table index is out of range")
        _, st, _, _, so, ssz, *_ = heads[shstrndx]
        if st != SHT_NOBITS:
            if so + ssz > len(raw):
                raise ElfError(f"{path}: the section name table lies outside the file")
            names = raw[so:so + ssz]
    for name, st, flags, addr, off, size, link, info, align, entsize in heads:
        if st != SHT_NOBITS and st != 0 and off + size > len(raw):
            raise ElfError(f"{path}: a section's data lies outside the file")
        elf.sections.append(Section(_cstr(names, name, path) if shstrndx else "", st, flags, addr, off, size, align, link, info, entsize))
    return elf


def text_sha256(elf_path: str) -> str:
    """The sha256 (hex) of the .text section's bytes: what `objcopy -O binary --only-section=.text` writes."""
    elf = read_elf(elf_path)
    text = elf.section(".text")
    if text is None:
        raise ElfError(f"{elf_path}: has no .text")
    return hashlib.sha256(elf.data(text)).hexdigest()
