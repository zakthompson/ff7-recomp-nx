#include "save_files.hpp"

#include <cstdio>
#include <ctime>
#include <utime.h>

#include "fsutil.hpp"
#include "psx_saves.hpp"

namespace ff7l::SaveFiles {
namespace {
bool check(int n, std::string *err) {   // :87-89
    if (n >= 1 && n <= FILES) return true;
    if (err) *err = "no Save " + std::to_string(n);
    return false;
}
bool exists(const std::string &p) { return file_size(p) >= 0 || is_dir(p); }
}  // namespace

std::string file(const std::string &save_dir, int n) {
    char b[32];
    std::snprintf(b, sizeof b, "/save%02d.ff7", n - 1);
    return save_dir + b;
}

std::string text(const uint8_t *b, size_t len, size_t at, size_t n) {
    std::string s;
    for (size_t i = 0; i < n && at + i < len; i++) {
        const int c = b[at + i];
        if (c == 0xFF) break;
        if (c + 0x20 < 0x7F) s += (char)(c + 0x20);
    }
    return jtrim(s);
}

std::optional<std::string> describe(const std::string &save_dir, int n) {
    const std::string f = file(save_dir, n);
    if (!is_file(f)) return std::nullopt;
    bool ok = false;
    const std::string raw = read_file(f, &ok);
    if (!ok) return "Cannot be read";
    const std::vector<uint8_t> b(raw.begin(), raw.end());
    if (!PsxSaves::is_pc_save(b)) return "Not a FINAL FANTASY VII save file (" + std::to_string(b.size()) + " bytes)";
    int used = 0, first = -1;
    for (int s = 0; s < 15; s++)
        if (PsxSaves::slot_used(b.data(), s)) {
            used++;
            if (first < 0) first = s;
        }
    if (used == 0) return "Empty";
    std::string sb = std::to_string(used) + (used == 1 ? " save" : " saves");
    const size_t at = (size_t)PsxSaves::PC_HEADER + (size_t)first * PsxSaves::SLOT;
    const std::string name = text(b.data(), b.size(), at + 0x08, 16), place = text(b.data(), b.size(), at + 0x28, 32);
    const int level = b[at + 0x04];
    const char *dot = "  \xC2\xB7  ";   // U+00B7, as the Java's "  ·  "
    if (!name.empty()) sb += dot + name + (level > 0 ? " Lv " + std::to_string(level) : "");
    if (!place.empty()) sb += dot + place;
    return sb;
}

bool move(const std::string &save_dir, int from, int to, std::string *err) {
    if (from == to) return true;
    if (!check(from, err) || !check(to, err)) return false;
    auto fail = [&](const std::string &why) {
        if (err) *err = why;
        return false;
    };
    const std::string a = file(save_dir, from), b = file(save_dir, to);
    if (!is_file(a)) return fail("Save " + std::to_string(from) + " does not exist");
    // plain rename(2), as the Java's renameTo: b is moved away first, so no target exists (Horizon's never replaces)
    if (exists(b)) {
        const std::string tmp = save_dir + "/swap.tmp";
        remove_tree(tmp);
        if (std::rename(b.c_str(), tmp.c_str()) != 0) return fail("cannot move Save " + std::to_string(to));
        if (std::rename(a.c_str(), b.c_str()) != 0) {
            std::rename(tmp.c_str(), b.c_str());
            return fail("cannot move Save " + std::to_string(from));
        }
        if (std::rename(tmp.c_str(), a.c_str()) != 0)
            return fail("cannot move Save " + std::to_string(to) + " to Save " + std::to_string(from));
    } else if (std::rename(a.c_str(), b.c_str()) != 0) {
        return fail("cannot move Save " + std::to_string(from));
    }
    // both count as changed for Steam Cloud saves (best effort: a missing file is not an error, as setLastModified)
    utime(a.c_str(), nullptr);
    utime(b.c_str(), nullptr);
    return true;
}

bool remove(const std::string &save_dir, int n, const std::string &trash, std::string *err) {
    if (!check(n, err)) return false;
    const std::string f = file(save_dir, n);
    if (!is_file(f)) return true;
    make_dirs(trash);
    const std::string keep = trash + f.substr(f.find_last_of('/'));
    remove_tree(keep);
    if (std::rename(f.c_str(), keep.c_str()) != 0) {
        bool ok = false;
        const std::string data = read_file(f, &ok);
        std::string why;
        if (!ok || !write_atomic(keep, data, &why)) {
            if (err) *err = "cannot delete Save " + std::to_string(n);
            return false;
        }
        if (!remove_tree(f)) {
            if (err) *err = "cannot delete Save " + std::to_string(n);
            return false;
        }
    }
    return true;
}

}  // namespace ff7l::SaveFiles
