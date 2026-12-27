// test_hext_guest.cpp - the mods' hext patches against guest memory in base memory (the guest
// window): src/host/ff7_hext.cpp + src/mods/hext.cpp with guest_mem, the rest of the engine
// stubbed. A write into heap memory that is not committed must be refused with an error row in
// mods/hext_status.txt ("write outside game memory"), not fault; one into committed heap, or a
// VirtualAlloc reservation, is applied. Built and run by tools/test_mods.sh (base memory only).
// usage: test_hext_guest <empty scratch dir>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>
#include <chrono>
#include <thread>
#include <sys/stat.h>
#include <unistd.h>
#include "guest_mem.h"
#include "mods.h"

static int g_fail, g_pass;
#define CHECK(cond) do { if (cond) g_pass++; else { g_fail++; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

constexpr uint32_t ARENA_LO = 0x33000000u, ARENA_HI = 0x5B000000u, VM_LO = 0x5B000000u, VM_HI = 0x6B000000u;
constexpr uint32_t COMMITTED = 0x00100000u;            // the heap's high-water mark in this test
constexpr uint32_t REGION = VM_LO, REGION_SIZE = 0x10000u;

// ---- the engine around ff7_hext.cpp, stubbed ----
extern "C" {
void guest_alloc_arena(uint32_t *lo, uint32_t *hi) { *lo = ARENA_LO; *hi = ARENA_HI; }
void ff7_virtual_range(uint32_t *lo, uint32_t *hi) { *lo = VM_LO; *hi = VM_HI; }
int ff7_virtual_regions(uint32_t *pairs, int max) { if (max > 0) { pairs[0] = REGION; pairs[1] = REGION_SIZE; } return 1; }
typedef struct { uint32_t start, end; const char *bytes, *mask; } ff7_code_variant_t;
typedef struct { uint32_t fn, start, end; } ff7_fn_extent_t;
extern const ff7_code_variant_t ff7_code_variants[1] = {};   // extern: a namespace const is internal
extern const uint32_t ff7_code_variant_count = 0;
// code held by many functions (inlined copies, a shared jump table), by start, as tools/gen_extents.py writes it: made in main
ff7_fn_extent_t ff7_fn_extents[1024];
uint32_t ff7_fn_extent_count = 0;
static std::set<uint32_t> g_marked;                    // functions switched to the interpreter
static size_t g_mark_room = 100000;                    // how many the interpreter's table still takes
int ff7_interp_mark(uint32_t va) {
    if (g_marked.count(va)) return 0;
    if (!g_mark_room) return -3;
    g_mark_room--;
    g_marked.insert(va);
    return 0;
}
uint32_t ff7_interp_function_of(uint32_t) { return 0; }
const char *ff7_mods_redirect(const char *, char *, unsigned) { return nullptr; }   // ff7_paths.c (linked for ff7_paths_parent)
const char *ff7_mods_redirect_write(const char *, char *, unsigned) { return nullptr; }
int ff7_mods_source(const char *, char *, unsigned) { return 0; }                  // ff7_paths.c (ff7_paths_source)
unsigned long long ff7_mods_served_hash(void) { return 0; }                        // ff7_paths.c (the open watch)
void mach_enter(void) {}
void mach_leave(void) {}
void ff7_hext_apply_mods(void);
void ff7_hext_frame(void);
}

struct Hext { const char *mod, *file, *text; };
static std::vector<Hext> g_files;
extern "C" void ff7_mods_hext(ff7_mods_hext_cb cb, void *ctx) {
    for (const Hext &h : g_files) cb(h.mod, h.file, h.text, (unsigned)std::strlen(h.text), ctx);
}

static std::string slurp(const std::string &p) {
    std::string s;
    if (FILE *f = std::fopen(p.c_str(), "rb")) { char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f))) s.append(b, n); std::fclose(f); }
    return s;
}
static std::string row_of(const std::string &status, const char *file) {   // "mod\tfile\tstate\t..."
    size_t at = status.find(std::string("\t") + file + "\t");
    if (at == std::string::npos) return "";
    size_t a = status.rfind('\n', at), b = status.find('\n', at);
    return status.substr(a == std::string::npos ? 0 : a + 1, b == std::string::npos ? std::string::npos : b - (a == std::string::npos ? 0 : a + 1));
}

// n functions from 0x500000 + group on hold the 16 bytes at va
static void owners(uint32_t va, uint32_t group, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) ff7_fn_extents[ff7_fn_extent_count++] = { 0x500000u + group + i, va, va + 16 };
}
static size_t marked(uint32_t group) {
    size_t n = 0;
    for (uint32_t f : g_marked) n += f - (0x500000u + group) < 0x1000u;
    return n;
}
static int count_of(const std::string &s, const std::string &what) {
    int n = 0;
    for (size_t at = 0; (at = s.find(what, at)) != std::string::npos; at += what.size()) n++;
    return n;
}

int main(int argc, char **argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s <scratch dir>\n", argv[0]); return 64; }
    const std::string dir = argv[1];
    const std::string logp = std::string(realpath(dir.c_str(), nullptr)) + "/hext.log";   // dir may be relative: the cwd moves below
    mkdir((dir + "/game").c_str(), 0775);
    mkdir((dir + "/mods").c_str(), 0775);
    if (chdir((dir + "/game").c_str()) != 0) { std::perror("chdir"); return 66; }

    if (guest_mem_init(GUEST_WINDOW_SIZE, 0) != 0) { std::printf("FAIL guest_mem_init\n"); return 1; }
    CHECK(guest_mem_commit(ARENA_LO, ARENA_LO + COMMITTED) == 0);     // the heap so far
    CHECK(guest_mem_commit(REGION, REGION + REGION_SIZE) == 0);       // one VirtualAlloc reservation
    CHECK(!guest_mem_committed(ARENA_LO + COMMITTED, ARENA_LO + COMMITTED + 4));

    g_files = {
        { "Test", "heap_ok.hext",       "t\n33000010 = AA BB CC DD\n" },
        { "Test", "heap_uncommitted.hext", "t\n33800000 = 11 22\n" },
        { "Test", "vm_ok.hext",         "t\n5B000020 = 5A\n" },
        { "Test", "vm_unreserved.hext", "t\n5B100000 = 5A\n" },
        { "Test", "ptr_uncommitted.hext", "t\n33800000^+4 = 01\n" },
        { "Test", "unparsable.hext",    "t\n33000020 = GG\n33000021 = 01\n" },          // stops at the bad line
        { "Test", "late.hext",          "t\nDelay=50\n33000030 = F9\n" },               // applied by the delayed worker
        // a UI mod's letter widths (0x99DDA8 + 0x4D, "m"): the built-in width fix (ff7_font_width.h) steps aside
        { "Test", "ui_widths.hext",     "t\nDelay=50\n99DDF5 = 09\n" },
        // upstream 2.0.40 (#134): two section flags of the exe's header (unmapped here) after "+400000", then the file's own
        // writes: skipped and counted, and everything after them applies
        { "Test", "header.hext",        "t\n+400000\n21C = 20 00 00 E0\n244 = 40 00 00 C0\n59D010 = A1 A2\n59D014 = A3\n" },
        // a write from the header page into the image: the image's part is written, and the file goes on
        { "Test", "header_end.hext",    "t\n400FFE = 11 22 33 44\n99D018 = A4\n" },
        { "Test", "below_header.hext",  "t\n3FFFFE = 11 22 33 44\n99D01C = A5\n" },     // no part of the exe: an error, as before
        { "Test", "header_late.hext",   "t\nDelay=50\n40021C = 20 00 00 E0\n99D020 = A6\n" },
    };
    CHECK(guest_mem_commit(0x00401000u, 0x00402000u) == 0);           // the start of .text
    owners(0x401100u, 0x0000u, 148);                                  // the most one function's bytes have in the lift
    owners(0x401200u, 0x1000u, 256);
    ff7_fn_extents[ff7_fn_extent_count++] = { 0x501000u, 0x401208u, 0x401210u };   // one of the 256 again: nothing is dropped
    owners(0x401300u, 0x2000u, 258);
    owners(0x401400u, 0x3000u, 148);
    g_files.push_back({ "Test", "owners148.hext", "t\n401104 = 01 02 03 04\n" });
    g_files.push_back({ "Test", "owners256.hext", "t\n401208 = 01 02 03 04\n" });
    g_files.push_back({ "Test", "owners258.hext", "t\n401304 = 01 02 03 04\n" });
    // the width table as the game has filled it: m w M W are the stock 8 (the built-in fix would set them to 10)
    CHECK(guest_mem_commit(0x0099D000u, 0x0099E000u) == 0);
    for (uint32_t c : { 0x4Du, 0x57u, 0x2Du, 0x37u }) *G2HT(uint8_t, 0x99DDA8u + c) = 8;
    // the log: the delayed worker's line is checked below (mods_delayed_logged)
    std::fflush(stderr);
    CHECK(std::freopen(logp.c_str(), "w", stderr) != nullptr);
    std::setvbuf(stderr, nullptr, _IONBF, 0);   // freopen to a file makes it buffered
    ff7_hext_apply_mods();

    const std::string status = slurp(dir + "/mods/hext_status.txt");
    std::printf("%s", status.c_str());
    CHECK(row_of(status, "heap_ok.hext").find("\tapplied\t1\t") != std::string::npos);
    CHECK(*G2HT(uint32_t, ARENA_LO + 0x10) == 0xDDCCBBAAu);
    CHECK(row_of(status, "heap_uncommitted.hext").find("\terror\t0\t") != std::string::npos);
    CHECK(row_of(status, "vm_ok.hext").find("\tapplied\t1\t") != std::string::npos);
    CHECK(*G2HT(uint8_t, REGION + 0x20) == 0x5A);
    CHECK(row_of(status, "vm_unreserved.hext").find("\terror\t0\t") != std::string::npos);
    CHECK(row_of(status, "ptr_uncommitted.hext").find("\terror\t0\t") != std::string::npos);

    CHECK(row_of(status, "unparsable.hext").find("\terror\t") != std::string::npos);   // one bad line: logged, the others load
    CHECK(*G2HT(uint8_t, ARENA_LO + 0x21) == 0);
    // the header writes (#134): state, data writes, code lifted, interpreted, without effect
    CHECK(row_of(status, "header.hext").find("\tapplied\t2\t0\t0\t0") != std::string::npos);
    CHECK(*G2HT(uint8_t, 0x99D010u) == 0xA1 && *G2HT(uint8_t, 0x99D011u) == 0xA2 && *G2HT(uint8_t, 0x99D014u) == 0xA3);
    CHECK(slurp(logp).find("[hext] Test header.hext: 2 write(s) to the exe header skipped") != std::string::npos);
    CHECK(row_of(status, "header_end.hext").find("\tapplied\t1\t0\t0\t1") != std::string::npos);
    CHECK(*G2HT(uint8_t, 0x401000u) == 0x33 && *G2HT(uint8_t, 0x401001u) == 0x44 && *G2HT(uint8_t, 0x401002u) == 0);
    CHECK(*G2HT(uint8_t, 0x99D018u) == 0xA4);
    CHECK(slurp(logp).find("[hext] Test header_end.hext: write 0x00400FFE (4 bytes): its first 2 are the exe header's, skipped (no effect once the game runs); the other 2 are written at 0x00401000\n") != std::string::npos);
    CHECK(slurp(logp).find("header_end.hext: 1 write(s) to the exe header skipped") == std::string::npos);   // not all of it was
    CHECK(slurp(logp).find("header_end.hext: code write 0x00401000 (2 bytes)") != std::string::npos);
    // every function that holds the written bytes runs interpreted, not the first 64 of them
    CHECK(marked(0x0000u) == 148);
    CHECK(marked(0x1000u) == 256);
    CHECK(marked(0x2000u) == 256);
    CHECK(row_of(status, "owners148.hext").find("\tapplied\t0\t0\t1\t0") != std::string::npos);
    // two were dropped: one line for that write, none for the others
    CHECK(count_of(slurp(logp), "functions may be missing") == 1);
    CHECK(slurp(logp).find("[code] write 0x00401304 (4 bytes): more than 256 functions hold these bytes, functions may be missing") != std::string::npos);
    CHECK(slurp(logp).find("table is full") == std::string::npos);
    CHECK(row_of(status, "below_header.hext").find("\terror\t0\t") != std::string::npos);
    CHECK(*G2HT(uint8_t, 0x99D01Cu) == 0);
    CHECK(row_of(status, "late.hext").find("\tdelayed\t") != std::string::npos);
    CHECK(*G2HT(uint8_t, ARENA_LO + 0x30) == 0);                       // not yet: the delay is 50 ms
    // M3-R27: the delay (50 ms) ends before the first ff7_hext_frame: the file waits in the queue, the worker never
    // takes the machine lock, and the first frame applies it (the row turns "applied")
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    CHECK(*G2HT(uint8_t, ARENA_LO + 0x30) == 0);
    CHECK(row_of(slurp(dir + "/mods/hext_status.txt"), "late.hext").find("\tdelayed\t") != std::string::npos);
    ff7_hext_frame();                                   // the first frame
    CHECK(*G2HT(uint8_t, ARENA_LO + 0x30) == 0xF9);
    CHECK(row_of(slurp(dir + "/mods/hext_status.txt"), "late.hext").find("\tapplied\t") != std::string::npos);
    CHECK(*G2HT(uint8_t, 0x99D020u) == 0xA6);
    CHECK(slurp(logp).find("[hext] Test header_late.hext: 1 write(s) to the exe header skipped") != std::string::npos);
    // the first frame decided: a mod writes the width table, so the built-in fix stepped aside (m is the mod's 9; w M W stay 8)
    CHECK(*G2HT(uint8_t, 0x99DDA8u + 0x4D) == 9 && *G2HT(uint8_t, 0x99DDA8u + 0x57) == 8 && *G2HT(uint8_t, 0x99DDA8u + 0x2D) == 8);
    CHECK(slurp(logp).find("[font] letter widths m w M W left at the mods' values: 1 hext write(s) into the width table 0x99DDA8 (first: Test ui_widths.hext)") != std::string::npos);
    CHECK(slurp(logp).find("8 -> 10") == std::string::npos);
    const std::string log = slurp(logp);
    CHECK(log.find("[hext] delayed 1 write(s) after 50 ms") != std::string::npos);
    CHECK(log.find("queued for the game thread's first frame") != std::string::npos);
    CHECK(log.find("stopped at") != std::string::npos);                // the unparsable line was said
    // with a frame hook ticking (the engine's step_code), the game thread applies the delayed file at its next frame
    g_files = { { "Test", "late_frame.hext", "t\nDelay=50\n33000040 = F9\n" } };
    ff7_hext_apply_mods();
    CHECK(*G2HT(uint8_t, ARENA_LO + 0x40) == 0);
    for (int i = 0; i < 200 && *G2HT(uint8_t, ARENA_LO + 0x40) != 0xF9; i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        ff7_hext_frame();
    }
    CHECK(*G2HT(uint8_t, ARENA_LO + 0x40) == 0xF9);
    CHECK(slurp(logp).find("[hext] delayed Test late_frame.hext: 1 writes") != std::string::npos);
    // the interpreter's table fills in the middle of a write's functions: said, not left out
    g_mark_room = 10;
    g_files = { { "Test", "table_full.hext", "t\n401404 = 01\n" } };
    ff7_hext_apply_mods();
    CHECK(marked(0x3000u) == 10);
    CHECK(slurp(logp).find("table_full.hext: code write 0x00401404 (1 bytes): 138 function(s) keep the unpatched code, the interpreter's table is full") != std::string::npos);
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
