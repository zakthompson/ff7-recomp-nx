#include "psx_saves.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <unistd.h>

#include "fsutil.hpp"
#include "log.hpp"
#include "unzip.hpp"

namespace ff7l::PsxSaves {
namespace {

// the regions FF7's save names carry (:23)
const char *const REGIONS[] = {"94163", "00867", "00868", "00869", "00900", "00700", "01057"};

bool is_ff7(const std::string &region) {
    for (const char *r : REGIONS)
        if (region == r) return true;
    return false;
}

bool is_digit(int c) { return c >= '0' && c <= '9'; }

// Pattern B[A-Z]{5}-(\d{5})FF7-S(\d\d) with Matcher.lookingAt, on the 20 bytes at p; true with the region and save number
bool match_name(const uint8_t *p, std::string *region, int *slot) {
    if (p[0] != 'B') return false;
    for (int i = 1; i <= 5; i++)
        if (p[i] < 'A' || p[i] > 'Z') return false;
    if (p[6] != '-') return false;
    for (int i = 7; i <= 11; i++)
        if (!is_digit(p[i])) return false;
    if (std::memcmp(p + 12, "FF7-S", 5) != 0 || !is_digit(p[17]) || !is_digit(p[18])) return false;
    *region = std::string((const char *)p + 7, 5);
    *slot = (p[17] - '0') * 10 + (p[18] - '0');
    return true;
}

// The 128 KiB raw card inside d, or empty when it is not a card (:150-159)
std::vector<uint8_t> raw_card(const std::vector<uint8_t> &d) {
    const size_t offsets[] = {0, 0x0F40 /* DexDrive .gme */, 0x80 /* PSP .vmp */, 0x40 /* VGS */};
    for (size_t off : offsets)
        if (d.size() >= off + 0x20000 && d[off] == 'M' && d[off + 1] == 'C')
            return std::vector<uint8_t>(d.begin() + off, d.begin() + off + 0x20000);
    return {};
}

void put_slot(std::vector<uint8_t> &pc, int slot, const uint8_t *src) {   // :166-175
    const size_t dst = (size_t)PC_HEADER + (size_t)slot * SLOT;
    std::memcpy(&pc[dst], src, SLOT);
    pc[dst + 0x10DA] &= (uint8_t) ~(1 << 2);   // options: normal (not custom) controls
    const uint16_t c = crc(pc.data(), dst);
    pc[dst] = (uint8_t)c;
    pc[dst + 1] = (uint8_t)(c >> 8);
}

// Writes the PC file to the first free saveNN.ff7 (:112-125). The Java writes in place; this writes import.tmp (no list of
// saves has that name) through write_atomic (M4b-R19), then gives it the number with a plain rename. While it runs, a delete
// in the mod cache can bring a save back to that number (mods.h, "The player's saves"), as the only copy: Horizon's rename
// then fails, and the next free number is tried.
void write_first_free(const std::vector<uint8_t> &pc, const std::string &save_dir, Result *r) {
    make_dirs(save_dir);
    const std::string tmp = save_dir + "/import.tmp";
    struct Gone {   // on every way out (after the rename nothing has the name)
        const std::string &f;
        ~Gone() { ::unlink(f.c_str()); }
    } gone{tmp};
    bool written = false;
    for (int n = 0; n < FILES; n++) {
        char nm[32];
        std::snprintf(nm, sizeof nm, "/save%02d.ff7", n);
        const std::string f = save_dir + nm;
        auto taken = [&] { return file_size(f) >= 0 || is_dir(f); };
        if (taken()) continue;
        std::string err;
        if (!written && !write_atomic(tmp, std::string_view((const char *)pc.data(), pc.size()), &err))
            throw ImportError("cannot write " + f + ": " + err);
        written = true;
        if (rename_plain(tmp, f)) {
            r->game_number = n + 1;
            return;
        }
        err = std::strerror(errno);
        if (!taken()) throw ImportError("cannot write " + f + ": " + err);
    }
    throw ImportError("all " + std::to_string(FILES) + " save files (Save 1-10) are in use; delete one first");
}

Result import_card(const std::vector<uint8_t> &data, const std::string &save_dir) {   // :89-118
    const std::vector<uint8_t> card = raw_card(data);
    std::vector<uint8_t> pc(PC_SIZE, 0);
    pc[0] = 0x71; pc[1] = 0x73; pc[2] = 0x27; pc[3] = 0x06;
    Result r;
    if (!card.empty()) {
        for (int i = 1; i < 16; i++) {
            const size_t f = 0x80 * (size_t)i;
            if (card[f] != 0x51) continue;
            std::string region;
            int n = 0;
            if (!match_name(&card[f + 0x0A], &region, &n) || !is_ff7(region)) continue;
            const int slot = n - 1;
            if (slot < 0 || slot > 14) continue;
            put_slot(pc, slot, &card[0x2000 * (size_t)i + 0x200]);
            r.saves++;
        }
    } else if (data.size() == 0x2000 && data[0] == 'S' && data[1] == 'C') {
        put_slot(pc, 0, &data[0x200]);
        r.saves = 1;
    } else {
        throw ImportError("this is not a FINAL FANTASY VII PC save (saveNN.ff7) or a PlayStation memory card");
    }
    if (r.saves == 0) throw ImportError("there are no FINAL FANTASY VII saves on this memory card");
    int used5 = 0, used6 = 0;
    for (int s = 0; s < 15; s++) {
        if (!slot_used(pc.data(), s)) continue;
        if (s < 8) used5 |= 1 << s; else used6 |= 1 << (s - 8);
    }
    pc[5] = (uint8_t)used5;
    pc[6] = (uint8_t)used6;
    write_first_free(pc, save_dir, &r);
    return r;
}

// Copies a PC save file, unchanged (it is the game's own format), to the first free save file (:128-136)
Result import_pc(const std::vector<uint8_t> &data, const std::string &save_dir) {
    if (!is_pc_save(data)) throw ImportError("this is not a FINAL FANTASY VII PC save file (saveNN.ff7)");
    Result r;
    for (int s = 0; s < 15; s++)
        if (slot_used(data.data(), s)) r.saves++;
    if (r.saves == 0) throw ImportError("this save file is empty");
    write_first_free(data, save_dir, &r);
    return r;
}

bool ends_with(const std::string &s, const char *x) {
    const size_t n = std::strlen(x);
    return s.size() >= n && s.compare(s.size() - n, n, x) == 0;
}

}  // namespace

bool is_zip(const std::vector<uint8_t> &d) { return d.size() >= 4 && d[0] == 'P' && d[1] == 'K' && d[2] == 3 && d[3] == 4; }

bool is_pc_save(const std::vector<uint8_t> &d) {
    return d.size() == (size_t)PC_SIZE && d[0] == 0x71 && d[1] == 0x73 && d[2] == 0x27 && d[3] == 0x06;
}

bool slot_used(const uint8_t *pc, int slot) {
    const size_t at = (size_t)PC_HEADER + (size_t)slot * SLOT;
    const int ck = pc[at] | pc[at + 1] << 8;
    if (ck == 0x4D1D) return false;   // the checksum of an empty slot
    for (int i = 0; i < SLOT; i++)
        if (pc[at + i] != 0) return true;
    return false;
}

uint16_t crc(const uint8_t *b, size_t slot_start) {
    unsigned r = 0xFFFF;
    for (size_t i = slot_start + 4; i < slot_start + SLOT; i++) {
        r ^= (unsigned)b[i] << 8;
        for (int k = 0; k < 8; k++) r = (r & 0x8000) ? ((r << 1) ^ 0x1021) & 0xFFFF : (r << 1) & 0xFFFF;
    }
    return (uint16_t)(r ^ 0xFFFF);
}

Result import_any(const std::vector<uint8_t> &data, const std::string &save_dir) {
    return is_pc_save(data) ? import_pc(data, save_dir) : import_card(data, save_dir);
}

std::vector<Entry> unzip(const std::vector<uint8_t> &zip) {
    std::vector<Entry> out;
    std::string why, err;
    // the one minizip loop (unzip.hpp); the Java's limits stay here: 64 entries, 1 MB each, all in memory
    const bool ok = zip_read_entries(zip, [&](const ZipEntry &e, const ZipRead &read) {
        const std::string &path = e.path;
        const std::string name = path.substr(path.find_last_of('/') == std::string::npos ? 0 : path.find_last_of('/') + 1);
        if (e.dir || name.empty() || name[0] == '.' || path.compare(0, 9, "__MACOSX/") == 0) return true;
        if ((int)out.size() >= MAX_ENTRIES) {
            why = "this zip holds too many files (" + std::to_string(MAX_ENTRIES) + " at most)";
            return false;
        }
        std::vector<uint8_t> data;
        std::vector<uint8_t> buf(65536);
        bool big = false;
        for (;;) {
            const long n = read(buf.data(), buf.size());
            if (n < 0) {
                why = "cannot unpack " + path + ": damaged data";
                return false;
            }
            if (n == 0) break;
            if (data.size() + (size_t)n > (size_t)MAX_FILE) { big = true; break; }
            data.insert(data.end(), buf.begin(), buf.begin() + n);
        }
        Entry en;
        en.name = name;
        if (!big) en.data = std::move(data);
        out.push_back(std::move(en));
        return true;
    }, &err);
    if (!ok) throw ImportError(!why.empty() ? why : err.empty() ? "this zip cannot be read" : err);
    std::stable_sort(out.begin(), out.end(), [](const Entry &a, const Entry &b) { return lower_ascii(a.name) < lower_ascii(b.name); });
    return out;
}

bool save_name(const std::string &name) {
    const std::string n = lower_ascii(name);
    for (const char *x : {".ff7", ".mcd", ".mcr", ".srm", ".gme", ".vmp", ".mc", ".mcs", ".ps1", ".vgs", ".mem", ".psm", ".ddf"})
        if (ends_with(n, x)) return true;
    // b[a-z]{5}-\d{5}ff7-s\d\d.* : a single exported save block
    if (n.size() < 19 || n[0] != 'b') return false;
    for (int i = 1; i <= 5; i++)
        if (n[i] < 'a' || n[i] > 'z') return false;
    if (n[6] != '-') return false;
    for (int i = 7; i <= 11; i++)
        if (!is_digit(n[i])) return false;
    return n.compare(12, 5, "ff7-s") == 0 && is_digit(n[17]) && is_digit(n[18]);
}

std::vector<Result> import_file(const std::string &path, const std::string &save_dir, std::vector<std::string> *errors) {
    std::vector<Result> results;
    auto note = [&](const std::string &line) {
        log("psx_saves: %s", line.c_str());
        if (errors) errors->push_back(line);
    };
    std::vector<uint8_t> b;
    FILE *in = std::fopen(path.c_str(), "rb");
    if (!in) {
        note("Not imported: cannot open the file");
        return results;
    }
    std::vector<uint8_t> buf(65536);
    for (size_t n; (n = std::fread(buf.data(), 1, buf.size(), in)) > 0;) {   // java:2722-2731: reads up to MAX_ZIP + 1
        b.insert(b.end(), buf.begin(), buf.begin() + n);
        if (b.size() > (size_t)MAX_ZIP) break;
    }
    const bool bad = std::ferror(in) != 0;
    std::fclose(in);
    if (bad) {
        note("Not imported: cannot read the file");
        return results;
    }
    auto one = [&](const std::vector<uint8_t> &d, const std::string &label) {
        try {
            results.push_back(import_any(d, save_dir));
            results.back().name = label.empty() ? "" : label.substr(0, label.size() - 2);   // "<name>: "
        } catch (const ImportError &e) {
            note(label + "Not imported: " + e.what());
        }
    };
    if (is_zip(b)) {
        // a zip (Export saves', a problem report, a pack from a website): each save in it
        if (b.size() > (size_t)MAX_ZIP) {
            note("Not imported: this zip is too big for a pack of saves");
            return results;
        }
        std::vector<Entry> es;
        try {
            es = unzip(b);
        } catch (const ImportError &e) {
            note(std::string("Not imported: ") + e.what());
            return results;
        }
        int found = 0;
        for (const Entry &e : es) {
            const bool likely = save_name(e.name);
            if (!e.data) {
                if (likely) note(e.name + ": Not imported: too big to be a save");
                continue;
            }
            if (!likely && !is_pc_save(*e.data)) continue;   // a readme, a log...
            found++;
            one(*e.data, e.name + ": ");
        }
        if (found == 0) note("Not imported: there are no FINAL FANTASY VII saves in this zip");
        return results;
    }
    if (b.size() > (size_t)MAX_FILE) {
        note("Not imported: this file is too big to be a save or a memory card");
        return results;
    }
    one(b, "");
    return results;
}

std::string import_line(const Result &r) {
    const std::string game = "Save " + std::to_string(r.game_number);
    return (r.name.empty() ? "" : r.name + ": ") + std::to_string(r.saves) + (r.saves == 1 ? " save" : " saves") +
           " imported into " + game + ". In game: Continue, then pick " + game + ".";
}

}  // namespace ff7l::PsxSaves
