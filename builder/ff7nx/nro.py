"""The NRO writer: packs a linked AArch64 ELF, an icon, a NACP and (optionally) a romfs image into an NRO, byte for
byte as devkitPro's elf2nro does, so the player's builder needs neither elf2nro nor devkitPro.

Format and algorithm follow switch-tools' src/elf2nro.c (switchbrew/switch-tools, ISC licence; read at commit
22756068dd0ed6ff9734c59cb4f99ebd3f62555b). The file is:

  0x00  NroStart: 16 bytes inside the code segment (the entry branch and the MOD0 offset come from the ELF)
  0x10  NroHeader (0x70 bytes): "NRO0", version 0, size, flags, three {file offset, size} segment entries, bss size,
        a zero word, the build id (32 bytes, zero-padded), 32 pad bytes
  the three PT_LOAD segments (code, rodata, data), each at its p_vaddr with its size rounded up to 0x1000; the header
  overwrites the start of the code segment
  at `size` (the sum of the padded segment sizes, rounded up to 0x1000): the ASET header (magic, version 0, then
  {offset, size} for the icon, NACP and romfs, offsets counted from the ASET header) followed by those blobs.
"""
import struct

from .elf import ElfError, read_elf

PT_LOAD = 1
PAGE = 0x1000


class NroError(Exception):
    """The ELF cannot be packed as an NRO, or an input file is unreadable."""


def _up(n: int) -> int:
    return (n + PAGE - 1) & ~(PAGE - 1)


def _read(path: str, what: str) -> bytes:
    try:
        with open(path, "rb") as f:
            return f.read()
    except OSError as e:
        raise NroError(f"{what} {path}: {e.strerror}") from None


def write_nro(elf_path: str, out_path: str, icon: str, nacp: str, romfs) -> None:
    """Write the NRO to out_path. romfs is the path of a romfs image (build_romfs output) or None."""
    try:
        elf = read_elf(elf_path)
    except ElfError as e:
        raise NroError(str(e)) from None
    loads = [s for s in elf.segments if s.type == PT_LOAD]
    if len(loads) < 3:
        raise NroError(f"{elf_path}: expected 3 loadable segments and a bss, found {len(loads)} loadable")
    seg_entries = []
    out = bytearray()

    def put(offset: int, data: bytes):
        if len(out) < offset + len(data):
            out.extend(bytes(offset + len(data) - len(out)))
        out[offset:offset + len(data)] = data

    file_off = 0
    for seg in loads[:3]:
        size = _up(seg.filesz)
        if seg.offset + seg.filesz > len(elf.raw):
            raise NroError(f"{elf_path}: a segment's data lies outside the file")
        seg_entries.append((seg.vaddr, size))
        put(seg.vaddr, elf.raw[seg.offset:seg.offset + seg.filesz].ljust(size, b"\0"))
        file_off = _up(file_off + size)
    data_seg = loads[2]
    filesz_up = _up(data_seg.filesz)
    bss = _up(data_seg.memsz - filesz_up) if data_seg.memsz > filesz_up else 0
    build_id = (elf.build_id or b"")[:0x20].ljust(0x20, b"\0")

    header = bytearray(b"NRO0")
    header += struct.pack("<III", 0, file_off, 0)   # version, size, flags (AlignedHeader unset)
    for off, size in seg_entries:
        header += struct.pack("<II", off, size)
    header += struct.pack("<II", bss, 0)
    header += build_id + bytes(0x20)
    assert len(header) == 0x70
    put(0x10, bytes(header))

    blobs = [_read(icon, "icon"), _read(nacp, "NACP"), _read(romfs, "romfs") if romfs else None]
    aset = bytearray(b"ASET" + struct.pack("<I", 0))
    at = 0x38   # sizeof AssetHeader: 8 + three 16-byte sections
    body = b""
    for blob in blobs:
        if blob is None:   # no romfs: elf2nro leaves its entry zero
            aset += bytes(16)
            continue
        aset += struct.pack("<QQ", at, len(blob))
        at += len(blob)
        body += blob
    assert len(aset) == 0x38
    put(file_off, bytes(aset) + body)
    try:
        with open(out_path, "wb") as f:
            f.write(out)
    except OSError as e:
        raise NroError(f"{out_path}: {e.strerror}") from None
