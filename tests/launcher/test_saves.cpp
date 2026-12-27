// Task 9: SaveStates, SaveFiles, PsxSaves and the SD file browser. Every fixture is built here, as bytes (no game bytes).
#include "check.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <unistd.h>
#include <utime.h>

#include "file_browser.hpp"
#include "fsutil.hpp"
#include "paths.hpp"
#include "psx_saves.hpp"
#include "save_files.hpp"
#include "save_states.hpp"

// Horizon's rename (tools/test_launcher.sh: -DFF7_RENAME_IMPL): a taken name is refused. g_rescued: once, a save comes to that
// path (a rescue of the mod cache) between the caller's look and its rename. g_refused: a rename to it fails as on a bad card.
static std::string g_rescued, g_refused;
extern "C" int ff7l_test_rename(const char *a, const char *b) {
    if (g_rescued == b) {
        g_rescued.clear();
        FILE *f = fopen(b, "wb");
        fputs("rescued", f);
        fclose(f);
    }
    if (g_refused == b) { errno = EIO; return -1; }
    if (access(b, F_OK) == 0) { errno = EEXIST; return -1; }
    return rename(a, b);
}

using namespace ff7l;
using Bytes = std::vector<uint8_t>;

namespace ff7l_test {
inline std::string show(const std::vector<uint8_t> &v) { return "bytes[" + std::to_string(v.size()) + "]"; }
}  // namespace ff7l_test

namespace {

void put32(Bytes &b, size_t at, uint32_t v) { for (int i = 0; i < 4; i++) b[at + i] = (uint8_t)(v >> (8 * i)); }
void put(const std::string &path, const Bytes &d) { CHECK(write_atomic(path, std::string_view((const char *)d.data(), d.size()), nullptr)); }
Bytes slurp(const std::string &p) {
    bool ok = false;
    const std::string s = read_file(p, &ok);
    CHECK(ok);
    return Bytes(s.begin(), s.end());
}
std::string desc(const std::string &d, int n) {
    const auto r = SaveFiles::describe(d, n);
    return r ? *r : "(none)";
}
std::string str(const std::string &p) { bool ok; return read_file(p, &ok); }

// ---- save states
Bytes state_header(uint32_t version, uint32_t size, uint32_t secs, int64_t saved_at, const char *loc) {
    Bytes h(216 + 40, 0);
    h[0] = 'F'; h[1] = 'F'; h[2] = '7';
    put32(h, 8, version);
    put32(h, 12, size);
    for (int i = 0; i < 8; i++) h[80 + i] = (uint8_t)((uint64_t)saved_at >> (8 * i));
    for (size_t i = 0; loc[i]; i++) h[160 + i] = (uint8_t)loc[i];
    put32(h, 208, secs);
    return h;
}

// ---- PC saves and cards
Bytes pc_save() {
    Bytes pc(PsxSaves::PC_SIZE, 0);
    pc[0] = 0x71; pc[1] = 0x73; pc[2] = 0x27; pc[3] = 0x06;
    return pc;
}
void fill_slot(Bytes &pc, int slot, const char *name, int level, const char *place) {
    const size_t at = PsxSaves::PC_HEADER + (size_t)slot * PsxSaves::SLOT;
    for (int i = 8; i < PsxSaves::SLOT; i++) pc[at + i] = (uint8_t)(0x11 + i % 7);
    pc[at + 4] = (uint8_t)level;
    auto ff7 = [&](size_t off, size_t n, const char *s) {   // FF7 text: ASCII less 0x20, 0xFF ends
        size_t i = 0;
        for (; s[i] && i < n; i++) pc[at + off + i] = (uint8_t)(s[i] - 0x20);
        if (i < n) pc[at + off + i] = 0xFF;
    };
    ff7(0x08, 16, name);
    ff7(0x28, 32, place);
    const uint16_t c = PsxSaves::crc(pc.data(), at);
    pc[at] = (uint8_t)c;
    pc[at + 1] = (uint8_t)(c >> 8);
}
Bytes card(const char *name = "BASCUS-94163FF7-S01") {
    Bytes c(0x20000, 0);
    c[0] = 'M'; c[1] = 'C';
    c[0x80] = 0x51;
    for (size_t i = 0; name[i]; i++) c[0x80 + 0x0A + i] = (uint8_t)name[i];
    for (int i = 0; i < PsxSaves::SLOT; i++) c[0x2000 + 0x200 + i] = (uint8_t)(0x21 + i % 11);
    c[0x2000 + 0x200 + 0x10DA] = 0xFF;   // every option bit, so bit 2 must be cleared
    return c;
}
Bytes wrapped(const Bytes &c, size_t off) {
    Bytes d(off, 0);
    d.insert(d.end(), c.begin(), c.end());
    return d;
}

// ---- a stored zip, built by hand
uint32_t crc32_of(const Bytes &d) {
    static uint32_t t[256];
    if (!t[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
    uint32_t c = 0xFFFFFFFFu;
    for (uint8_t x : d) c = t[(c ^ x) & 0xFF] ^ (c >> 8);
    return ~c;
}
struct ZipFile { std::string name; Bytes data; };
Bytes make_zip(const std::vector<ZipFile> &files) {
    Bytes out, cen;
    auto w16 = [](Bytes &b, unsigned v) { b.push_back(v & 0xFF); b.push_back(v >> 8 & 0xFF); };
    auto w32 = [&](Bytes &b, uint32_t v) { w16(b, v & 0xFFFF); w16(b, v >> 16); };
    for (const ZipFile &f : files) {
        const uint32_t off = (uint32_t)out.size(), crc = crc32_of(f.data), n = (uint32_t)f.data.size();
        w32(out, 0x04034b50); w16(out, 20); w16(out, 0); w16(out, 0); w16(out, 0); w16(out, 0x21);
        w32(out, crc); w32(out, n); w32(out, n); w16(out, (unsigned)f.name.size()); w16(out, 0);
        out.insert(out.end(), f.name.begin(), f.name.end());
        out.insert(out.end(), f.data.begin(), f.data.end());
        w32(cen, 0x02014b50); w16(cen, 20); w16(cen, 20); w16(cen, 0); w16(cen, 0); w16(cen, 0); w16(cen, 0x21);
        w32(cen, crc); w32(cen, n); w32(cen, n); w16(cen, (unsigned)f.name.size()); w16(cen, 0); w16(cen, 0);
        w16(cen, 0); w16(cen, 0); w32(cen, 0); w32(cen, off);
        cen.insert(cen.end(), f.name.begin(), f.name.end());
    }
    const uint32_t cen_off = (uint32_t)out.size();
    out.insert(out.end(), cen.begin(), cen.end());
    w32(out, 0x06054b50); w16(out, 0); w16(out, 0); w16(out, (unsigned)files.size()); w16(out, (unsigned)files.size());
    w32(out, (uint32_t)cen.size()); w32(out, cen_off); w16(out, 0);
    return out;
}

}  // namespace

TEST(savestates_header_read) {
    ff7l_test::TempDir t;
    setenv("TZ", "UTC", 1);
    tzset();
    const Paths p{t.path()};
    SaveStates ss(p);
    Bytes h = state_header(3, 216, 3723, 1700000000, "Sector 7 Slums");
    put(ss.file(2), h);
    SaveSlot s = ss.read(2);
    CHECK(s.exists && s.readable);
    CHECK_EQ(s.number, 2);
    CHECK_EQ(s.location, "Sector 7 Slums");
    CHECK_EQ(s.play_time(), "1:02:03");
    CHECK_EQ(s.play_seconds, 3723LL);
    CHECK_EQ(s.size_bytes, (long long)h.size());
    CHECK_EQ(s.when, "2023-11-14 22:13");
    put(ss.file(3), state_header(2, 216, 1, 0, "x"));   // an older version: there, not readable
    s = ss.read(3);
    CHECK(s.exists && !s.readable);
    put(ss.file(4), Bytes(100, 'F'));                    // too short for a header
    s = ss.read(4);
    CHECK(s.exists && !s.readable);
    s = ss.read(5);
    CHECK(!s.exists && !s.readable);
    // a play time over 24 h and 59 min 59 s fields
    put(ss.file(6), state_header(3, 216, 360000 + 59 * 60 + 59, 0, ""));
    CHECK_EQ(ss.read(6).play_time(), "100:59:59");
    put(ss.file(7), state_header(3, 216, 0xFFFFFFFFu, 0, ""));   // u32, never negative
    CHECK_EQ(ss.read(7).play_seconds, 4294967295LL);
}

TEST(savestates_slot1_quick) {
    ff7l_test::TempDir t;
    const Paths p{t.path()};
    SaveStates ss(p);
    put(p.savestates() + "/quick.ff7s", state_header(3, 216, 60, 0, "Nibelheim"));
    SaveSlot s = ss.read(1);
    CHECK(s.exists && s.readable);
    CHECK_EQ(s.location, "Nibelheim");
    CHECK(!ss.read(2).exists);   // only slot 1 falls back
    put(ss.file(1), state_header(3, 216, 120, 0, "Midgar"));
    CHECK_EQ(ss.read(1).location, "Midgar");
    CHECK_EQ(ss.file(1), p.savestates() + "/slot01.ff7s");
    CHECK_EQ(ss.file(10), p.savestates() + "/slot10.ff7s");
}

TEST(savestates_current) {
    ff7l_test::TempDir t;
    const Paths p{t.path()};
    SaveStates ss(p);
    CHECK_EQ(ss.current(), 1);   // no file
    const std::string f = p.savestates() + "/current.txt";
    put(f, Bytes{'3', '\n'});
    CHECK_EQ(ss.current(), 3);
    put(f, Bytes{'x'});
    CHECK_EQ(ss.current(), 1);
    put(f, Bytes{'0'});
    CHECK_EQ(ss.current(), 1);
    put(f, Bytes{'1', '1'});
    CHECK_EQ(ss.current(), 1);
    put(f, Bytes{'1', '0'});
    CHECK_EQ(ss.current(), 10);
    std::string err;
    CHECK(ss.set_current(4, &err));
    CHECK_EQ(str(f), "4");
    CHECK_EQ(ss.current(), 4);
}

TEST(savestates_remove_bak) {
    ff7l_test::TempDir t;
    const Paths p{t.path()};
    SaveStates ss(p);
    for (int n : {1, 2}) {
        put(ss.file(n), state_header(3, 216, 1, 0, "a"));
        put(ss.file(n) + ".bak", Bytes{1});
    }
    put(p.savestates() + "/quick.ff7s", Bytes{2});
    CHECK(ss.remove(2));
    CHECK(!is_file(ss.file(2)) && !is_file(ss.file(2) + ".bak"));
    CHECK(is_file(ss.file(1)) && is_file(p.savestates() + "/quick.ff7s"));
    CHECK(ss.remove(1));
    CHECK(!is_file(ss.file(1)) && !is_file(ss.file(1) + ".bak") && !is_file(p.savestates() + "/quick.ff7s"));
    CHECK(ss.remove(5));   // nothing there: gone is gone
}

TEST(savefiles_describe) {
    ff7l_test::TempDir t;
    const std::string d = t.at("save");
    Bytes pc = pc_save();
    fill_slot(pc, 1, "CLOUD", 7, "Midgar");
    put(SaveFiles::file(d, 1), pc);
    CHECK_EQ(SaveFiles::file(d, 1), d + "/save00.ff7");
    CHECK_EQ(desc(d, 1), "1 save  \xC2\xB7  CLOUD Lv 7  \xC2\xB7  Midgar");
    fill_slot(pc, 5, "BARRET", 0, "");   // two saves; the first used one is described, level 0 hides "Lv"
    put(SaveFiles::file(d, 2), pc);
    CHECK_EQ(desc(d, 2), "2 saves  \xC2\xB7  CLOUD Lv 7  \xC2\xB7  Midgar");
    Bytes one = pc_save();
    fill_slot(one, 0, "Tifa", 0, "");
    put(SaveFiles::file(d, 3), one);
    CHECK_EQ(desc(d, 3), "1 save  \xC2\xB7  Tifa");
    put(SaveFiles::file(d, 4), pc_save());
    CHECK_EQ(desc(d, 4), "Empty");
    put(SaveFiles::file(d, 5), Bytes(12, 7));
    CHECK_EQ(desc(d, 5), "Not a FINAL FANTASY VII save file (12 bytes)");
    CHECK(!SaveFiles::describe(d, 6).has_value());
    // text(): 0xFF ends, non-printables dropped, trimmed
    const uint8_t b[] = {0x00, 0x23, 0x2C, 0xFF, 0x23};
    CHECK_EQ(SaveFiles::text(b, sizeof b, 0, 5), "CL");
    CHECK_EQ(SaveFiles::text(b, sizeof b, 3, 10), "");
    CHECK_EQ(SaveFiles::text(b, sizeof b, 1, 10), "CL");
}

TEST(savefiles_move_and_swap) {
    ff7l_test::TempDir t;
    const std::string d = t.at("save");
    put(SaveFiles::file(d, 1), Bytes{1});
    put(SaveFiles::file(d, 2), Bytes{2});
    std::string err;
    CHECK(SaveFiles::move(d, 1, 3, &err));   // 3 is free: a rename
    CHECK(!is_file(SaveFiles::file(d, 1)));
    CHECK_EQ(slurp(SaveFiles::file(d, 3)), Bytes{1});
    CHECK(SaveFiles::move(d, 3, 2, &err));   // both exist: a swap through swap.tmp
    CHECK_EQ(slurp(SaveFiles::file(d, 2)), Bytes{1});
    CHECK_EQ(slurp(SaveFiles::file(d, 3)), Bytes{2});
    CHECK(!is_file(d + "/swap.tmp"));
    CHECK(SaveFiles::move(d, 2, 2, &err));   // same number: nothing
    CHECK(!SaveFiles::move(d, 4, 5, &err));
    CHECK_EQ(err, "Save 4 does not exist");
    CHECK(!SaveFiles::move(d, 3, 11, &err));
    CHECK_EQ(err, "no Save 11");
    CHECK(!SaveFiles::move(d, 0, 1, &err));
    CHECK_EQ(err, "no Save 0");
    // both files count as changed now (Steam Cloud): from an old mtime (an hour ago) they advance
    const time_t old = time(nullptr) - 3600;
    const utimbuf ub{old, old};
    CHECK(utime(SaveFiles::file(d, 2).c_str(), &ub) == 0 && utime(SaveFiles::file(d, 3).c_str(), &ub) == 0);
    CHECK_EQ(mtime_ms(SaveFiles::file(d, 2)), (int64_t)old * 1000);
    CHECK(SaveFiles::move(d, 2, 3, &err));
    CHECK(mtime_ms(SaveFiles::file(d, 2)) > (int64_t)old * 1000 + 1800 * 1000);
    CHECK(mtime_ms(SaveFiles::file(d, 3)) > (int64_t)old * 1000 + 1800 * 1000);
}

TEST(savefiles_stale_swap_tmp_survives) {
    ff7l_test::TempDir t;
    const std::string d = t.at("save"), trash = t.at("save-trash");
    std::string err;
    // a crash left swap.tmp (the only copy of one save); a free file exists: it comes back as a save
    put(d + "/swap.tmp", Bytes{9});
    put(SaveFiles::file(d, 1), Bytes{1});
    put(SaveFiles::file(d, 2), Bytes{2});
    CHECK(SaveFiles::move(d, 1, 2, &err, trash));
    CHECK(!is_file(d + "/swap.tmp"));
    CHECK_EQ(slurp(SaveFiles::file(d, 1)), Bytes{2});
    CHECK_EQ(slurp(SaveFiles::file(d, 2)), Bytes{1});
    CHECK_EQ(slurp(SaveFiles::file(d, 3)), Bytes{9});   // the first free number
    // every number taken: it goes to the trash under its own name, and nothing it held is lost
    for (int n = 4; n <= 10; n++) put(SaveFiles::file(d, n), Bytes{(uint8_t)n});
    put(d + "/swap.tmp", Bytes{7});
    CHECK(SaveFiles::move(d, 1, 2, &err, trash));
    CHECK(!is_file(d + "/swap.tmp"));
    int found = 0;
    for (const std::string &n : list_dir(trash))
        if (n.rfind("swap-", 0) == 0 && slurp(trash + "/" + n) == Bytes{7}) found++;
    CHECK_EQ(found, 1);
    // a second orphan does not replace the first
    put(d + "/swap.tmp", Bytes{8});
    CHECK(SaveFiles::move(d, 2, 1, &err, trash));
    CHECK_EQ(list_dir(trash).size(), (size_t)2);
    // no free number and no trash: the move is refused and swap.tmp is untouched
    put(d + "/swap.tmp", Bytes{6});
    const Bytes before = slurp(SaveFiles::file(d, 1));
    CHECK(!SaveFiles::move(d, 1, 2, &err));
    CHECK(!err.empty());
    CHECK_EQ(slurp(d + "/swap.tmp"), Bytes{6});
    CHECK(slurp(SaveFiles::file(d, 1)) == before);
    // recover_swap alone (the list path)
    CHECK(SaveFiles::recover_swap(d, trash, &err));
    CHECK_EQ(list_dir(trash).size(), (size_t)3);
    CHECK(SaveFiles::recover_swap(d, trash, &err));   // nothing left: fine
}

// A rescue takes the number between the look and the rename: the next free one, not save-trash
TEST(savefiles_swap_tmp_beside_a_rescue) {
    ff7l_test::TempDir t;
    const std::string d = t.at("save"), trash = t.at("save-trash");
    std::string err;
    put(d + "/swap.tmp", Bytes{9});
    put(SaveFiles::file(d, 1), Bytes{1});
    g_rescued = SaveFiles::file(d, 2);
    CHECK(SaveFiles::recover_swap(d, trash, &err));
    CHECK_EQ(g_rescued, "");
    CHECK_EQ(str(SaveFiles::file(d, 2)), "rescued");
    CHECK_EQ(list_dir(d), (std::vector<std::string>{"save00.ff7", "save01.ff7", "save02.ff7"}));
    CHECK(list_dir(trash).empty());
    if (is_file(SaveFiles::file(d, 3))) CHECK_EQ(slurp(SaveFiles::file(d, 3)), Bytes{9});
    // another failure: save-trash, as before
    put(d + "/swap.tmp", Bytes{8});
    g_refused = SaveFiles::file(d, 4);
    CHECK(SaveFiles::recover_swap(d, trash, &err));
    g_refused.clear();
    CHECK(list_dir(trash).size() == 1 && !is_file(d + "/swap.tmp") && !is_file(SaveFiles::file(d, 4)));
}

TEST(savefiles_describe_wrong_size_not_read) {
    ff7l_test::TempDir t;
    const std::string d = t.at("save");
    put(SaveFiles::file(d, 1), Bytes(3 << 20, 5));
    CHECK_EQ(desc(d, 1), "Not a FINAL FANTASY VII save file (3145728 bytes)");
}

TEST(savefiles_delete_to_trash) {
    ff7l_test::TempDir t;
    const std::string d = t.at("save"), trash = t.at("save-trash");
    put(SaveFiles::file(d, 1), Bytes{1});
    put(trash + "/save00.ff7", Bytes{9});   // an older deleted copy
    std::string err;
    CHECK(SaveFiles::remove(d, 1, trash, &err));
    CHECK(!is_file(SaveFiles::file(d, 1)));
    CHECK_EQ(slurp(trash + "/save00.ff7"), Bytes{1});
    CHECK(SaveFiles::remove(d, 1, trash, &err));   // nothing there: a no-op
    CHECK_EQ(slurp(trash + "/save00.ff7"), Bytes{1});
    CHECK(!SaveFiles::remove(d, 11, trash, &err));
    CHECK_EQ(err, "no Save 11");
}

TEST(psx_crc_empty_slot) {
    Bytes pc = pc_save();
    CHECK_EQ((int)PsxSaves::crc(pc.data(), PsxSaves::PC_HEADER), 0x4D1D);
    pc[PsxSaves::PC_HEADER] = 0x1D;
    pc[PsxSaves::PC_HEADER + 1] = 0x4D;
    CHECK(!PsxSaves::slot_used(pc.data(), 0));
    pc[PsxSaves::PC_HEADER + 100] = 1;   // the checksum says empty, whatever the bytes
    CHECK(!PsxSaves::slot_used(pc.data(), 0));
    pc[PsxSaves::PC_HEADER] = 0;
    CHECK(PsxSaves::slot_used(pc.data(), 0));
    CHECK(!PsxSaves::slot_used(pc.data(), 1));
    CHECK_EQ(PsxSaves::PC_SIZE, 65109);
}

TEST(psx_import_card) {
    ff7l_test::TempDir t;
    const std::string d = t.at("save");
    PsxSaves::Result r = PsxSaves::import_any(card(), d);
    CHECK_EQ(r.saves, 1);
    CHECK_EQ(r.game_number, 1);
    const Bytes pc = slurp(d + "/save00.ff7");
    CHECK_EQ(pc.size(), (size_t)65109);
    CHECK(pc[0] == 0x71 && pc[1] == 0x73 && pc[2] == 0x27 && pc[3] == 0x06);
    CHECK_EQ((int)pc[5], 0x01);
    CHECK_EQ((int)pc[6], 0x00);
    CHECK_EQ((int)(pc[9 + 0x10DA] & 4), 0);
    CHECK_EQ((int)(pc[9 + 0x10DA] & 0xFB), 0xFB);   // the other bits stay
    const uint16_t c = PsxSaves::crc(pc.data(), 9);
    CHECK_EQ((int)(pc[9] | pc[10] << 8), (int)c);
    CHECK_EQ((int)pc[9 + 2], 0x21 + 2 % 11);        // slot data copied from block 1 + 0x200
    r = PsxSaves::import_any(card("BASCUS-94163FF7-S02"), d);   // the next free file; slot 2 of the PC file
    CHECK_EQ(r.game_number, 2);
    CHECK_EQ((int)slurp(d + "/save01.ff7")[5], 0x02);
}

TEST(psx_import_card_wrappers) {
    ff7l_test::TempDir t;
    const std::string d = t.at("save");
    int n = 0;
    for (size_t off : {(size_t)0x0F40, (size_t)0x80, (size_t)0x40}) {
        PsxSaves::Result r = PsxSaves::import_any(wrapped(card(), off), d);
        CHECK_EQ(r.saves, 1);
        CHECK_EQ(r.game_number, ++n);
    }
    // a wrapper whose card is cut short is no card
    Bytes cut = wrapped(card(), 0x80);
    cut.pop_back();
    bool threw = false;
    try { PsxSaves::import_any(cut, d); } catch (const ImportError &) { threw = true; }
    CHECK(threw);
}

TEST(psx_import_unknown_region_skipped) {
    ff7l_test::TempDir t;
    try {
        PsxSaves::import_any(card("BASCUS-12345FF7-S01"), t.at("save"));
        CHECK(false);
    } catch (const ImportError &e) {
        CHECK_EQ(std::string(e.what()), "there are no FINAL FANTASY VII saves on this memory card");
    }
    CHECK(!is_dir(t.at("save")) || list_dir(t.at("save")).empty());
}

TEST(psx_import_single_block) {
    ff7l_test::TempDir t;
    Bytes b(0x2000, 0);
    b[0] = 'S'; b[1] = 'C';
    for (int i = 0; i < PsxSaves::SLOT; i++) b[0x200 + i] = (uint8_t)(0x31 + i % 5);
    PsxSaves::Result r = PsxSaves::import_any(b, t.at("save"));
    CHECK_EQ(r.saves, 1);
    CHECK_EQ(r.game_number, 1);
    CHECK_EQ((int)slurp(t.at("save/save00.ff7"))[5], 0x01);
}

TEST(psx_import_errors) {
    ff7l_test::TempDir t;
    const std::string d = t.at("save");
    auto msg = [&](const Bytes &b) {
        try { PsxSaves::import_any(b, d); } catch (const ImportError &e) { return std::string(e.what()); }
        return std::string("(imported)");
    };
    Bytes junk(5000);
    for (size_t i = 0; i < junk.size(); i++) junk[i] = (uint8_t)(i * 2654435761u >> 13);
    CHECK_EQ(msg(junk), "this is not a FINAL FANTASY VII PC save (saveNN.ff7) or a PlayStation memory card");
    CHECK_EQ(msg(Bytes()), "this is not a FINAL FANTASY VII PC save (saveNN.ff7) or a PlayStation memory card");
    CHECK_EQ(msg(pc_save()), "this save file is empty");
    for (int i = 0; i < 10; i++) put(SaveFiles::file(d, i + 1), Bytes{1});
    Bytes pc = pc_save();
    fill_slot(pc, 0, "CLOUD", 1, "x");
    CHECK_EQ(msg(pc), "all 10 save files (Save 1-10) are in use; delete one first");
    CHECK_EQ(msg(card()), "all 10 save files (Save 1-10) are in use; delete one first");
}

TEST(psx_import_pc_copy) {
    ff7l_test::TempDir t;
    const std::string d = t.at("save");
    Bytes pc = pc_save();
    fill_slot(pc, 3, "CLOUD", 9, "Kalm");
    put(SaveFiles::file(d, 1), Bytes{1});   // Save 1 is taken: it goes to Save 2
    PsxSaves::Result r = PsxSaves::import_any(pc, d);
    CHECK_EQ(r.saves, 1);
    CHECK_EQ(r.game_number, 2);
    CHECK(slurp(d + "/save01.ff7") == pc);
}

TEST(psx_unzip_rules) {
    CHECK(PsxSaves::is_zip(Bytes{'P', 'K', 3, 4, 0}));
    CHECK(!PsxSaves::is_zip(Bytes{'P', 'K', 5, 6}));
    for (const char *e : {".ff7", ".mcd", ".mcr", ".srm", ".gme", ".vmp", ".mc", ".mcs", ".ps1", ".vgs", ".mem", ".psm", ".ddf"})
        CHECK(PsxSaves::save_name(std::string("Some Card") + e));
    CHECK(PsxSaves::save_name("SAVE.MCR"));
    CHECK(PsxSaves::save_name("bascus-94163ff7-s01"));
    CHECK(PsxSaves::save_name("BASCUS-94163FF7-S01.mcs"));
    CHECK(!PsxSaves::save_name("readme.txt"));
    CHECK(!PsxSaves::save_name("BASCUS-94163FF8-S01"));

    const Bytes small{1, 2, 3};
    Bytes big(PsxSaves::MAX_FILE + 1, 7);
    Bytes exact(PsxSaves::MAX_FILE, 8);
    Bytes z = make_zip({{"b.mcr", small}, {"__MACOSX/c.mcr", small}, {"dir/", {}}, {".hidden.mcr", small}, {"A.ff7", small},
                        {"x/y\\z.srm", small}, {"huge.mcd", big}, {"exact.gme", exact}});
    std::vector<PsxSaves::Entry> es = PsxSaves::unzip(z);
    std::vector<std::string> names;
    for (const auto &e : es) names.push_back(e.name);
    CHECK_EQ(names, (std::vector<std::string>{"A.ff7", "b.mcr", "exact.gme", "huge.mcd", "z.srm"}));   // sorted ignoring case
    CHECK(es[0].data && *es[0].data == small);
    CHECK(es[2].data && es[2].data->size() == (size_t)PsxSaves::MAX_FILE);
    CHECK(!es[3].data);   // over 1 MB: no data

    std::vector<ZipFile> many;
    for (int i = 0; i < 64; i++) many.push_back({"f" + std::to_string(i) + ".mcr", small});
    CHECK_EQ(PsxSaves::unzip(make_zip(many)).size(), (size_t)64);
    many.push_back({"f64.mcr", small});   // 65
    try {
        PsxSaves::unzip(make_zip(many));
        CHECK(false);
    } catch (const ImportError &e) {
        CHECK_EQ(std::string(e.what()), "this zip holds too many files (64 at most)");
    }
    many.insert(many.begin(), {"skipped/", {}});   // folders and dot files do not count toward 64
    many.pop_back();
    CHECK_EQ(PsxSaves::unzip(make_zip(many)).size(), (size_t)64);
    // a damaged zip, and a damaged entry
    try { PsxSaves::unzip(Bytes{'P', 'K', 3, 4, 1, 2, 3}); CHECK(false); } catch (const ImportError &) {}
    Bytes bad = make_zip({{"a.mcr", small}});
    bad[30 + 5] ^= 0xFF;   // the stored bytes: the CRC no longer matches
    try { PsxSaves::unzip(bad); CHECK(false); } catch (const ImportError &) {}
}

TEST(psx_import_file) {
    ff7l_test::TempDir t;
    const std::string d = t.at("save");
    Bytes pc = pc_save();
    fill_slot(pc, 0, "CLOUD", 3, "Kalm");
    // a plain card
    put(t.at("in/card.mcr"), card());
    std::vector<std::string> errs;
    auto rs = PsxSaves::import_file(t.at("in/card.mcr"), d, &errs);
    CHECK_EQ(rs.size(), (size_t)1);
    CHECK(errs.empty());
    CHECK_EQ(rs[0].game_number, 1);
    // a zip: an exported save, a card, a readme, an oversized card and an empty save
    Bytes big(PsxSaves::MAX_FILE + 1, 1);
    put(t.at("in/pack.zip"), make_zip({{"save00.ff7", pc}, {"readme.txt", Bytes{'h', 'i'}}, {"card.mcd", card()},
                                       {"big.mcr", big}, {"empty.ff7", pc_save()}}));
    errs.clear();
    rs = PsxSaves::import_file(t.at("in/pack.zip"), d, &errs);
    CHECK_EQ(rs.size(), (size_t)2);
    CHECK_EQ(errs, (std::vector<std::string>{"big.mcr: Not imported: too big to be a save", "empty.ff7: Not imported: this save file is empty"}));
    CHECK_EQ(rs[0].game_number, 2);   // card.mcd sorts before save00.ff7
    CHECK_EQ(rs[1].game_number, 3);
    // a zip with nothing in it for us, a missing file, an oversized plain file
    put(t.at("in/none.zip"), make_zip({{"readme.txt", Bytes{'h'}}}));
    errs.clear();
    CHECK(PsxSaves::import_file(t.at("in/none.zip"), d, &errs).empty());
    CHECK_EQ(errs, (std::vector<std::string>{"Not imported: there are no FINAL FANTASY VII saves in this zip"}));
    errs.clear();
    CHECK(PsxSaves::import_file(t.at("in/missing.mcr"), d, &errs).empty());
    CHECK_EQ(errs, (std::vector<std::string>{"Not imported: cannot open the file"}));
    put(t.at("in/huge.bin"), big);
    errs.clear();
    CHECK(PsxSaves::import_file(t.at("in/huge.bin"), d, &errs).empty());
    CHECK_EQ(errs, (std::vector<std::string>{"Not imported: this file is too big to be a save or a memory card"}));
    errs.clear();
    CHECK(PsxSaves::import_file(t.at("in/card.mcr"), d, nullptr).size() == 1);   // errors may be null
}

TEST(browse_listing) {
    ff7l_test::TempDir t;
    const std::string d = t.at("sd");
    for (const char *dir : {"zeta", "Alpha", "beta"}) make_dirs(d + "/" + dir);
    put(d + "/Zed.zip", Bytes{1, 2, 3});
    put(d + "/apple.MCR", Bytes{1});
    put(d + "/notes.txt", Bytes{1});
    put(d + "/BASCUS-94163FF7-S01", Bytes{1, 2});
    put(d + "/pic.png", Bytes{1});
    put(d + "/Bee.srm", Bytes{1});
    put(d + "/._card.mcr", Bytes{1});   // hidden: AppleDouble, .Trashes, .fseventsd
    put(d + "/.hidden.zip", Bytes{1});
    make_dirs(d + "/.Trashes");
    make_dirs(d + "/.fseventsd");
    CHECK(browse(d + "/").size() == browse(d).size());
    auto es = browse(d);
    std::vector<std::string> names;
    for (const auto &e : es) names.push_back(e.name + (e.dir ? "/" : ""));
    CHECK_EQ(names, (std::vector<std::string>{"Alpha/", "beta/", "zeta/", "apple.MCR", "BASCUS-94163FF7-S01", "Bee.srm", "Zed.zip"}));
    CHECK_EQ(es[3].size, 1LL);
    CHECK_EQ(es[6].size, 3LL);
    CHECK(browse(d + "/nope").empty());
}

TEST(savestates_location_invalid_utf8) {
    ff7l_test::TempDir t;
    const Paths p{t.path()};
    SaveStates ss(p);
    Bytes h = state_header(3, 216, 1, 0, "");
    const uint8_t loc[] = {'A', 0xFF, 'B', 0xC3, 0xA9, 'C', 0xE2, 0x82, 'D', 0xC0, 0x80, 'E', 0xED, 0xA0, 0x80, 'F', 0xF0, 0x9F, 0x98, 0};
    for (size_t i = 0; i < sizeof loc; i++) h[160 + i] = loc[i];
    put(ss.file(1), h);
    // U+FFFD (EF BF BD) per bad sequence: FF; the truncated E2 82; C0 and 80; ED A0 80 (a surrogate) as three; the cut F0 9F 98
    const std::string fffd = "\xEF\xBF\xBD";
    CHECK_EQ(ss.read(1).location, "A" + fffd + "B\xC3\xA9" "C" + fffd + "D" + fffd + fffd + "E" + fffd + fffd + fffd + "F" + fffd);
}

TEST(savestates_current_reads_8_bytes) {
    ff7l_test::TempDir t;
    const Paths p{t.path()};
    SaveStates ss(p);
    Bytes big(1 << 20, ' ');
    big[0] = '7';
    put(p.savestates() + "/current.txt", big);
    CHECK_EQ(ss.current(), 7);
    Bytes late(100, ' ');   // the digit is past the 8th byte: the Java never sees it
    late[50] = '5';
    put(p.savestates() + "/current.txt", late);
    CHECK_EQ(ss.current(), 1);
}

// Task 16: the SD browser's folder moves (browse() does no confinement: the UI's job). It starts at the root, and ".."
// never climbs above it, whatever path it is handed.
TEST(browse_confined_to_root) {
    const std::string r = "sdmc:/";
    CHECK(browse_is_root(r, "sdmc:/"));
    CHECK(browse_is_root(r, "sdmc:"));
    CHECK(!browse_is_root(r, "sdmc:/saves"));
    CHECK_EQ(browse_into(r, "sdmc:/", "saves"), std::string("sdmc:/saves"));
    CHECK_EQ(browse_into(r, "sdmc:/saves", "psx"), std::string("sdmc:/saves/psx"));
    CHECK_EQ(browse_into(r, "sdmc:/saves/", "psx"), std::string("sdmc:/saves/psx"));
    CHECK_EQ(browse_up(r, "sdmc:/saves/psx"), std::string("sdmc:/saves"));
    CHECK_EQ(browse_up(r, "sdmc:/saves"), std::string("sdmc:/"));
    CHECK_EQ(browse_up(r, "sdmc:/"), std::string("sdmc:/"));   // the top: ".." stays
    // a name that is not one folder does not move (and never climbs)
    CHECK_EQ(browse_into(r, "sdmc:/saves", ".."), std::string("sdmc:/saves"));
    CHECK_EQ(browse_into(r, "sdmc:/saves", "."), std::string("sdmc:/saves"));
    CHECK_EQ(browse_into(r, "sdmc:/saves", ""), std::string("sdmc:/saves"));
    CHECK_EQ(browse_into(r, "sdmc:/saves", "a/b"), std::string("sdmc:/saves"));
    // a folder outside the root, or one with "..", "." or an empty step in it, is the root
    CHECK_EQ(browse_up(r, "romfs:/x"), std::string("sdmc:/"));
    CHECK_EQ(browse_into(r, "sdmc:/a/../..", "b"), std::string("sdmc:/b"));
    CHECK_EQ(browse_up(r, "sdmc:/a//b"), std::string("sdmc:/"));
    CHECK(browse_is_root(r, "sdmc:/a/./b"));
    CHECK(browse_is_root(r, "sdmcx:/a"));
    // a root with no trailing '/' (the Mac's temp folder in a test) works the same
    ff7l_test::TempDir t;
    const std::string root = t.at("sd");
    make_dirs(root + "/in");
    CHECK_EQ(browse_into(root, root, "in"), root + "/in");
    CHECK_EQ(browse_up(root, root + "/in"), root + "/");
    CHECK(browse_is_root(root, root + "/"));
    CHECK_EQ(browse_up(root, t.at("")), root + "/");   // the root's own parent is out of bounds
}

// Task 16: LauncherActivity.importOne's line (:3133-3135), a zip entry's prefixed with its name (importPsx, :3117)
TEST(psx_import_line) {
    PsxSaves::Result one{1, 2, ""};
    CHECK_EQ(PsxSaves::import_line(one), std::string("1 save imported into Save 2. In game: Continue, then pick Save 2."));
    PsxSaves::Result many{3, 10, "save00.ff7"};
    CHECK_EQ(PsxSaves::import_line(many),
             std::string("save00.ff7: 3 saves imported into Save 10. In game: Continue, then pick Save 10."));
    // import_file names a zip's entries
    ff7l_test::TempDir t;
    Bytes pc = pc_save();
    fill_slot(pc, 0, "CLOUD", 3, "Kalm");
    put(t.at("in/pack.zip"), make_zip({{"save00.ff7", pc}}));
    put(t.at("in/save01.ff7"), pc);
    auto rs = PsxSaves::import_file(t.at("in/pack.zip"), t.at("save"), nullptr);
    CHECK_EQ(rs.size(), (size_t)1);
    CHECK_EQ(rs[0].name, std::string("save00.ff7"));
    rs = PsxSaves::import_file(t.at("in/save01.ff7"), t.at("save"), nullptr);
    CHECK_EQ(rs.size(), (size_t)1);
    CHECK_EQ(rs[0].name, std::string(""));   // a plain file: no prefix
}

// U6 (Task 16 Minor 7, final review M5): the Save states page's in-game help names the Switch's Minus (−), not Android's
// Select. The page shows SaveStates::IN_GAME_HELP.
TEST(test_saves_help_names_minus_not_select) {
    const std::string help = SaveStates::IN_GAME_HELP;
    CHECK_EQ(help, std::string("In game: \xE2\x88\x92+L saves to the current slot, \xE2\x88\x92+R loads it, \xE2\x88\x92+Left / "
                               "Right picks another slot. \"Play from here\" starts the game at that moment."));
    CHECK(help.find("Select") == std::string::npos);
    CHECK(help.find("L1") == std::string::npos);
}

// "Clear the mod cache", an update or a removal can bring progress back while the player imports: it was moved, so what is at
// the number then is the only copy
TEST(psx_import_beside_a_rescue) {
    ff7l_test::TempDir t;
    const std::string d = t.at("save");
    using Names = std::vector<std::string>;
    Bytes pc = pc_save();
    fill_slot(pc, 0, "CLOUD", 7, "Midgar");
    put(t.at("in/save00.ff7"), pc);
    auto import = [&](std::vector<std::string> *errs) { return PsxSaves::import_file(t.at("in/save00.ff7"), d, errs); };
    std::vector<std::string> errs;
    put(SaveFiles::file(d, 1), Bytes{1});
    // what a cut left is no save, in no list, and in no import's way
    put(d + "/import.tmp", Bytes{5});
    put(d + "/import.tmp.part", Bytes{5});
    CHECK(!SaveFiles::describe(d, 2).has_value());
    g_rescued = SaveFiles::file(d, 2);
    auto rs = import(&errs);
    CHECK_EQ(g_rescued, "");
    CHECK_EQ(str(SaveFiles::file(d, 2)), "rescued");
    CHECK(rs.size() == 1 && rs[0].game_number == 3 && errs.empty());
    CHECK_EQ(list_dir(d), (Names{"save00.ff7", "save01.ff7", "save02.ff7"}));
    if (is_file(SaveFiles::file(d, 3))) CHECK(slurp(SaveFiles::file(d, 3)) == pc);
    // the last free number is taken: as with none free
    for (int n = 3; n < 10; n++) put(SaveFiles::file(d, n), Bytes{(uint8_t)n});
    g_rescued = SaveFiles::file(d, 10);
    CHECK(import(&errs).empty());
    CHECK_EQ(str(SaveFiles::file(d, 10)), "rescued");
    CHECK_EQ(errs, Names{"Not imported: all 10 save files (Save 1-10) are in use; delete one first"});
    CHECK(!is_file(d + "/import.tmp") && list_dir(d).size() == 10);
    // none free from the start, with a cut one's rest there
    put(d + "/import.tmp", Bytes{5});
    CHECK(import(&errs).empty());
    CHECK(errs.size() == 2 && errs[1] == errs[0] && list_dir(d).size() == 10);
    // the rename fails, and nothing is there: said, and no other number is tried
    ::unlink(SaveFiles::file(d, 4).c_str());
    ::unlink(SaveFiles::file(d, 6).c_str());
    errs.clear();
    g_refused = SaveFiles::file(d, 4);
    CHECK(import(&errs).empty());
    g_refused.clear();
    CHECK(errs.size() == 1 && errs[0].find("Not imported: cannot write " + SaveFiles::file(d, 4)) == 0);
    CHECK_EQ(list_dir(d).size(), (size_t)8);
}
