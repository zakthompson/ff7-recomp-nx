#include "fsutil.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <memory>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#ifdef FF7_RENAME_IMPL   // the Mac harness stands in for Horizon's rename (tests/launcher)
extern "C" int FF7_RENAME_IMPL(const char *, const char *);
#endif
#include "ff7_rename.h"
#include "fs_priority.hpp"
#include "log.hpp"
#include "pace_gate.hpp"

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace ff7l {

static std::function<uint64_t(const std::string &)> g_free_space_hook;
static std::function<bool(const std::string &)> g_big_file_hook;   // set_big_file_hook_for_tests
static std::function<Listed(const std::string &, const EachEntry &)> g_dir_lister;   // set_dir_lister_for_tests
static std::atomic<uint64_t> g_big_file_limit{0xFFFFFFFFull};     // FAT32's largest file: 4 GB - 1

bool write_atomic(const std::string &path, std::string_view data, std::string *err) {
    auto fail = [&](const std::string &why) {
        if (err) *err = why;
        return false;
    };
    const size_t slash = path.find_last_of('/');
    if (slash != std::string::npos && slash > 0 && !make_dirs(path.substr(0, slash)))
        return fail("cannot make the folder of " + path);
    const std::string part = path + ".part";
    int fd = ::open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return fail("cannot open " + part + ": " + strerror(errno));
    size_t off = 0;
    while (off < data.size()) {
        ssize_t n = ::write(fd, data.data() + off, data.size() - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            const std::string why = std::string("write to ") + part + " failed: " + strerror(errno);
            ::close(fd);
            ::unlink(part.c_str());
            return fail(why);
        }
        off += (size_t)n;
    }
    if (::fsync(fd) != 0) {
        const std::string why = std::string("fsync of ") + part + " failed: " + strerror(errno);
        ::close(fd);
        ::unlink(part.c_str());
        return fail(why);
    }
    if (::close(fd) != 0) {
        ::unlink(part.c_str());
        return fail(std::string("close of ") + part + " failed: " + strerror(errno));
    }
    if (ff7_rename_replace(part.c_str(), path.c_str()) != 0) {
        const std::string why = std::string("rename of ") + part + " to " + path + " failed: " + strerror(errno);
        ::unlink(part.c_str());
        return fail(why);
    }
    if (err) err->clear();
    return true;
}

bool rename_replace(const std::string &from, const std::string &to) {
    return ff7_rename_replace(from.c_str(), to.c_str()) == 0;
}

bool rename_plain(const std::string &from, const std::string &to) { return FF7_RENAME_IMPL(from.c_str(), to.c_str()) == 0; }

bool replace_keep_bak(const std::string &tmp, const std::string &path, const std::string &bak) {
    return ff7_replace_keep_bak(tmp.c_str(), path.c_str(), bak.c_str()) == 0;
}

std::string fs_error() {
    std::string s = strerror(errno);
#ifdef __SWITCH__
    char rc[32];
    std::snprintf(rc, sizeof rc, ", rc 0x%x", (unsigned)fsdevGetLastResult());
    s += rc;
#endif
    return s;
}

std::string read_file(const std::string &path, bool *ok) {
    std::string out;
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) {
        if (ok) *ok = false;
        return out;
    }
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    const bool good = !ferror(f);
    fclose(f);
    if (ok) *ok = good;
    return good ? out : std::string();
}

bool is_dir(const std::string &p) {
    struct stat st;
    return ::stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
bool is_file(const std::string &p) {
    struct stat st;
    return ::stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool make_dirs(const std::string &dir) {
    if (dir.empty()) return false;
    if (is_dir(dir)) return true;
    for (size_t i = 1; i <= dir.size(); i++) {
        if (i != dir.size() && dir[i] != '/') continue;
        const std::string part = dir.substr(0, i);
        if (part.back() == '/' || part.back() == ':') continue;   // "sdmc:" and "//" are not folders to make
        if (!is_dir(part) && ::mkdir(part.c_str(), 0755) != 0 && errno != EEXIST) return false;
    }
    return is_dir(dir);
}

std::vector<std::string> list_dir(const std::string &dir) {
    std::vector<std::string> out;
    DIR *d = ::opendir(dir.c_str());
    if (!d) return out;
    while (struct dirent *e = ::readdir(d)) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        out.emplace_back(e->d_name);
    }
    ::closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

#ifdef __SWITCH__
// The device's own open session (fsdev's), as fsdevCreateFile below: only the folder's handle is opened, and closed again
// on every way out. FsDirectoryEntry has the type and, without FsDirOpenMode_NoFileSize, the size.
static Listed platform_list(const std::string &dir, ff7mods::PaceGate *gate, const EachEntry &each) {
    using Op = ff7mods::PaceGate::Op;
    constexpr size_t BATCH = 32;   // fsdev's own readdir batch (25 KB)
    FsFileSystem *fs = nullptr;
    char at[FS_MAX_PATH];
    if (fsdevTranslatePath(dir.c_str(), &fs, at) != 0 || !fs) return Listed::Failed;
    const std::unique_ptr<FsDirectoryEntry[]> batch(new FsDirectoryEntry[BATCH]);
    struct Handle {
        ff7mods::PaceGate *gate;
        FsDir d{};
        bool open = false;
        ~Handle() {
            if (!open) return;
            Op op(gate);
            fsDirClose(&d);
        }
    } h{gate};
    {
        Op op(gate);
        h.open = R_SUCCEEDED(fsFsOpenDirectory(fs, at, FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &h.d));
    }
    if (!h.open) return Listed::Failed;
    for (;;) {
        s64 n = 0;
        {
            Op op(gate);
            if (R_FAILED(fsDirRead(&h.d, &n, BATCH, batch.get()))) return Listed::Failed;
        }
        if (n <= 0) return Listed::Whole;
        for (s64 i = 0; i < n; i++) {
            const FsDirectoryEntry &e = batch[i];
            const bool file = e.type == FsDirEntryType_File;
            if (!each({e.name, file ? 'f' : e.type == FsDirEntryType_Dir ? 'd' : '\0', file ? (uint64_t)e.file_size : 0}))
                return Listed::Stopped;
        }
    }
}
#else
static Listed platform_list(const std::string &dir, ff7mods::PaceGate *gate, const EachEntry &each) {
    using Op = ff7mods::PaceGate::Op;
    const std::unique_ptr<DIR, int (*)(DIR *)> d(::opendir(dir.c_str()), ::closedir);
    if (!d) return Listed::Failed;
    for (;;) {
        DirEntry out{"", 0, 0};
        {
            Op op(gate);
            const struct dirent *e = ::readdir(d.get());
            if (!e) return Listed::Whole;
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            struct stat st;
            if (::lstat((dir + "/" + e->d_name).c_str(), &st) != 0) continue;   // gone meanwhile
            out.name = e->d_name;
            if (S_ISDIR(st.st_mode)) out.type = 'd';
            else if (S_ISREG(st.st_mode)) { out.type = 'f'; out.size = (uint64_t)st.st_size; }
        }
        if (!each(out)) return Listed::Stopped;
    }
}
#endif

Listed list_entries_quiet(const std::string &dir, ff7mods::PaceGate *gate, const EachEntry &each) {
    return g_dir_lister ? g_dir_lister(dir, each) : platform_list(dir, gate, each);
}

static std::atomic<long long> g_unread_said{0};   // steady seconds of the last line; 0: none yet (constant-initialised)
static std::atomic<unsigned> g_unread_more{0};    // folders not said since

Listed list_entries(const std::string &dir, ff7mods::PaceGate *gate, const EachEntry &each) {
    const Listed r = list_entries_quiet(dir, gate, each);
    if (r != Listed::Failed) return r;
    using namespace std::chrono;
    const long long now = duration_cast<seconds>(steady_clock::now().time_since_epoch()).count() + 1;
    long long was = g_unread_said.load();
    if ((was && now - was < 10) || !g_unread_said.compare_exchange_strong(was, now)) {
        g_unread_more++;
        return r;
    }
    const unsigned more = g_unread_more.exchange(0);
    log("launcher: %s could not be read to its end (%smore within 10 s are counted, not named)", dir.c_str(),
        more ? (std::to_string(more) + " more since the last such line; ").c_str() : "");
    return r;
}

std::vector<DirEntry> sorted_entries(const std::string &dir, ff7mods::PaceGate *gate) {
    std::vector<DirEntry> out;
    list_entries(dir, gate, [&](const DirEntry &e) { out.push_back(e); return true; });
    std::sort(out.begin(), out.end(), [](const DirEntry &a, const DirEntry &b) { return a.name < b.name; });
    return out;
}

static std::string find_file_in(const std::string &dir, const std::function<bool(const std::string &)> &yes, ff7mods::PaceGate *gate) {
    const std::vector<DirEntry> entries = sorted_entries(dir, gate);
    for (const DirEntry &e : entries)
        if (e.type == 'f' && yes(lower_ascii(e.name))) return dir + "/" + e.name;
    for (const DirEntry &e : entries)
        if (e.type == 'd') {
            const std::string x = find_file_in(dir + "/" + e.name, yes, gate);
            if (!x.empty()) return x;
        }
    return std::string();
}

std::string find_file(const std::string &dir, const std::function<bool(const std::string &)> &yes) {
    ff7mods::PaceGate gate(true);
    const ff7mods::BackgroundFsPriority priority(true);
    return find_file_in(dir, yes, &gate);
}

void set_dir_lister_for_tests(std::function<Listed(const std::string &, const EachEntry &)> f) { g_dir_lister = std::move(f); }

// What the listing says decides (a link is unlinked, its target left alone): one request to delete each, no lookup
static void remove_entry(const std::string &path, bool folder, ff7mods::PaceGate *gate) {
    if (folder)
        for (const DirEntry &e : sorted_entries(path, gate)) remove_entry(path + "/" + e.name, e.type == 'd', gate);
    ff7mods::PaceGate::Op op(gate);
    if (folder) ::rmdir(path.c_str());
    else ::unlink(path.c_str());
}

// At the normal file priority: the UI thread may be waiting for it (uninstall.cpp, a mod that cannot be moved)
bool remove_tree(const std::string &path) {
    struct stat st;
    if (::lstat(path.c_str(), &st) != 0) return true;   // already gone
    ff7mods::PaceGate gate(true);
    remove_entry(path, S_ISDIR(st.st_mode), &gate);
    return ::lstat(path.c_str(), &st) != 0;
}

int64_t mtime_ms(const std::string &path) {
    struct stat st;
    if (::stat(path.c_str(), &st) != 0) return -1;
    return (int64_t)st.st_mtime * 1000;
}

int64_t file_size(const std::string &path) {
    struct stat st;
    if (::stat(path.c_str(), &st) != 0) return -1;
    return (int64_t)st.st_size;
}

// M4b-R24: statvfs first; when it fails or reports 0 blocks, the SD filesystem's free space (Horizon)
uint64_t free_space(const std::string &path) {
    if (g_free_space_hook) return g_free_space_hook(path);
    struct statvfs sv;
    if (::statvfs(path.c_str(), &sv) == 0 && sv.f_blocks != 0) return (uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize;
#ifdef __SWITCH__
    FsFileSystem *fs = fsdevGetDeviceFileSystem("sdmc");
    s64 free_bytes = 0;
    if (fs && R_SUCCEEDED(fsFsGetFreeSpace(fs, "/", &free_bytes)) && free_bytes > 0) return (uint64_t)free_bytes;
#endif
    return 0;
}

void set_free_space_for_tests(std::function<uint64_t(const std::string &)> f) { g_free_space_hook = std::move(f); }

#ifdef __SWITCH__
static std::atomic<bool> g_big_file_fail_logged{false};   // one line per process (constant-initialised)

// fsdevCreateFile translates the stdio path through fsdev's own FS_MAX_PATH buffer (device, cwd, length checks) and
// creates on that device's already open session: no FS session is opened or closed
static bool nx_create_big_file(const std::string &path) {
    if (is_file(path)) ::unlink(path.c_str());   // emptied by the caller's open anyway; a folder there is left alone
    const Result rc = fsdevCreateFile(path.c_str(), 0, FsCreateOption_BigFile);
    if (R_FAILED(rc)) {
        if (!g_big_file_fail_logged.exchange(true))
            log("launcher: cannot make %s a big file (rc 0x%x): written as a plain file (4 GB at most on FAT32)",
                path.c_str(), (unsigned)rc);
        return false;
    }
    log("launcher: %s made a big file", path.c_str());
    return true;
}
#endif

bool create_big_file(const std::string &path) {
    if (g_big_file_hook) return g_big_file_hook(path);
#ifdef __SWITCH__
    return nx_create_big_file(path);
#else
    return false;
#endif
}

bool needs_big_file(uint64_t size) { return size > g_big_file_limit.load(); }
uint64_t big_file_limit() { return g_big_file_limit.load(); }

void set_big_file_hook_for_tests(std::function<bool(const std::string &)> f) { g_big_file_hook = std::move(f); }
void set_big_file_limit_for_tests(uint64_t bytes) { g_big_file_limit = bytes ? bytes : 0xFFFFFFFFull; }

std::string lower_ascii(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}


std::string jtrim(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') a++;
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}

bool jparse_int(const std::string &s, int *out) {
    size_t i = 0;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) i++;
    if (i == s.size()) return false;
    for (size_t k = i; k < s.size(); k++)
        if (s[k] < '0' || s[k] > '9') return false;
    errno = 0;
    long long v = std::strtoll(s.c_str(), nullptr, 10);
    if (errno != 0 || v < -2147483648LL || v > 2147483647LL) return false;
    *out = (int)v;
    return true;
}
}  // namespace ff7l
