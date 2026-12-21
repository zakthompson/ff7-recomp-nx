// iro.hpp - reader for 7th Heaven's IRO mod archives (format of AppWrapper/IrosArc.cs, MS-PL).
//
//   header      "IROS" (0x534F5249), version (0x10000..0x10002), flags, directory offset
//   directory   int32 count (-1: an int64 offset to the real directory follows), then per
//               entry: u16 entry size, u16 name bytes, UTF-16LE name, i32 flags,
//               offset (i32 before version 0x10001, i64 after), i32 stored length
//   data        raw, LZS (flags & 0xF == 1) or LZMA (== 2: i32 size, i32 props length,
//               props, raw LZMA stream)
// Names use backslashes and are matched case-insensitively. Archives are read in place
// (texture packs run to many gigabytes); only entries asked for are read.
#pragma once
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ff7mods {

class PaceGate;   // pace_gate.hpp

class IroArchive {
public:
    struct Entry {
        std::string name;      // as stored (UTF-8), backslashes
        uint32_t flags = 0;
        uint64_t offset = 0;
        uint32_t length = 0;   // stored length
    };

    ~IroArchive();
    // false (with error()) if the file is not a readable IRO archive.
    bool open(const std::string &path);
    const std::string &error() const { return err_; }
    const std::string &path() const { return path_; }

    // Lookups take any case and either slash.
    const Entry *find(const std::string &name) const;
    // Unpacked size, or -1 if missing / unreadable.
    int64_t size(const std::string &name) const;
    // The unpacked sizes at the heads of LZMA entries (es sorted by offset), into out (-1: cannot be read; as size()).
    // Read in 64 KB blocks, a head inside the last block read taken from it: heads close together share one card read.
    // Returns the blocks read. gate (may be null, pace_gate.hpp): each block read paced (Prepare's plan, S1c Task 16).
    unsigned lzma_sizes(const std::vector<const Entry *> &es, std::vector<int64_t> &out, PaceGate *gate) const;
    bool read(const std::string &name, std::vector<uint8_t> &out) const;
    const std::vector<Entry> &entries() const { return entries_; }
    // n bytes at `off` of an entry stored without compression, read in place (false for a
    // compressed entry or a range past its end): the frame counts of a mod's animations.
    bool read_stored(const Entry &e, uint64_t off, void *buf, size_t n) const;
    // An entry stored without compression written to `out` in 1 MB pieces (never held whole: texture packs have
    // entries of hundreds of MB). `cancelled` (may be empty) is asked before each piece; false for a compressed entry, a
    // read or write error, or when it said stop (the caller tells which by asking it again, and ferror(out)).
    bool copy_stored(const Entry &e, std::FILE *out, const std::function<bool()> &cancelled) const;

    static std::string key(const std::string &name);   // lower case, backslashes
    // A compressed entry's stored bytes (as read) unpacked into out: LZS or LZMA (false for another kind, or a damaged
    // one). A stored entry's bytes are moved into out. What read() does after its read.
    static bool unpack(const Entry &e, std::vector<uint8_t> &stored, std::vector<uint8_t> &out);

private:
    friend class IroReader;
    bool read_at(uint64_t off, void *buf, size_t n) const;
    size_t read_upto(uint64_t off, void *buf, size_t n) const;   // less at the end of the file
    std::FILE *f_ = nullptr;
    std::string path_, err_;
    std::vector<Entry> entries_;
    std::unordered_map<std::string, size_t> lookup_;
};

// The time a stored entry's copy spent reading the archive and writing its copy, in steady-clock nanoseconds (one
// clock read between each 1 MB piece's read and write, as they alternate).
struct IroCopyTimes { uint64_t read_ns = 0, write_ns = 0; };

// A handle of its own on an open archive's file (opened again, read-only, with its own 64 KB buffer), for a thread other
// than the one using the archive: ff7_mods_prepare's workers. The archive's FILE* is never shared between threads. The
// entries are the archive's (never changed after open); the archive must outlive the reader. No FF7_PERF probe: the
// game thread's reads are the archive's own.
class IroReader {
public:
    explicit IroReader(const IroArchive &a);
    ~IroReader();
    IroReader(const IroReader &) = delete;
    IroReader &operator=(const IroReader &) = delete;
    bool ok() const { return f_ != nullptr; }
    // An entry's stored bytes, as in the archive (false: a read past the archive's end, or a read error).
    bool read_stored_bytes(const IroArchive::Entry &e, std::vector<uint8_t> &out) const;
    // IroArchive::copy_stored through this handle; *t (may be null) gets the reads' and the writes' time; gate (may be
    // null, pace_gate.hpp): each piece's read and write paced (Prepare's workers, S1c Task 16).
    bool copy_stored(const IroArchive::Entry &e, std::FILE *out, const std::function<bool()> &cancelled, IroCopyTimes *t,
                     PaceGate *gate) const;

private:
    std::FILE *f_ = nullptr;
};

}  // namespace ff7mods
