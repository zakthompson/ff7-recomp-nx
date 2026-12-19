#include "fsutil.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#ifdef FF7_RENAME_IMPL   // the Mac harness stands in for Horizon's rename (tests/launcher)
extern "C" int FF7_RENAME_IMPL(const char *, const char *);
#endif
#include "ff7_rename.h"
#include "log.hpp"

#ifdef __SWITCH__
#include <switch.h>
#endif

namespace ff7l {

static std::function<uint64_t(const std::string &)> g_free_space_hook;
static std::function<bool(const std::string &)> g_big_file_hook;   // set_big_file_hook_for_tests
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

bool replace_keep_bak(const std::string &tmp, const std::string &path, const std::string &bak) {
    return ff7_replace_keep_bak(tmp.c_str(), path.c_str(), bak.c_str()) == 0;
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

bool remove_tree(const std::string &path) {
    struct stat st;
    if (::lstat(path.c_str(), &st) != 0) return true;   // already gone
    if (S_ISDIR(st.st_mode)) {
        for (const std::string &n : list_dir(path)) remove_tree(path + "/" + n);
        ::rmdir(path.c_str());
    } else {
        ::unlink(path.c_str());
    }
    return ::lstat(path.c_str(), &st) != 0;
}

uint64_t tree_bytes(const std::string &path) {
    struct stat st;
    if (::lstat(path.c_str(), &st) != 0) return 0;
    if (S_ISREG(st.st_mode)) return (uint64_t)st.st_size;
    if (!S_ISDIR(st.st_mode)) return 0;
    uint64_t sum = 0;
    for (const std::string &n : list_dir(path)) sum += tree_bytes(path + "/" + n);
    return sum;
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

// The SD card's filesystem session fsdev already holds (fsdevGetDeviceFileSystem opens and closes nothing), its paths
// without "sdmc:"
static bool nx_create_big_file(const std::string &path) {
    if (path.compare(0, 6, "sdmc:/") != 0) return false;   // not on the SD card: a plain file, as before
    auto failed = [&](Result rc) {
        if (!g_big_file_fail_logged.exchange(true))
            log("launcher: cannot make %s a big file (rc 0x%x): written as a plain file (4 GB at most on FAT32)",
                path.c_str(), (unsigned)rc);
        return false;
    };
    FsFileSystem *fs = fsdevGetDeviceFileSystem("sdmc");
    if (!fs) return failed(MAKERESULT(Module_Libnx, LibnxError_NotFound));
    if (is_file(path)) ::unlink(path.c_str());   // emptied by the caller's open anyway; a folder there is left alone
    const Result rc = fsFsCreateFile(fs, path.c_str() + 5, 0, FsCreateOption_BigFile);
    if (R_FAILED(rc)) return failed(rc);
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
