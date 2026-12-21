// iro.cpp - see iro.hpp.
#include "iro.hpp"
#include "pace_gate.hpp"
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include "lzs.h"
#include "../host/ff7_perf.h"
#include "../hle/ff7_files.h"   // ff7_files_seek_set: a read at the current position keeps the 64 KB buffer
#include "../host/ff7_trail.h"
extern "C" {
#include "LzmaDec.h"
}

namespace ff7mods {

namespace {
constexpr uint32_t kSig = 0x534F5249u;           // "IROS"
constexpr uint32_t kMinVersion = 0x10000u, kMaxVersion = 0x10002u;
constexpr uint32_t kCompressMask = 0xFu, kLZS = 1u, kLZMA = 2u;
constexpr uint32_t kRudeFlags = 0xFF0000u;       // obfuscated entries: not supported, as in 7th Heaven

std::string utf16le_to_utf8(const uint8_t *p, size_t bytes) {
    std::string s;
    for (size_t i = 0; i + 1 < bytes; i += 2) {
        uint32_t c = p[i] | (p[i + 1] << 8);
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < bytes) {          // surrogate pair
            uint32_t lo = p[i + 2] | (p[i + 3] << 8);
            c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
            i += 2;
        }
        if (c < 0x80) s += (char)c;
        else if (c < 0x800) { s += (char)(0xC0 | (c >> 6)); s += (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { s += (char)(0xE0 | (c >> 12)); s += (char)(0x80 | ((c >> 6) & 0x3F)); s += (char)(0x80 | (c & 0x3F)); }
        else { s += (char)(0xF0 | (c >> 18)); s += (char)(0x80 | ((c >> 12) & 0x3F)); s += (char)(0x80 | ((c >> 6) & 0x3F)); s += (char)(0x80 | (c & 0x3F)); }
    }
    return s;
}

void *lz_alloc(ISzAllocPtr, size_t n) { return std::malloc(n); }
void lz_free(ISzAllocPtr, void *p) { std::free(p); }
const ISzAlloc kLzAlloc = { lz_alloc, lz_free };

void put_vec(void *ctx, const uint8_t *d, size_t n) {
    auto *v = static_cast<std::vector<uint8_t> *>(ctx);
    v->insert(v->end(), d, d + n);
}

// n bytes at off of an archive's file (fewer at its end): the archive's reads and its readers'
size_t read_upto_file(std::FILE *f, uint64_t off, void *buf, size_t n) {
#if defined(_WIN32)
    if (_fseeki64(f, (long long)off, SEEK_SET) != 0) return 0;
#else
    if (ff7_files_seek_set(f, (off_t)off) != 0) return 0;   // f is read-only ("rb")
#endif
    return std::fread(buf, 1, n, f);
}

// an entry read is ~24 card reads, not ~1500 (S1c lever 3)
void set_read_buffer(std::FILE *f, const std::string &path) {
    if (std::setvbuf(f, nullptr, _IOFBF, 64 * 1024) != 0) {
        static int said;   // constant-initialised, trivially destructible (the console exit path)
        if (!__atomic_exchange_n(&said, 1, __ATOMIC_RELAXED))
            std::fprintf(stderr, "[mods] setvbuf(65536) refused for %s (no memory?): .iro archives keep stdio's own buffer\n",
                         path.c_str());
    }
}

uint64_t now_ns() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// copy_stored's loop over a read function (the archive's, or a reader's): see iro.hpp. t (may be null): the time of the
// reads and of the writes. gate (may be null): each piece's read and its write are each one paced file operation (S1c
// Task 16); the time a piece was held back is in neither timer.
template <class Read>
bool copy_stored_with(const Read &read_at, const IroArchive::Entry &e, std::FILE *out, const std::function<bool()> &cancelled,
                      IroCopyTimes *t, PaceGate *gate) {
    if ((e.flags & 0xFu) != 0) return false;
    constexpr uint64_t kPiece = 1u << 20;
    std::vector<uint8_t> buf((size_t)std::min<uint64_t>(e.length, kPiece));
    for (uint64_t off = 0; off < e.length;) {
        if (cancelled && cancelled()) return false;
        const size_t n = (size_t)std::min<uint64_t>(kPiece, e.length - off);
        bool got, put;
        {
            PaceGate::Op op(gate);
            const uint64_t t0 = t ? now_ns() : 0;   // after the poll and the gate: neither is the copy's time
            got = read_at(e.offset + off, buf.data(), n);
            if (t) t->read_ns += now_ns() - t0;
        }
        if (!got) return false;
        {
            PaceGate::Op op(gate);
            const uint64_t t1 = t ? now_ns() : 0;
            put = std::fwrite(buf.data(), 1, n, out) == n;
            if (t) t->write_ns += now_ns() - t1;
        }
        if (!put) return false;
        off += n;
    }
    return true;
}
}  // namespace

IroArchive::~IroArchive() { if (f_) std::fclose(f_); }

std::string IroArchive::key(const std::string &name) {
    std::string k = name;
    for (char &c : k) c = c == '/' ? '\\' : (char)std::tolower((unsigned char)c);
    return k;
}

bool IroArchive::read_at(uint64_t off, void *buf, size_t n) const { return read_upto(off, buf, n) == n; }

size_t IroArchive::read_upto(uint64_t off, void *buf, size_t n) const {
    FF7R_PERF_T0(t0);   // FF7_PERF: every .iro read (the directory, extraction, stored entries) on the game thread
    const size_t got = read_upto_file(f_, off, buf, n);
    FF7R_PERF(ff7r_perf_read(t0, got));
    return got;
}

bool IroArchive::open(const std::string &path) {
    path_ = path;
    f_ = std::fopen(path.c_str(), "rb");
    if (!f_) { err_ = "cannot open"; return false; }
    set_read_buffer(f_, path);
    uint32_t hdr[4];
    if (!read_at(0, hdr, sizeof hdr) || hdr[0] != kSig) { err_ = "not an IRO archive"; return false; }
    const uint32_t version = hdr[1];
    if (version < kMinVersion || version > kMaxVersion) { err_ = "unsupported IRO version"; return false; }
    uint64_t pos = hdr[3];
    int32_t count = 0;
    for (int hops = 0;; hops++) {                       // a patched archive relocates its directory
        if (hops > 8 || !read_at(pos, &count, 4)) { err_ = "bad directory"; return false; }
        if (count != -1) break;
        uint64_t next;
        if (!read_at(pos + 4, &next, 8)) { err_ = "bad directory link"; return false; }
        pos = next;
    }
    if (count < 0) { err_ = "bad directory count"; return false; }
    pos += 4;
    // The directory is read in blocks, not two small reads per entry: an archive lists tens of
    // thousands of files, and each small read is a round trip to the SD card (issue #76).
    std::vector<uint8_t> dir;                           // [dir_at, dir_at + dir.size()) of the file
    uint64_t dir_at = pos;
    auto need = [&](uint64_t off, size_t n) -> const uint8_t * {
        if (off < dir_at || off + n > dir_at + dir.size()) {
            constexpr size_t kBlock = 256 * 1024;
            dir.resize(std::max(n, kBlock));
            dir_at = off;
            dir.resize(read_upto(off, dir.data(), dir.size()));
            if (dir.size() < n) return nullptr;
        }
        return dir.data() + (off - dir_at);
    };
    entries_.reserve(std::min<size_t>((size_t)count, 1u << 20));
    // after the name: flags, offset (4 or 8 bytes), length
    const uint32_t fixed = version < 0x10001u ? 12u : 16u;
    for (int32_t i = 0; i < count; i++) {
        uint16_t sz[2] = { 0, 0 };
        const uint8_t *p = need(pos, 4);
        if (p) std::memcpy(sz, p, 4);
        if (!p || sz[0] < 4u + sz[1] + fixed) { err_ = "bad directory entry"; return false; }
        p = need(pos, sz[0]);
        if (!p) { err_ = "truncated directory"; return false; }
        p += 4;
        Entry e;
        e.name = utf16le_to_utf8(p, sz[1]);
        p += sz[1];
        std::memcpy(&e.flags, p, 4); p += 4;
        if (version < 0x10001u) { int32_t o; std::memcpy(&o, p, 4); e.offset = (uint32_t)o; p += 4; }
        else { std::memcpy(&e.offset, p, 8); p += 8; }
        std::memcpy(&e.length, p, 4);
        pos += sz[0];
        if (e.flags & kRudeFlags) { err_ = "obfuscated entry " + e.name + " (not supported)"; return false; }
        lookup_[key(e.name)] = entries_.size();
        entries_.push_back(std::move(e));
    }
    return true;
}

const IroArchive::Entry *IroArchive::find(const std::string &name) const {
    auto it = lookup_.find(key(name));
    return it == lookup_.end() ? nullptr : &entries_[it->second];
}

int64_t IroArchive::size(const std::string &name) const {
    const Entry *e = find(name);
    if (!e) return -1;
    if ((e->flags & kCompressMask) == kLZMA) {
        int32_t dec;
        return read_at(e->offset, &dec, 4) ? dec : -1;
    }
    if ((e->flags & kCompressMask) == kLZS) {          // size only known by decoding
        std::vector<uint8_t> v;
        return read(name, v) ? (int64_t)v.size() : -1;
    }
    return e->length;
}

unsigned IroArchive::lzma_sizes(const std::vector<const Entry *> &es, std::vector<int64_t> &out, PaceGate *gate) const {
    constexpr size_t kBlock = 64 * 1024;
    out.assign(es.size(), -1);
    std::vector<uint8_t> block;
    uint64_t at = 0;
    size_t have = 0;
    unsigned reads = 0;
    for (size_t i = 0; i < es.size(); i++) {
        const uint64_t off = es[i]->offset;
        if (block.empty() || off < at || off + 4 > at + have) {
            block.resize(kBlock);
            at = off;
            PaceGate::Op op(gate);   // each block read one paced file operation (Prepare's plan, S1c Task 16)
            have = read_upto(off, block.data(), kBlock);
            reads++;
        }
        if (off + 4 <= at + have) {
            int32_t dec;
            std::memcpy(&dec, block.data() + (off - at), 4);
            out[i] = dec;
        }
    }
    return reads;
}

bool IroArchive::read_stored(const Entry &e, uint64_t off, void *buf, size_t n) const {
    if ((e.flags & kCompressMask) != 0 || off + n > e.length) return false;
    return read_at(e.offset + off, buf, n);
}

bool IroArchive::copy_stored(const Entry &e, std::FILE *out, const std::function<bool()> &cancelled) const {
    Ff7TrailScope trail("mods:iro read");   // FF7_TRAIL: as read's, for a stored entry's first use
    ff7_trail_note(e.name.c_str());
    return copy_stored_with([this](uint64_t off, void *buf, size_t n) { return read_at(off, buf, n); }, e, out, cancelled, nullptr, nullptr);
}

bool IroArchive::read(const std::string &name, std::vector<uint8_t> &out) const {
    Ff7TrailScope trail("mods:iro read");   // FF7_TRAIL: the entry as the note
    ff7_trail_note(name.c_str());
    const Entry *e = find(name);
    out.clear();
    if (!e) return false;
    std::vector<uint8_t> stored(e->length);
    if (e->length && !read_at(e->offset, stored.data(), e->length)) return false;
    return unpack(*e, stored, out);
}

bool IroArchive::unpack(const Entry &e, std::vector<uint8_t> &stored, std::vector<uint8_t> &out) {
    out.clear();
    switch (e.flags & kCompressMask) {
    case 0:
        out.swap(stored);
        return true;
    case kLZS:
        lzs_decode(stored.data(), stored.size(), put_vec, &out);
        return true;
    case kLZMA: {
        if (stored.size() < 8) return false;
        int32_t dec, props;
        std::memcpy(&dec, stored.data(), 4);
        std::memcpy(&props, stored.data() + 4, 4);
        if (dec < 0 || props < LZMA_PROPS_SIZE || (size_t)props + 8 > stored.size()) return false;
        out.resize((size_t)dec);
        SizeT dst_len = (SizeT)dec, src_len = stored.size() - 8 - (size_t)props;
        ELzmaStatus status;
        SRes r = LzmaDecode(out.data(), &dst_len, stored.data() + 8 + props, &src_len,
                            stored.data() + 8, (unsigned)props, LZMA_FINISH_ANY, &status, &kLzAlloc);
        if (r != SZ_OK || dst_len != (SizeT)dec) { out.clear(); return false; }
        return true;
    }
    default:
        return false;
    }
}

IroReader::IroReader(const IroArchive &a) {
    f_ = std::fopen(a.path().c_str(), "rb");
    if (f_) set_read_buffer(f_, a.path());
}

IroReader::~IroReader() { if (f_) std::fclose(f_); }

bool IroReader::read_stored_bytes(const IroArchive::Entry &e, std::vector<uint8_t> &out) const {
    out.resize(e.length);
    return !e.length || (f_ && read_upto_file(f_, e.offset, out.data(), e.length) == e.length);
}

bool IroReader::copy_stored(const IroArchive::Entry &e, std::FILE *out, const std::function<bool()> &cancelled,
                            IroCopyTimes *t, PaceGate *gate) const {
    if (!f_) return false;
    return copy_stored_with([this](uint64_t off, void *buf, size_t n) { return read_upto_file(f_, off, buf, n) == n; }, e, out,
                            cancelled, t, gate);
}

}  // namespace ff7mods
