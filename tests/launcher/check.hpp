// check.hpp: the launcher tests' harness (tools/test_launcher.sh builds each tests/launcher/test_*.cpp into one binary).
// CHECK(c), CHECK_EQ(a, b), TEST(name) (a static registry run by main below) and ff7l_test::TempDir.
#pragma once
#include "fsutil.hpp"

#include <cstdio>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include <cstdlib>
#include <sys/stat.h>

namespace ff7l_test {

struct Registry {
    std::vector<std::pair<std::string, std::function<void()>>> tests;
    int fails = 0;
    std::string current;
    int tmp_seq = 0;
};
inline Registry &reg() {
    static Registry r;
    return r;
}
struct Register {
    Register(const char *name, std::function<void()> fn) { reg().tests.emplace_back(name, std::move(fn)); }
};

template <class T>
inline std::string show(const T &v) {
    std::ostringstream o;
    o << v;
    return o.str();
}
inline std::string show(const std::string &v) { return "\"" + v + "\""; }
inline std::string show(const char *v) { return std::string("\"") + v + "\""; }
inline std::string show(const std::vector<std::string> &v) {
    std::string o = "[";
    for (size_t i = 0; i < v.size(); i++) o += (i ? ", \"" : "\"") + v[i] + "\"";
    return o + "]";
}
inline std::string show(bool v) { return v ? "true" : "false"; }

inline void fail(const char *file, int line, const std::string &what) {
    reg().fails++;
    std::fprintf(stderr, "FAIL %s:%d [%s]: %s\n", file, line, reg().current.c_str(), what.c_str());
}

// A fresh folder per test under build/launcher-test/tmp, removed on success (kept when the test failed).
class TempDir {
public:
    TempDir() : fails_at_start_(reg().fails) {
        path_ = std::string(std::getenv("FF7L_TEST_TMP") ? std::getenv("FF7L_TEST_TMP") : "build/launcher-test/tmp") + "/" + reg().current + "-" + std::to_string(++reg().tmp_seq);
        ff7l::remove_tree(path_);
        ff7l::make_dirs(path_);
    }
    ~TempDir() {
        if (reg().fails == fails_at_start_) ff7l::remove_tree(path_);
    }
    TempDir(const TempDir &) = delete;
    TempDir &operator=(const TempDir &) = delete;
    const std::string &path() const { return path_; }
    std::string at(const std::string &rel) const { return path_ + "/" + rel; }

private:
    std::string path_;
    int fails_at_start_;
};

// Whether this process has the file at path open: Horizon then neither renames nor deletes it, which the Mac would do.
inline bool is_open(const std::string &path) {
    struct stat want, st;
    if (::stat(path.c_str(), &want) != 0) return false;
    for (int fd = 0; fd < 1024; fd++)
        if (::fstat(fd, &st) == 0 && st.st_dev == want.st_dev && st.st_ino == want.st_ino) return true;
    return false;
}

}  // namespace ff7l_test

#define CHECK(c) do { if (!(c)) ff7l_test::fail(__FILE__, __LINE__, #c); } while (0)
#define CHECK_EQ(a, b) do { auto&& _a = (a); auto&& _b = (b); if (!(_a == _b)) \
    ff7l_test::fail(__FILE__, __LINE__, std::string(#a " == " #b ": ") + ff7l_test::show(_a) + " vs " + ff7l_test::show(_b)); } while (0)
#define TEST(name) \
    static void ff7l_test_##name(); \
    static ff7l_test::Register ff7l_reg_##name(#name, ff7l_test_##name); \
    static void ff7l_test_##name()

int main() {
    auto &r = ff7l_test::reg();
    int passed = 0;
    for (auto &t : r.tests) {
        r.current = t.first;
        const int before = r.fails;
        t.second();
        if (r.fails == before) { passed++; std::printf("ok   %s\n", t.first.c_str()); }
        else std::printf("FAIL %s\n", t.first.c_str());
    }
    std::printf("ff7l_tests passed=%d failed=%zu\n", passed, r.tests.size() - (size_t)passed);
    return r.fails ? 1 : 0;
}
