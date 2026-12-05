#include "save_states.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "fsutil.hpp"

namespace ff7l {
namespace {
uint32_t u32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
int64_t i64(const uint8_t *p) { return (int64_t)((uint64_t)u32(p) | (uint64_t)u32(p + 4) << 32); }
std::string cstr(const uint8_t *b, size_t at, size_t n) {   // SaveStates.java:62-66
    size_t end = at;
    while (end < at + n && b[end] != 0) end++;
    return std::string((const char *)b + at, end - at);
}
}  // namespace

std::string SaveSlot::play_time() const {
    char b[48];
    std::snprintf(b, sizeof b, "%lld:%02lld:%02lld", play_seconds / 3600, play_seconds / 60 % 60, play_seconds % 60);
    return b;
}

SaveStates::SaveStates(const Paths &p) : dir_(p.savestates()) {}

std::string SaveStates::file(int n) const {
    char b[32];
    std::snprintf(b, sizeof b, "/slot%02d.ff7s", n);
    return dir_ + b;
}

// ss_header in ff7_savestate.c: magic[8], version u32, header_size u32, build[64], saved_at i64, mode i32, raw_size u32,
// label[64], location[48], play_seconds u32 (216 bytes; version 3).
SaveSlot SaveStates::read(int n) const {
    SaveSlot s;
    s.number = n;
    std::string f = file(n);
    if (n == 1 && !is_file(f)) f = dir_ + "/quick.ff7s";   // not migrated yet
    s.exists = is_file(f);
    if (!s.exists) return s;
    s.size_bytes = file_size(f);
    uint8_t h[216];
    FILE *in = std::fopen(f.c_str(), "rb");
    if (!in) return s;
    const size_t got = std::fread(h, 1, sizeof h, in);
    std::fclose(in);
    if (got != sizeof h) return s;
    if (h[0] != 'F' || h[1] != 'F' || h[2] != '7' || u32(h + 8) != 3 || u32(h + 12) != 216) return s;
    s.readable = true;
    // Android's DateFormat.MEDIUM/SHORT is locale-bound; here it is the fixed "%Y-%m-%d %H:%M" in local time
    const time_t t = (time_t)i64(h + 80);
    struct tm tmv;
    char w[32] = "";
    if (localtime_r(&t, &tmv) && std::strftime(w, sizeof w, "%Y-%m-%d %H:%M", &tmv) == 0) w[0] = 0;
    s.when = w;
    s.location = cstr(h, 160, 48);
    s.play_seconds = u32(h + 208);
    return s;
}

int SaveStates::current() const {   // SaveStates.java:68-78
    bool ok = false;
    std::string d = read_file(dir_ + "/current.txt", &ok);
    if (!ok) return 1;
    d = jtrim(d.substr(0, 8));
    int k = 0;
    if (!jparse_int(d, &k)) return 1;
    return k >= 1 && k <= SLOTS ? k : 1;
}

bool SaveStates::set_current(int n, std::string *err) {
    return write_atomic(dir_ + "/current.txt", std::to_string(n), err);
}

bool SaveStates::remove(int n) {
    const std::string f = file(n);
    if (n == 1) remove_tree(dir_ + "/quick.ff7s");
    remove_tree(f + ".bak");
    return remove_tree(f);
}

}  // namespace ff7l
