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
// bytes as UTF-8, each invalid sequence becoming U+FFFD, as new String(b, UTF_8) does (a truncated or overlong sequence
// is one replacement per maximal invalid prefix)
std::string utf8_clean(const uint8_t *b, size_t n) {
    std::string o;
    for (size_t i = 0; i < n;) {
        const uint8_t c = b[i];
        size_t len = c < 0x80 ? 1 : c >= 0xC2 && c <= 0xDF ? 2 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
        if (len == 1) { o += (char)c; i++; continue; }
        size_t k = 1;
        if (len) {
            uint8_t lo = 0x80, hi = 0xBF;   // the second byte's range
            if (c == 0xE0) lo = 0xA0;
            else if (c == 0xED) hi = 0x9F;
            else if (c == 0xF0) lo = 0x90;
            else if (c == 0xF4) hi = 0x8F;
            if (i + 1 < n && b[i + 1] >= lo && b[i + 1] <= hi) {
                k = 2;
                while (k < len && i + k < n && (b[i + k] & 0xC0) == 0x80) k++;
            }
        }
        if (len && k == len) o.append((const char *)b + i, len);
        else o += "\xEF\xBF\xBD";
        i += k;
    }
    return o;
}
std::string cstr(const uint8_t *b, size_t at, size_t n) {   // SaveStates.java:62-66
    size_t end = at;
    while (end < at + n && b[end] != 0) end++;
    return utf8_clean(b + at, end - at);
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
    // at most 8 bytes are read, as the Java's buf[8]
    char buf[8];
    FILE *in = std::fopen((dir_ + "/current.txt").c_str(), "rb");
    if (!in) return 1;
    const size_t got = std::fread(buf, 1, sizeof buf, in);
    std::fclose(in);
    const std::string d = jtrim(std::string(buf, got));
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
