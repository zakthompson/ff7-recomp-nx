// iro_device.cpp - see iro_device.hpp.
#include "iro_device.hpp"
#if defined(_WIN32)
namespace ff7mods {   // Windows has neither pread nor a device table: every mod file is extracted, as before
bool iro_device_add(const std::string &, const IroArchive &, int64_t) { return false; }
void iro_device_clear() {}
bool iro_device_ready() { return false; }
std::string iro_device_path(const std::string &, const std::string &) { return std::string(); }
IroDeviceStats iro_device_stats() { return {}; }
}
#else
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <mutex>
#include <new>
#include <unordered_map>
#include <vector>
#if defined(__SWITCH__)
#include <sys/iosupport.h>
#include <switch.h>
#else
#include <unistd.h>
#endif

namespace ff7mods {

namespace {
constexpr size_t kPrefixLen = sizeof kIroPrefix - 1;
constexpr uint64_t kWhole = 1u << 20;     // an entry up to this is fetched whole at its first read
constexpr uint64_t kPiece = 256 * 1024;   // a larger one, read on: the least asked for at a time (64 KB pieces were as slow as files)
constexpr uint64_t kFirst = 64 * 1024;    // at a new place (the first read, or after a seek): what a jump costs in a file of its own

std::atomic<uint64_t> g_opens, g_reads, g_bytes, g_ns;
#if !defined(__SWITCH__)
std::atomic<int (*)(uint64_t, void *, size_t)> g_before_read;
#endif

// An archive's file, opened once. Every read names its place, so threads share the handle with no lock and no position.
class Card {
public:
    Card() = default;
    Card(const Card &) = delete;
    Card &operator=(const Card &) = delete;
#if defined(__SWITCH__)
    ~Card() { if (open_) fsFileClose(&f_); }
    bool open(const std::string &path) {
        FsFileSystem *fs = nullptr;
        char in[FS_MAX_PATH];
        if (fsdevTranslatePath(path.c_str(), &fs, in) != 0 || R_FAILED(fsFsOpenFile(fs, in, FsOpenMode_Read, &f_))) return false;
        open_ = true;
        s64 n = 0;
        if (R_FAILED(fsFileGetSize(&f_, &n)) || n < 0) return false;
        size_ = (uint64_t)n;
        return true;
    }
#else
    ~Card() { if (fd_ >= 0) ::close(fd_); }
    bool open(const std::string &path) {
        if (auto *before = g_before_read.load()) if (before(0, nullptr, 0)) return false;
        fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        struct stat st;
        if (fd_ < 0 || fstat(fd_, &st) != 0) return false;
        size_ = (uint64_t)st.st_size;
        return true;
    }
#endif
    uint64_t size() const { return size_; }   // at the open

    // All n bytes at off in one request: 0, EIO (fewer count as an error: the archive was cut), or EFAULT when the card
    // cannot write to buf.
    int read(uint64_t off, void *buf, size_t n) const {
#if !defined(__SWITCH__)
        if (auto *before = g_before_read.load()) if (const int e = before(off, buf, n)) return e;
#endif
        const auto t0 = std::chrono::steady_clock::now();
        size_t got = 0;
        const int e = request(off, buf, n, &got);
        const auto took = std::chrono::steady_clock::now() - t0;
        g_reads.fetch_add(1, std::memory_order_relaxed);
        g_bytes.fetch_add(got, std::memory_order_relaxed);
        g_ns.fetch_add((uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(took).count(), std::memory_order_relaxed);
        return e ? e : got == n ? 0 : EIO;
    }

private:
#if defined(__SWITCH__)
    int request(uint64_t off, void *buf, size_t n, size_t *got) const {
        u64 done = 0;
        const Result rc = fsFileRead(&f_, (s64)off, buf, n, FsReadOption_None, &done);
        // the kernel's "invalid memory state": libnx's own device reads such memory through a buffer too (fs_dev.c)
        if (R_VALUE(rc) == KERNELRESULT(InvalidMemoryState)) return EFAULT;
        if (R_FAILED(rc)) return EIO;
        *got = (size_t)done;
        return 0;
    }
    mutable FsFile f_{};
    bool open_ = false;
#else
    int request(uint64_t off, void *buf, size_t n, size_t *got) const {
        while (*got < n) {
            const ssize_t r = pread(fd_, (char *)buf + *got, n - *got, (off_t)(off + *got));
            if (r < 0 && errno == EINTR) continue;
            if (r < 0) return errno == EFAULT ? EFAULT : EIO;
            if (r == 0) break;
            *got += (size_t)r;
        }
        return 0;
    }
    int fd_ = -1;
#endif
    uint64_t size_ = 0;
};

struct Where { uint64_t offset; uint32_t length, index; };   // index: its place in the archive's list
// Never changed once it is in the table, so it is read without the lock.
struct Archive {
    std::string folder;                             // IroArchive::key
    int64_t mtime = 0;
    Card card;
    std::unordered_map<std::string, Where> files;   // IroArchive::key -> the entry's place
};

std::mutex g_lock;                                         // the table alone; never held over a card access
std::vector<std::shared_ptr<const Archive>> *g_archives;   // never freed: nothing of the device runs at exit
#if defined(__SWITCH__)
int g_registered;                                          // under g_lock; 0 not tried, 1 yes, -1 the table was full
#else
std::atomic<bool> g_test_on;
#endif

// A key (lower case, backslashes) the device serves: plain names only, and nothing below a "save" folder, whose files
// the game writes.
bool servable(const std::string &key) {
    if (key.find(':') != std::string::npos || key.find('\0') != std::string::npos) return false;
    for (size_t i = 0;;) {
        const size_t j = key.find('\\', i), n = (j == std::string::npos ? key.size() : j) - i;
        if (key.find_first_not_of(". ", i) >= i + n) return false;   // empty, ".", "..", ".. "
        if (j == std::string::npos) return true;
        if (key.compare(i, n, "save") == 0) return false;
        i = j + 1;
    }
}

std::shared_ptr<const Archive> archive(const std::string &folder_key) {
    std::lock_guard<std::mutex> lk(g_lock);
    if (g_archives) for (const auto &a : *g_archives) if (a->folder == folder_key) return a;
    return nullptr;
}

// path's archive and entry: 0, or why not (ENOMEM too: C code calls this through newlib, no exception may leave it)
int look_up(const char *path, std::shared_ptr<const Archive> *a, Where *w) try {
    const size_t n = strnlen(path, kIroPathMax);
    if (n >= kIroPathMax) return ENAMETOOLONG;
    if (std::strncmp(path, kIroPrefix, kPrefixLen) != 0) return ENOENT;
    const std::string key = IroArchive::key(std::string(path + kPrefixLen, n - kPrefixLen));
    const size_t slash = key.find('\\');
    if (slash == std::string::npos) return ENOENT;
    *a = archive(key.substr(0, slash));
    if (!*a) return ENOENT;
    const auto it = (*a)->files.find(key.substr(slash + 1));
    if (it == (*a)->files.end()) return ENOENT;
    *w = it->second;
    return 0;
} catch (const std::bad_alloc &) {
    return ENOMEM;
}

void fill_stat(struct stat *st, const Archive &a, const Where &w) {
    std::memset(st, 0, sizeof *st);
    st->st_mode = S_IFREG | 0444;
    st->st_nlink = 1;
    st->st_size = (off_t)w.length;
    // each entry its own time: FFNx takes a picture it has decoded for the same file by its name, size and time, and a
    // Conditional folder can put another entry of the same size under that name
    st->st_mtime = st->st_ctime = st->st_atime = (time_t)(a.mtime - w.index);
    // stdio's buffer, where a C library asks (newlib's is 1 KB whatever this says): small, as the reads come from memory
    st->st_blksize = 1024;
    st->st_blocks = (blkcnt_t)((w.length + 511ull) / 512);
}
}  // namespace

struct IroFile {
    std::shared_ptr<const Archive> a;   // keeps the archive open past an iro_device_clear
    Where w{};
    // This file's reads and seeks one at a time, a card request included: threads may share a raw descriptor, which no
    // FILE lock covers. Never held for another file's.
    std::mutex lock;
    int64_t pos = 0;
    int64_t read_to = -1;   // where the last read ended; -1: none did. One that starts elsewhere has jumped
    // [mem_at, mem_at + mem_n) of the entry: all of an entry up to kWhole, else the last piece read
    uint8_t *mem = nullptr;
    uint64_t mem_at = 0;
    size_t mem_n = 0;
    ~IroFile() { std::free(mem); }

    // least: what is asked for at pos, of an entry over kWhole (at most kPiece)
    int fill(uint64_t least) {
        const bool whole = w.length <= kWhole;
        const size_t room = whole ? w.length : (size_t)kPiece;
        if (!mem && !(mem = static_cast<uint8_t *>(std::malloc(room)))) return ENOMEM;
        const uint64_t at = whole ? 0 : (uint64_t)pos;
        const size_t n = (size_t)std::min<uint64_t>(whole ? room : least, w.length - at);
        mem_n = 0;
        if (const int e = a->card.read(w.offset + at, mem, n)) return e;
        mem_at = at;
        mem_n = n;
        return 0;
    }
};

IroFile *iro_file_open(const char *path, int flags, int *err) {
    if ((flags & O_ACCMODE) != O_RDONLY || (flags & (O_CREAT | O_TRUNC))) { *err = EROFS; return nullptr; }
    std::shared_ptr<const Archive> a;
    Where w{};
    if (const int e = look_up(path, &a, &w)) { *err = e; return nullptr; }
    IroFile *f = new (std::nothrow) IroFile;
    if (!f) { *err = ENOMEM; return nullptr; }
    f->a = std::move(a);
    f->w = w;
    g_opens.fetch_add(1, std::memory_order_relaxed);
    return f;
}

ssize_t iro_file_read(IroFile *f, void *buf, size_t n, int *err) {
    std::lock_guard<std::mutex> lk(f->lock);
    const uint64_t len = f->w.length;
    n = (uint64_t)f->pos >= len ? 0 : (size_t)std::min<uint64_t>(n, len - (uint64_t)f->pos);
    uint8_t *out = static_cast<uint8_t *>(buf);
    size_t done = 0;
    const bool goes_on = f->pos == f->read_to;
    bool refused = false;   // the card cannot write to the caller's buffer
    while (done < n) {
        const uint64_t at = (uint64_t)f->pos;
        const size_t left = n - done;
        size_t got = 0;
        if (at >= f->mem_at && at < f->mem_at + f->mem_n) {
            got = std::min(left, (size_t)(f->mem_at + f->mem_n - at));
            std::memcpy(out + done, f->mem + (at - f->mem_at), got);
        } else {
            bool direct = len > kWhole && left >= kPiece && !refused;
            int e = 0;
            if (!direct) {
                e = f->fill(goes_on ? kPiece : std::clamp<uint64_t>(left, kFirst, kPiece));
                direct = e == ENOMEM && !refused;   // no memory for a buffer: a small request rather than none
            }
            if (direct) {
                e = f->a->card.read(f->w.offset + at, out + done, left);
                if (e == EFAULT) { refused = true; continue; }
                if (!e) got = left;
            }
            if (e) {
                if (done) break;   // what was read first; the next call meets the error again
                *err = e == ENOMEM ? ENOMEM : EIO;
                return -1;
            }
        }
        done += got;
        f->pos += (int64_t)got;
        f->read_to = f->pos;
    }
    return (ssize_t)done;
}

int64_t iro_file_seek(IroFile *f, int64_t off, int whence, int *err) {
    std::lock_guard<std::mutex> lk(f->lock);
    int64_t to = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? f->pos : whence == SEEK_END ? (int64_t)f->w.length : -1;
    if (to < 0) { *err = EINVAL; return -1; }
    if (__builtin_add_overflow(to, off, &to)) { *err = EOVERFLOW; return -1; }
    if (to < 0) { *err = EINVAL; return -1; }
    return f->pos = to;
}

void iro_file_stat(const IroFile *f, struct stat *st) { fill_stat(st, *f->a, f->w); }

void iro_file_close(IroFile *f) { delete f; }

int iro_path_stat(const char *path, struct stat *st, int *err) {
    std::shared_ptr<const Archive> a;
    Where w{};
    if (const int e = look_up(path, &a, &w)) { *err = e; return -1; }
    fill_stat(st, *a, w);
    return 0;
}

#if defined(__SWITCH__)
// ---- the newlib device: a file's structure in libsysbase's handle is the IroFile's address
namespace {
int d_open(struct _reent *r, void *at, const char *path, int flags, int) {
    IroFile *f = iro_file_open(path, flags, &r->_errno);
    *static_cast<IroFile **>(at) = f;
    return f ? 0 : -1;
}
int d_close(struct _reent *, void *at) { iro_file_close(*static_cast<IroFile **>(at)); return 0; }
ssize_t d_read(struct _reent *r, void *at, char *p, size_t n) { return iro_file_read(*static_cast<IroFile **>(at), p, n, &r->_errno); }
off_t d_seek(struct _reent *r, void *at, off_t off, int whence) { return (off_t)iro_file_seek(*static_cast<IroFile **>(at), off, whence, &r->_errno); }
int d_fstat(struct _reent *, void *at, struct stat *st) { iro_file_stat(*static_cast<IroFile **>(at), st); return 0; }
int d_stat(struct _reent *r, const char *path, struct stat *st) { return iro_path_stat(path, st, &r->_errno); }

// What is null here libsysbase answers with ENOSYS: writes, folders, renames.
constexpr devoptab_t make_device() {
    devoptab_t d{};
    d.name = "iro";
    d.structSize = sizeof(IroFile *);
    d.open_r = d_open;
    d.close_r = d_close;
    d.read_r = d_read;
    d.seek_r = d_seek;
    d.fstat_r = d_fstat;
    d.stat_r = d_stat;
    d.lstat_r = d_stat;
    return d;
}
constinit const devoptab_t g_device = make_device();
}  // namespace

bool iro_device_ready() {
    std::lock_guard<std::mutex> lk(g_lock);
    if (!g_registered) g_registered = AddDevice(&g_device) >= 0 ? 1 : -1;
    return g_registered > 0;
}
#else
bool iro_device_ready() { return g_test_on; }

void iro_device_test(bool on, int (*before_read)(uint64_t off, void *buf, size_t n)) {
    g_before_read = before_read;
    g_test_on = on;
}
#endif

bool iro_device_add(const std::string &folder, const IroArchive &a, int64_t mtime) {
    if (!iro_device_ready()) return false;
    auto made = std::make_shared<Archive>();
    made->folder = IroArchive::key(folder);
    made->mtime = mtime;
    if (made->folder.find('\\') != std::string::npos || !servable(made->folder) || !made->card.open(a.path())) return false;
    made->files.reserve(a.entries().size());
    const uint64_t size = made->card.size();
    for (uint32_t i = 0; i < a.entries().size(); i++) {
        const IroArchive::Entry &e = a.entries()[i];
        std::string key = IroArchive::key(e.name);
        if ((e.flags & 0xFu) == 0 && e.offset <= size && e.length <= size - e.offset && servable(key))
            made->files[std::move(key)] = Where{ e.offset, e.length, i };
        else made->files.erase(key);   // a name listed twice: the later entry counts, as in IroArchive
    }
    std::lock_guard<std::mutex> lk(g_lock);
    if (!g_archives) g_archives = new std::vector<std::shared_ptr<const Archive>>;
    for (const auto &o : *g_archives) if (o->folder == made->folder) return false;
    g_archives->push_back(std::move(made));
    return true;
}

void iro_device_clear() {
    std::vector<std::shared_ptr<const Archive>> old;   // closed below, without the lock
    std::lock_guard<std::mutex> lk(g_lock);
    if (g_archives) old.swap(*g_archives);
}

std::string iro_device_path(const std::string &folder, const std::string &entry) {
    if (!iro_device_ready()) return std::string();
    std::string p = kIroPrefix + folder + "/" + entry;
    std::replace(p.begin() + kPrefixLen, p.end(), '\\', '/');
    std::shared_ptr<const Archive> a;
    Where w{};
    if (p.find('\0') != std::string::npos || look_up(p.c_str(), &a, &w) != 0) return std::string();
    return p;
}

IroDeviceStats iro_device_stats() {
    IroDeviceStats s;
    s.opens = g_opens.load(std::memory_order_relaxed);
    s.reads = g_reads.load(std::memory_order_relaxed);
    s.bytes = g_bytes.load(std::memory_order_relaxed);
    s.ns = g_ns.load(std::memory_order_relaxed);
    return s;
}

}  // namespace ff7mods
#endif
