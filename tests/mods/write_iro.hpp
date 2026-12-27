// write_iro.hpp - archives the C++ tests write (IRO 0x10002, as make_test_mods.py write_iro).
#pragma once
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

// entries (name, flags, bytes); an entry whose `at` is set claims that offset (past the end: unreadable).
struct IroEntry { std::string name; int32_t flags; std::string blob; uint64_t at = ~0ull; };
static void write_iro(const std::string &path, const std::vector<IroEntry> &entries) {
    std::string d(16, '\0');
    std::vector<uint64_t> offs;
    for (const IroEntry &e : entries) { offs.push_back(e.at != ~0ull ? e.at : d.size()); d += e.blob; }
    const uint32_t dir_at = (uint32_t)d.size();
    auto put = [&](const void *p, size_t k) { d.append(static_cast<const char *>(p), k); };
    const int32_t count = (int32_t)entries.size();
    put(&count, 4);
    for (size_t i = 0; i < entries.size(); i++) {
        std::string u16;
        for (char c : entries[i].name) { u16 += c; u16 += '\0'; }
        const uint16_t sz[2] = { (uint16_t)(u16.size() + 4 + 16), (uint16_t)u16.size() };
        const int32_t len = (int32_t)entries[i].blob.size();
        put(sz, 4); d += u16; put(&entries[i].flags, 4); put(&offs[i], 8); put(&len, 4);
    }
    const uint32_t hdr[4] = { 0x534F5249u, 0x10002u, 0, dir_at };
    std::memcpy(&d[0], hdr, 16);
    std::ofstream(path, std::ios::binary).write(d.data(), (std::streamsize)d.size());
}
