// test_iro_device.cpp - src/mods/iro_device.cpp on the host: the device's operations driven directly, on archives this
// test writes itself. usage: test_iro_device <an empty dir> [threads]   (threads: only the threaded part, for TSan)
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>
#include "iro_device.hpp"

using namespace ff7mods;

static std::atomic<int> g_fail, g_pass;
#define CHECK(cond) do { if (cond) g_pass++; else { g_fail++; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

constexpr size_t KB = 1024, MB = 1024 * KB;
constexpr int64_t kMtime = 1700000001;
static std::string g_dir;

// ---- no memory for operator new, on this thread, while it is set
static thread_local bool g_no_new;
void *operator new(size_t n, const std::nothrow_t &) noexcept { return g_no_new ? nullptr : std::malloc(n ? n : 1); }
void *operator new(size_t n) {
    void *p = operator new(n, std::nothrow);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, size_t) noexcept { std::free(p); }

// ---- archives
struct Item { std::string name; uint32_t flags; std::string data; uint64_t offset = 0; };

// bytes that differ between entries and between places in one, so that a wrong offset shows
static std::string bytes(uint32_t seed, size_t n) {
    std::string s(n, 0);
    uint32_t x = seed * 2654435761u + 1;
    for (char &c : s) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; c = (char)(x >> 11); }
    return s;
}

template <class T> static void put(std::string &s, T v) { s.append((const char *)&v, sizeof v); }

static std::string write_iro(const std::string &file, std::vector<Item> &items) {
    std::string dir;
    size_t dir_n = 4;
    for (const Item &i : items) dir_n += 4 + i.name.size() * 2 + 16;
    uint64_t at = 16 + dir_n;
    put<int32_t>(dir, (int32_t)items.size());
    for (Item &i : items) {
        i.offset = at;
        put<uint16_t>(dir, (uint16_t)(4 + i.name.size() * 2 + 16));
        put<uint16_t>(dir, (uint16_t)(i.name.size() * 2));
        for (char c : i.name) { dir += c; dir += '\0'; }
        put<uint32_t>(dir, i.flags);
        put<uint64_t>(dir, i.offset);
        put<uint32_t>(dir, (uint32_t)i.data.size());
        at += i.data.size();
    }
    std::string head;
    put<uint32_t>(head, 0x534F5249u); put<uint32_t>(head, 0x10002u); put<uint32_t>(head, 0u); put<uint32_t>(head, 16u);
    const std::string path = g_dir + "/" + file;
    std::FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) { std::perror(path.c_str()); std::exit(2); }
    std::fwrite(head.data(), 1, head.size(), f);
    std::fwrite(dir.data(), 1, dir.size(), f);
    for (const Item &i : items) std::fwrite(i.data.data(), 1, i.data.size(), f);
    std::fclose(f);
    return path;
}

static bool add(const std::string &folder, const std::string &path) {
    IroArchive a;   // gone before the first read: the device keeps what it needs
    if (!a.open(path)) { std::printf("%s: %s\n", path.c_str(), a.error().c_str()); return false; }
    return iro_device_add(folder, a, kMtime);
}

// ---- the requests to the card
struct Request { uint64_t off; void *buf; size_t n; };
static std::vector<Request> g_req;   // the single-threaded parts only
static int g_err;                    // what the next requests fail with
static size_t g_err_n;               // only those of this length (0: all)
static int note(uint64_t off, void *buf, size_t n) {
    if (!buf) return 0;              // an archive about to be opened
    g_req.push_back({ off, buf, n });
    return g_err && (!g_err_n || g_err_n == n) ? g_err : 0;
}

// ---- small helpers
static IroFile *open_ok(const std::string &path) {
    int err = 0;
    IroFile *f = iro_file_open(path.c_str(), O_RDONLY, &err);
    if (!f) std::printf("open %s: %s\n", path.c_str(), std::strerror(err));
    CHECK(f && !err);
    return f;
}
static int open_err(const std::string &path, int flags = O_RDONLY) {
    int err = 0;
    IroFile *f = iro_file_open(path.c_str(), flags, &err);
    if (f) { iro_file_close(f); return 0; }
    return err;
}
static int stat_err(const std::string &path) {
    struct stat st;
    int err = 0;
    return iro_path_stat(path.c_str(), &st, &err) == 0 ? 0 : err;
}
// everything from the current place, `piece` bytes a call
static std::string rest(IroFile *f, size_t piece) {
    std::string out, buf(piece, 0);
    int err = 0;
    for (;;) {
        const ssize_t n = iro_file_read(f, buf.data(), piece, &err);
        if (n < 0) { std::printf("read: %s\n", std::strerror(err)); return "error"; }
        if (!n) return out;
        out.append(buf, 0, (size_t)n);
    }
}

static std::vector<Item> g_items = {
    { "battle\\Scene One.bin", 0, bytes(1, 370 * KB) },
    { "tiny.txt", 0, "hello" },
    { "empty.bin", 0, "" },
    { "exact.bin", 0, bytes(2, 1 * MB) },
    { "movies\\big.bin", 0, bytes(3, 3 * MB + 777) },
    { "char\\packed.p", 1, bytes(4, 100) },              // LZS
    { "char\\packed2.p", 2, bytes(5, 100) },             // LZMA
    { "a\\..\\..\\up.bin", 0, bytes(6, 100) },
    { "a\\.. \\up.bin", 0, bytes(6, 100) },
    { "a\\\\gap.bin", 0, bytes(6, 100) },
    { "sdmc:\\x.bin", 0, bytes(6, 100) },
    { "folder\\", 0, bytes(6, 100) },
    { "save\\save00.ff7", 0, bytes(7, 100) },
    { "Option1\\Save\\save01.ff7", 0, bytes(7, 100) },
    { "saved\\v1..2.bin", 0, bytes(8, 100) },            // neither "save" nor ".."
    { "twice.bin", 0, bytes(9, 100) },
    { "TWICE.bin", 0, bytes(10, 200) },                  // the later one counts, as in IroArchive
    { "twice2.bin", 0, bytes(9, 100) },
    { "twice2.bin", 1, bytes(10, 200) },                 // and is compressed
};
static const std::string &data_of(const char *name) {
    for (const Item &i : g_items) if (i.name == name) return i.data;
    std::abort();
}
static uint64_t offset_of(const char *name) {
    for (const Item &i : g_items) if (i.name == name) return i.offset;
    std::abort();
}

static void test_off(const std::string &path) {
    CHECK(!iro_device_ready());          // the PC and the Mac: nothing is served
    CHECK(!add("mod.iro", path));
    CHECK(iro_device_path("mod.iro", "tiny.txt").empty());
}

static void test_paths() {
    CHECK(iro_device_path("mod.iro", "battle\\Scene One.bin") == "iro:/mod.iro/battle/Scene One.bin");
    CHECK(iro_device_path("mod.iro", "BATTLE/scene one.BIN") == "iro:/mod.iro/BATTLE/scene one.BIN");
    for (const char *no : { "char\\packed.p", "char\\packed2.p", "missing.bin", "", "battle", "a\\..\\..\\up.bin", "a\\.. \\up.bin", "a\\\\gap.bin",
                            "a\\gap.bin", "sdmc:\\x.bin", "folder\\", "folder", "save\\save00.ff7", "SAVE/save00.ff7", "Option1\\Save\\save01.ff7",
                            "twice2.bin", "battle\\..\\tiny.txt" }) {
        CHECK(iro_device_path("mod.iro", no).empty());
        CHECK(open_err(std::string("iro:/mod.iro/") + no) == ENOENT);
        CHECK(stat_err(std::string("iro:/mod.iro/") + no) == ENOENT);
    }
    CHECK(!iro_device_path("mod.iro", "saved\\v1..2.bin").empty());
    CHECK(iro_device_path("other.iro", "tiny.txt").empty());
    for (const char *no : { "iro:/other.iro/tiny.txt", "iro:/mod.iro", "iro:/mod.iro/", "iro:/", "iro:", "", "tiny.txt", "sdmc:/mod.iro/tiny.txt",
                            "iro:/../mod.iro/tiny.txt", "iro:/mod.iro/../mod.iro/tiny.txt" })
        CHECK(open_err(no) == ENOENT && stat_err(no) == ENOENT);

    // other letter case, either slash
    for (const char *p : { "iro:/mod.iro/battle/Scene One.bin", "iro:/MOD.iro/BATTLE/SCENE ONE.BIN", "iro:/mod.iro/battle\\scene one.bin" }) {
        IroFile *f = open_ok(p);
        if (!f) continue;
        CHECK(rest(f, 64 * KB) == data_of("battle\\Scene One.bin"));
        iro_file_close(f);
    }
    IroFile *f = open_ok("iro:/mod.iro/twice.bin");
    if (f) { CHECK(rest(f, 4096) == data_of("TWICE.bin")); iro_file_close(f); }

    // no write of any kind
    for (int flags : { O_WRONLY, O_RDWR, O_WRONLY | O_CREAT | O_TRUNC, O_RDWR | O_CREAT | O_APPEND, O_RDONLY | O_TRUNC, O_RDONLY | O_CREAT })
        CHECK(open_err("iro:/mod.iro/tiny.txt", flags) == EROFS);
    CHECK(open_err("iro:/mod.iro/new.txt", O_WRONLY | O_CREAT) == EROFS);
}

static void test_bytes() {
    for (const char *name : { "battle\\Scene One.bin", "tiny.txt", "empty.bin", "exact.bin", "movies\\big.bin", "saved\\v1..2.bin" }) {
        const std::string &want = data_of(name), path = iro_device_path("mod.iro", name);
        for (size_t piece : { (size_t)1024, (size_t)4099, 64 * KB, 256 * KB, 300 * KB, 8 * MB }) {
            IroFile *f = open_ok(path);
            if (!f) return;
            CHECK(rest(f, piece) == want);
            char c;
            int err = 0;
            CHECK(iro_file_read(f, &c, 1, &err) == 0 && !err);   // still the end
            iro_file_close(f);
        }
    }
}

static void test_seek() {
    for (const char *name : { "battle\\Scene One.bin", "movies\\big.bin" }) {
        const std::string &want = data_of(name);
        const int64_t len = (int64_t)want.size();
        IroFile *f = open_ok(iro_device_path("mod.iro", name));
        if (!f) return;
        int err = 0;
        std::string b(1000, 0);
        // a read across the end gives what is left
        CHECK(iro_file_seek(f, -10, SEEK_END, &err) == len - 10);
        CHECK(iro_file_read(f, b.data(), 1000, &err) == 10 && b.substr(0, 10) == want.substr((size_t)len - 10));
        CHECK(iro_file_seek(f, 0, SEEK_CUR, &err) == len);
        // back, forward, and where the last read ended
        CHECK(iro_file_seek(f, 5, SEEK_SET, &err) == 5);
        CHECK(iro_file_read(f, b.data(), 1000, &err) == 1000 && b == want.substr(5, 1000));
        CHECK(iro_file_seek(f, 200000, SEEK_CUR, &err) == 201005);
        CHECK(iro_file_read(f, b.data(), 1000, &err) == 1000 && b == want.substr(201005, 1000));
        CHECK(iro_file_seek(f, -201005, SEEK_CUR, &err) == 1000);
        CHECK(iro_file_read(f, b.data(), 1000, &err) == 1000 && b == want.substr(1000, 1000));
        CHECK(!err);
        // refused, and the place stays
        CHECK(iro_file_seek(f, -1, SEEK_SET, &err) == -1 && err == EINVAL); err = 0;
        CHECK(iro_file_seek(f, -2001, SEEK_CUR, &err) == -1 && err == EINVAL); err = 0;
        CHECK(iro_file_seek(f, -len - 1, SEEK_END, &err) == -1 && err == EINVAL); err = 0;
        CHECK(iro_file_seek(f, 0, 99, &err) == -1 && err == EINVAL); err = 0;
        CHECK(iro_file_seek(f, INT64_MAX, SEEK_CUR, &err) == -1 && err == EOVERFLOW); err = 0;
        CHECK(iro_file_seek(f, 0, SEEK_CUR, &err) == 2000);
        // past the end: allowed, nothing to read
        CHECK(iro_file_seek(f, len + 5, SEEK_SET, &err) == len + 5);
        CHECK(iro_file_read(f, b.data(), 1000, &err) == 0 && !err);
        CHECK(iro_file_seek(f, 0, SEEK_SET, &err) == 0);
        CHECK(iro_file_read(f, b.data(), 0, &err) == 0 && !err);
        CHECK(rest(f, 64 * KB) == want);
        iro_file_close(f);
    }
}

static void test_stat() {
    const std::string path = iro_device_path("mod.iro", "movies\\big.bin");
    IroFile *f = open_ok(path);
    if (!f) return;
    g_req.clear();
    struct stat a, b;
    std::memset(&a, 0xff, sizeof a);
    std::memset(&b, 0xff, sizeof b);
    int err = 0;
    iro_file_stat(f, &a);
    CHECK(iro_path_stat(path.c_str(), &b, &err) == 0 && !err);
    for (const struct stat *st : { &a, &b }) {
        CHECK(S_ISREG(st->st_mode) && (st->st_mode & 0777) == 0444);   // read-only: access(W_OK) says no
        CHECK(st->st_size == (off_t)(3 * MB + 777));
        CHECK(st->st_mtime == kMtime - 4 && st->st_ctime == kMtime - 4 && st->st_atime == kMtime - 4);   // the 5th entry
        CHECK(st->st_nlink == 1 && st->st_blksize == 1024);
    }
    CHECK(iro_path_stat("iro:/mod.iro/saved/v1..2.bin", &b, &err) == 0 && b.st_mtime != a.st_mtime);   // each entry its own
    CHECK(g_req.empty());   // from memory
    iro_file_close(f);
}

// the requests the card sees: their number, places and lengths
static void test_requests() {
    std::string buf(3 * MB, 0);
    int err = 0;
    const IroDeviceStats s0 = iro_device_stats();
    // up to 1 MB: whole, at the first read, wherever that is; then from memory
    for (const char *name : { "battle\\Scene One.bin", "exact.bin" }) {
        const std::string &want = data_of(name);
        IroFile *f = open_ok(iro_device_path("mod.iro", name));
        if (!f) return;
        g_req.clear();
        iro_file_seek(f, 1000, SEEK_SET, &err);
        CHECK(g_req.empty());   // neither the open nor a seek asks the card
        CHECK(iro_file_read(f, buf.data(), 10, &err) == 10 && !std::memcmp(buf.data(), want.data() + 1000, 10));
        iro_file_seek(f, 0, SEEK_SET, &err);
        CHECK(rest(f, 1024) == want);
        CHECK(g_req.size() == 1 && g_req[0].off == offset_of(name) && g_req[0].n == want.size());
        iro_file_close(f);
    }
    {   // an empty entry: nothing to ask for
        IroFile *f = open_ok("iro:/mod.iro/empty.bin");
        if (!f) return;
        g_req.clear();
        CHECK(iro_file_read(f, buf.data(), 10, &err) == 0 && g_req.empty());
        iro_file_close(f);
    }
    const uint64_t at = offset_of("movies\\big.bin");
    const std::string &big = data_of("movies\\big.bin");
    {   // a larger one in small pieces: 64 KB, then 256 KB a request, the last one what is left
        IroFile *f = open_ok("iro:/mod.iro/movies/big.bin");
        if (!f) return;
        g_req.clear();
        CHECK(rest(f, 32 * KB) == big);
        CHECK(g_req.size() == 13);
        for (size_t i = 0; i < g_req.size(); i++)
            CHECK(g_req[i].off == at + (i ? i * 256 - 192 : 0) * KB && g_req[i].n == (!i ? 64 * KB : i < 12 ? 256 * KB : 192 * KB + 777));
        iro_file_close(f);
    }
    {   // a large read: straight into the caller's buffer, in one request, after what memory holds
        IroFile *f = open_ok("iro:/mod.iro/movies/big.bin");
        if (!f) return;
        g_req.clear();
        CHECK(iro_file_read(f, buf.data(), 1 * MB, &err) == (ssize_t)MB);
        CHECK(g_req.size() == 1 && g_req[0].buf == buf.data() && g_req[0].n == 1 * MB && g_req[0].off == at);
        CHECK(iro_file_read(f, buf.data(), 100, &err) == 100);
        g_req.clear();
        CHECK(iro_file_read(f, buf.data(), 1 * MB, &err) == (ssize_t)MB && !std::memcmp(buf.data(), big.data() + MB + 100, MB));
        CHECK(g_req.size() == 1 && g_req[0].off == at + MB + 256 * KB && g_req[0].buf == buf.data() + 256 * KB - 100 && g_req[0].n == MB + 100 - 256 * KB);
        // memory the card cannot write to (Horizon refuses some): through the device's own
        iro_file_seek(f, 0, SEEK_SET, &err);
        g_req.clear();
        g_err = EFAULT; g_err_n = 1 * MB;
        CHECK(iro_file_read(f, buf.data(), 1 * MB, &err) == (ssize_t)MB && !std::memcmp(buf.data(), big.data(), MB));
        CHECK(g_req.size() == 5);   // the refused one, then 4 of 256 KB
        // no memory for the device's own: straight into the caller's
        iro_file_seek(f, 2 * MB, SEEK_SET, &err);
        g_req.clear();
        g_err = ENOMEM; g_err_n = 64 * KB;
        CHECK(iro_file_read(f, buf.data(), 1000, &err) == 1000 && !std::memcmp(buf.data(), big.data() + 2 * MB, 1000));
        CHECK(g_req.size() == 2 && g_req[1].buf == buf.data() && g_req[1].n == 1000);
        // both refused: an error, not a loop
        g_err = EFAULT; g_err_n = 0;
        iro_file_seek(f, 1 * MB, SEEK_SET, &err);
        CHECK(iro_file_read(f, buf.data(), 1 * MB, &err) == -1 && err == EIO);
        g_err = ENOMEM;
        err = 0;
        CHECK(iro_file_read(f, buf.data(), 1000, &err) == -1 && err == ENOMEM);
        g_err = 0;
        CHECK(iro_file_seek(f, 0, SEEK_CUR, &err) == (int64_t)MB);   // a failed read leaves the place
        CHECK(iro_file_read(f, buf.data(), 1000, &err) == 1000 && !std::memcmp(buf.data(), big.data() + MB, 1000));
        iro_file_close(f);
    }
    const IroDeviceStats s1 = iro_device_stats();
    CHECK(s1.opens == s0.opens + 5);
    CHECK(s1.reads > s0.reads + 13 && s1.bytes > s0.bytes + big.size() && s1.ns > s0.ns);
    {   // a failure after some bytes: those bytes, then the error
        IroFile *f = open_ok("iro:/mod.iro/movies/big.bin");
        if (!f) return;
        CHECK(iro_file_read(f, buf.data(), 10, &err) == 10);
        g_err = EIO;
        CHECK(iro_file_read(f, buf.data(), 1 * MB, &err) == (ssize_t)(64 * KB - 10) && !std::memcmp(buf.data(), big.data() + 10, 64 * KB - 10));
        err = 0;
        CHECK(iro_file_read(f, buf.data(), 1 * MB, &err) == -1 && err == EIO);
        g_err = 0;
        iro_file_close(f);
    }
}

// What jumps in a large entry cost. stdio asks for 64 KB after each of them; from a file of its own (0.2.1) every such call was
// one request to the card with its bytes, and the device may not cost more, in neither.
static void test_jumps() {
    const char *path = "iro:/mod.iro/movies/big.bin";
    const uint64_t at = offset_of("movies\\big.bin");
    const std::string &big = data_of("movies\\big.bin");
    const size_t len = big.size();
    std::string buf(1 * MB, 0);
    size_t calls = 0, asked = 0;   // 0.2.1's requests and bytes
    IroFile *f = nullptr;
    auto start = [&] { f = open_ok(path); g_req.clear(); calls = asked = 0; return f != nullptr; };
    auto go_on = [&](size_t from, size_t n) {
        int err = 0;
        const size_t want = std::min(n, len - from);
        CHECK(iro_file_read(f, buf.data(), n, &err) == (ssize_t)want && !std::memcmp(buf.data(), big.data() + from, want));
        calls++;
        asked += want;
    };
    auto jump = [&](size_t to, size_t n = 64 * KB) {
        int err = 0;
        CHECK(iro_file_seek(f, (int64_t)to, SEEK_SET, &err) == (int64_t)to);
        go_on(to, n);
    };
    auto fetched = [] { size_t n = 0; for (const Request &r : g_req) n += r.n; return n; };

    if (!start()) return;   // small files at scattered places, as in a whole .lgp
    uint32_t x = 1;
    for (int i = 0; i < 300; i++) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        jump(x % len);
        CHECK(g_req.size() <= calls && fetched() <= asked);
    }
    CHECK(g_req.size() > 200);   // (they were scattered)
    iro_file_close(f);

    if (!start()) return;   // near the last piece: on in it, back in it, to its very end, just past it, just before it
    for (size_t to : { 1000 * KB, 1020 * KB, 1010 * KB, 1084 * KB, 1149 * KB, 1100 * KB, 1090 * KB }) {
        jump(to);
        CHECK(g_req.size() <= calls && fetched() <= asked);
    }
    iro_file_close(f);

    if (!start()) return;   // an ogg's open: its start, its end, its start again
    go_on(0, 64 * KB);
    jump(len - 64 * KB);
    jump(0);
    jump(32 * KB);
    CHECK(g_req.size() == 4 && fetched() == 256 * KB);
    // and then played: from the third call after the jump on, in large pieces
    go_on(96 * KB, 64 * KB);
    CHECK(g_req.size() == 5 && g_req[4].off == at + 128 * KB && g_req[4].n == 256 * KB);
    iro_file_close(f);

    if (!start()) return;
    jump(2 * MB, 10);         // less than 64 KB asked for: 64 KB, and what follows comes from memory
    go_on(2 * MB + 10, 20 * KB);
    CHECK(g_req.size() == 1 && g_req[0].off == at + 2 * MB && g_req[0].n == 64 * KB);
    jump(1 * MB, 100 * KB);   // more: all of it in one
    CHECK(g_req.size() == 2 && g_req[1].off == at + 1 * MB && g_req[1].n == 100 * KB);
    jump(len - 1000);         // near the end: what is there
    CHECK(g_req.size() == 3 && g_req[2].off == at + len - 1000 && g_req[2].n == 1000);
    iro_file_close(f);

    if (!start()) return;   // a first read that failed is a first read again
    int err = 0;
    g_err = EIO;
    CHECK(iro_file_read(f, buf.data(), 10, &err) == -1 && err == EIO);
    g_err = 0;
    go_on(0, 10);
    CHECK(g_req.size() == 2 && g_req[1].n == 64 * KB);
    iro_file_close(f);

    if (!start()) return;   // two threads that read on through one open file: one run of reads, as from one thread
    std::vector<std::thread> ts;
    for (int t = 0; t < 2; t++) ts.emplace_back([f] {
        std::string b(32 * KB, 0);
        int e = 0;
        while (iro_file_read(f, b.data(), b.size(), &e) > 0) {}
        CHECK(!e);
    });
    for (std::thread &t : ts) t.join();
    CHECK(g_req.size() == 13 && fetched() == len);
    iro_file_close(f);
}

static void test_cut() {
    std::vector<Item> items = { { "one.bin", 0, bytes(20, 100 * KB) }, { "two.bin", 0, bytes(21, 100 * KB) }, { "big.bin", 0, bytes(22, 2 * MB) } };
    const std::string path = write_iro("cut.iro", items);
    std::string buf(2 * MB, 0);
    int err = 0;
    // cut while it is loaded: an error, never other bytes
    CHECK(add("cut.iro", path));
    CHECK(truncate(path.c_str(), (off_t)(items[1].offset + 50 * KB)) == 0);
    IroFile *f = open_ok("iro:/cut.iro/one.bin");
    if (f) { CHECK(rest(f, 1000) == items[0].data); iro_file_close(f); }
    f = open_ok("iro:/cut.iro/two.bin");
    if (f) { CHECK(iro_file_read(f, buf.data(), 10, &err) == -1 && err == EIO); iro_file_close(f); }
    err = 0;
    f = open_ok("iro:/cut.iro/big.bin");
    if (f) {
        CHECK(iro_file_read(f, buf.data(), 10, &err) == -1 && err == EIO);
        err = 0;
        CHECK(iro_file_read(f, buf.data(), 1 * MB, &err) == -1 && err == EIO);
        iro_file_close(f);
    }
    iro_device_clear();
    // cut before the load: what is not all there is not served, so the overlay does what it does today
    CHECK(add("cut.iro", path));
    CHECK(!iro_device_path("cut.iro", "one.bin").empty());
    CHECK(iro_device_path("cut.iro", "two.bin").empty() && iro_device_path("cut.iro", "big.bin").empty());
    iro_device_clear();
    // gone, or a folder name that is no single name
    IroArchive a;
    CHECK(a.open(path));
    CHECK(!iro_device_add("", a, 0) && !iro_device_add("a/b", a, 0) && !iro_device_add("a\\b", a, 0) && !iro_device_add("a:b", a, 0) && !iro_device_add("..", a, 0));
    CHECK(std::remove(path.c_str()) == 0);
    CHECK(!iro_device_add("cut.iro", a, 0));
    iro_device_test(true, [](uint64_t, void *buf, size_t) { return buf ? 0 : EIO; });   // or said to be
    CHECK(!add("mod.iro", g_dir + "/mod.iro"));
    iro_device_test(true, note);
    CHECK(iro_device_path("cut.iro", "one.bin").empty());
}

static void test_long_names() {
    // "iro:/l.iro/" is 11 characters
    std::vector<Item> items = { { std::string(kIroPathMax - 1 - 11, 'n'), 0, "fits" }, { std::string(kIroPathMax - 11, 'n'), 0, "does not" } };
    CHECK(add("l.iro", write_iro("l.iro", items)));
    const std::string p = iro_device_path("l.iro", items[0].name);
    CHECK(p.size() == kIroPathMax - 1);
    IroFile *f = open_ok(p);
    if (f) { CHECK(rest(f, 100) == "fits"); iro_file_close(f); }
    CHECK(iro_device_path("l.iro", items[1].name).empty());
    CHECK(open_err("iro:/l.iro/" + items[1].name) == ENAMETOOLONG && stat_err("iro:/l.iro/" + items[1].name) == ENAMETOOLONG);
    iro_device_clear();
}

// the device is called from C (newlib): no memory is an errno, never an exception
static void test_no_memory() {
    const std::string path = "iro:/mod.iro/battle/Scene One.bin";
    struct stat st;
    int e_open = 0, e_stat = 0, r_stat = 0;
    bool opened = false, thrown = false;
    g_no_new = true;
    try {
        opened = iro_file_open(path.c_str(), O_RDONLY, &e_open) != nullptr;
        r_stat = iro_path_stat(path.c_str(), &st, &e_stat);
    } catch (const std::bad_alloc &) { thrown = true; }
    g_no_new = false;
    CHECK(!thrown && !opened && e_open == ENOMEM && r_stat == -1 && e_stat == ENOMEM);
    CHECK(open_err(path) == 0 && stat_err(path) == 0);   // and it goes on
}

static void test_clear(const std::string &path) {
    IroFile *small = open_ok("iro:/mod.iro/battle/Scene One.bin"), *big = open_ok("iro:/mod.iro/movies/big.bin");
    if (!small || !big) return;
    std::string b(10, 0);
    int err = 0;
    CHECK(iro_file_read(big, b.data(), 10, &err) == 10);
    iro_device_clear();
    CHECK(open_err("iro:/mod.iro/tiny.txt") == ENOENT && iro_device_path("mod.iro", "tiny.txt").empty());
    // the next load: another archive under the same name, the open files still of the old one
    std::vector<Item> items = { { "battle\\Scene One.bin", 0, bytes(30, 5000) } };
    CHECK(add("mod.iro", write_iro("new.iro", items)));
    CHECK(!add("MOD.iro", path));   // a name is one archive's
    CHECK(rest(small, 4096) == data_of("battle\\Scene One.bin"));
    CHECK(rest(big, 32 * KB) == data_of("movies\\big.bin").substr(10));
    struct stat st;
    iro_file_stat(big, &st);
    CHECK(st.st_size == (off_t)(3 * MB + 777));
    iro_file_close(small);
    iro_file_close(big);
    IroFile *f = open_ok("iro:/mod.iro/battle/Scene One.bin");
    if (f) { CHECK(rest(f, 4096) == items[0].data); iro_file_close(f); }
    iro_device_clear();
}

// two reads of one archive are in the card at once: no lock is held over a request
static std::mutex g_mu;
static std::condition_variable g_cv;
static int g_in;
static std::atomic<bool> g_met;
static int meet(uint64_t, void *, size_t) {   // set after the archive was opened
    std::unique_lock<std::mutex> lk(g_mu);
    g_in++;
    g_cv.notify_all();
    if (g_cv.wait_for(lk, std::chrono::seconds(10), [] { return g_in >= 2; })) g_met = true;
    return 0;
}

static void test_threads(const std::string &path) {
    iro_device_test(true);
    CHECK(add("mod.iro", path));
    static const char *const names[] = { "battle\\Scene One.bin", "tiny.txt", "exact.bin", "movies\\big.bin", "saved\\v1..2.bin" };
    std::vector<std::thread> ts;
    for (unsigned t = 0; t < 8; t++) ts.emplace_back([t] {
        uint32_t x = t + 1;
        auto rnd = [&x](size_t n) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return (size_t)(x % n); };
        std::string buf(600 * KB, 0);
        for (int i = 0; i < 60; i++) {
            const char *name = names[rnd(5)];
            const std::string &want = data_of(name);
            IroFile *f = open_ok(iro_device_path("mod.iro", name));
            if (!f) return;
            for (int k = 0; k < 6; k++) {
                const size_t at = rnd(want.size()), n = 1 + rnd(rnd(3) ? 5000 : buf.size());
                int err = 0;
                CHECK(iro_file_seek(f, (int64_t)at, SEEK_SET, &err) == (int64_t)at);
                const ssize_t got = iro_file_read(f, buf.data(), n, &err);
                CHECK(got == (ssize_t)std::min(n, want.size() - at) && !std::memcmp(buf.data(), want.data() + at, (size_t)got));
            }
            iro_file_close(f);
            (void)iro_device_stats();
        }
    });
    for (std::thread &t : ts) t.join();
    ts.clear();

    // one open file used by several threads (a raw descriptor): each byte is read once, by one of them, and none comes
    // from outside the entry; which thread gets which is not said
    for (const char *name : { "exact.bin", "movies\\big.bin" }) {
        const std::string &want = data_of(name);
        IroFile *f = open_ok(iro_device_path("mod.iro", name));
        if (!f) return;
        std::atomic<uint64_t> total{0}, sum{0};
        for (unsigned t = 0; t < 4; t++) ts.emplace_back([&, t] {
            std::string buf(300 * KB, 0);
            int err = 0;
            for (;;) {
                const ssize_t n = iro_file_read(f, buf.data(), t ? 4099 : buf.size(), &err);
                if (n <= 0) { CHECK(n == 0); return; }
                total += (uint64_t)n;
                for (ssize_t i = 0; i < n; i++) sum += (uint8_t)buf[(size_t)i];
            }
        });
        for (std::thread &t : ts) t.join();
        ts.clear();
        uint64_t s = 0;
        for (char c : want) s += (uint8_t)c;
        CHECK(total == want.size() && sum == s);
        // and with seeks between them: any place, but no crash and no error
        for (unsigned t = 0; t < 4; t++) ts.emplace_back([&, t] {
            std::string buf(300 * KB, 0);
            int err = 0;
            for (unsigned i = 0; i < 200; i++) {
                CHECK(iro_file_seek(f, (int64_t)((i * 7919u + t * 104729u) % want.size()), SEEK_SET, &err) >= 0);
                CHECK(iro_file_read(f, buf.data(), i % 16 ? 1000 : buf.size(), &err) >= 0);
            }
        });
        for (std::thread &t : ts) t.join();
        ts.clear();
        iro_file_close(f);
    }

    iro_device_test(true, meet);
    for (int t = 0; t < 2; t++) ts.emplace_back([] {
        IroFile *f = open_ok("iro:/mod.iro/battle/Scene One.bin");
        if (!f) return;
        CHECK(rest(f, 64 * KB) == data_of("battle\\Scene One.bin"));
        iro_file_close(f);
    });
    for (std::thread &t : ts) t.join();
    CHECK(g_met);
    iro_device_test(true);
    iro_device_clear();
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    g_dir = argv[1];
    const std::string path = write_iro("mod.iro", g_items);
    const bool threads_only = argc > 2 && !std::strcmp(argv[2], "threads");
    if (!threads_only) {
        test_off(path);
        iro_device_test(true, note);
        CHECK(iro_device_ready());
        CHECK(add("mod.iro", path));
        test_paths();
        test_bytes();
        test_seek();
        test_stat();
        test_requests();
        test_jumps();
        test_cut();   // it clears
        test_long_names();
        CHECK(add("mod.iro", path));
        test_no_memory();
        test_clear(path);
    }
    test_threads(path);
    iro_device_test(false);
    CHECK(!iro_device_ready());
    std::printf("test_iro_device%s: %d passed, %d failed\n", threads_only ? " threads" : "", g_pass.load(), g_fail.load());
    return g_fail ? 1 : 0;
}
