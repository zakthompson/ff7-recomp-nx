"""A BCJ2 encoder and a writer for a .7z of one block with it, for the launcher's test archives (make_archives.py): py7zr
writes no BCJ2, which 7-Zip picks by itself for programs (.exe, .dll) in a mod. The four streams as 7-Zip has them: the code
without its call and jump targets (LZMA), the CALL targets (LZMA), the JMP and Jcc targets (LZMA), and the range coder's bits
that say which were taken out (stored)."""
import lzma
import struct
import zlib


class _Bits:   # LZMA's range coder, one adaptive bit at a time
    def __init__(self):
        self.low, self.range, self.cache, self.pending, self.out = 0, 0xFFFFFFFF, 0, 1, bytearray()
        self.probs = [1024] * (2 + 256)

    def _shift(self):
        if self.low < 0xFF000000 or self.low > 0xFFFFFFFF:
            carry = self.low >> 32
            while self.pending:
                self.out.append((self.cache + carry) & 0xFF)
                self.cache = 0xFF
                self.pending -= 1
            self.cache = (self.low >> 24) & 0xFF
        self.pending += 1
        self.low = (self.low << 8) & 0xFFFFFFFF

    def put(self, i, bit):
        bound = (self.range >> 11) * self.probs[i]
        if bit:
            self.low += bound
            self.range -= bound
            self.probs[i] -= self.probs[i] >> 5
        else:
            self.range = bound
            self.probs[i] += (2048 - self.probs[i]) >> 5
        while self.range < 1 << 24:
            self.range = (self.range << 8) & 0xFFFFFFFF
            self._shift()

    def finish(self):
        for _ in range(5):
            self._shift()
        return bytes(self.out)


def encode(data):
    """(main, call, jump, rc)"""
    main, call, jump, rc = bytearray(), bytearray(), bytearray(), _Bits()
    prev, i, n = 0, 0, len(data)
    while i < n:
        b = data[i]
        main.append(b)
        i += 1
        if b & 0xFE != 0xE8 and not (prev == 0x0F and b & 0xF0 == 0x80):
            prev = b
            continue
        p = 2 + prev if b == 0xE8 else 1 if b == 0xE9 else 0
        take = n - i >= 4 and data[i + 3] in (0, 0xFF)   # a near target, as 7-Zip chooses
        rc.put(p, take)
        prev = b
        if take:
            target = (struct.unpack_from("<I", data, i)[0] + i + 4) & 0xFFFFFFFF
            (call if b == 0xE8 else jump).extend(struct.pack(">I", target))
            i += 4
            prev = data[i - 1]
    return bytes(main), bytes(call), bytes(jump), rc.finish()


def _num(v):   # 7z's variable-length number
    for k in range(8):
        if v < 1 << (7 * (k + 1)):
            return bytes([(0xFF00 >> k) & 0xFF | v >> (8 * k)]) + (v & ((1 << (8 * k)) - 1)).to_bytes(k, "little")
    return b"\xff" + v.to_bytes(8, "little")


def write_7z(path, files, named=True, listed=True):
    """files: [(name, bytes)], one solid BCJ2 block, the coders and bonds in the order 7-Zip writes them; named: with the
    files' names in the header; listed: with the list of files at all"""
    data = b"".join(d for _, d in files)
    main, call, jump, rc = encode(data)

    def lz(d, dict_size):
        f = [{"id": lzma.FILTER_LZMA1, "dict_size": dict_size, "lc": 3, "lp": 0, "pb": 2, "preset": 1}]
        return lzma.compress(d, lzma.FORMAT_RAW, filters=f), b"\x5d" + struct.pack("<I", dict_size)

    (pm, props_m), (pc, props_c), (pj, props_j) = lz(main, 1 << 22), lz(call, 1 << 20), lz(jump, 1 << 20)
    packs = [pm, rc, pc, pj]                      # the pack streams' order: PackStreams below
    lzma_coder = lambda p: b"\x23\x03\x01\x01" + _num(5) + p   # noqa: E731
    folder = (_num(4) + lzma_coder(props_j) + lzma_coder(props_c) + lzma_coder(props_m)
              + b"\x14\x03\x03\x01\x1b" + _num(4) + _num(1)     # BCJ2: four streams in, one out
              + _num(5) + _num(0) + _num(4) + _num(1) + _num(3) + _num(2)   # bonds: in-stream, coder
              + _num(2) + _num(6) + _num(1) + _num(0))
    sizes = [len(jump), len(call), len(main), len(data)]
    names = b"\0" + b"".join(n.encode("utf-16-le") + b"\0\0" for n, _ in files)
    header = (b"\x01\x04"
              + b"\x06" + _num(0) + _num(4) + b"\x09" + b"".join(_num(len(p)) for p in packs) + b"\0"
              + b"\x07\x0b" + _num(1) + b"\0" + folder + b"\x0c" + b"".join(map(_num, sizes)) + b"\0"
              + b"\x08\x0d" + _num(len(files)) + b"\x09" + b"".join(_num(len(d)) for _, d in files[:-1])
              + b"\x0a\x01" + b"".join(struct.pack("<I", zlib.crc32(d)) for _, d in files) + b"\0\0"
              + (b"\x05" + _num(len(files)) + (b"\x11" + _num(len(names)) + names if named else b"") + b"\0" if listed else b"") + b"\0")
    body = b"".join(packs)
    start = struct.pack("<QQI", len(body), len(header), zlib.crc32(header))
    with open(path, "wb") as f:
        f.write(b"7z\xbc\xaf\x27\x1c\0\x04" + struct.pack("<I", zlib.crc32(start)) + start + body + header)
