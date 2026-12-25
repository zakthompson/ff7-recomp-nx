// ff7_hext.cpp - 7th Heaven hext patches from the enabled mods, applied to guest memory at
// boot (after the exe is mapped, before FFNx attaches: on Windows 7th Heaven patches the
// process before the driver loads). Delayed files wait out their delay on a thread of their own, as
// 7th Heaven does; where the engine has a frame loop (FF7_WITH_FFNX) the game thread applies them at
// its next frame (ff7_hext_frame), otherwise the waiting thread applies them under the machine lock.
// Files whose delays end together apply in no fixed order (as in 7th Heaven: each waits on its own thread).
//
// Writes into data take effect as on Windows. Writes into .text take effect where the lift
// has the patched code (a code variant from a hext manifest, tools/hext_manifest.sh); each
// code write is checked against the lift's variant table (recomp_variants.c, emitted by
// run_lift.py), and the function holding a write with no lifted counterpart is switched to
// the x86 interpreter (src/interp), which runs the bytes in memory -- the patch included.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <unistd.h>
#include <string>
#include <thread>
#include <vector>
#include "ff7_font_width.h"
#include "ff7_fclose.h"
#include "ff7_paths.h"
#include "ff7_rename.h"
#include "guest_alloc.h"
#include "guest_mem.h"
#include "hext.hpp"
#include "mods.h"
#include "x86_interp.h"

extern "C" void mach_enter(void);   // pcrecomp runtime (win32hle/host_lite.c): the machine lock
extern "C" void mach_leave(void);

extern "C" {
void ff7_virtual_range(uint32_t *lo, uint32_t *hi);   // src/hle/ff7_virtual.c
int ff7_virtual_regions(uint32_t *pairs, int max);
typedef struct { uint32_t start, end; const char *bytes, *mask; } ff7_code_variant_t;
// generated/recomp/recomp_variants.c (run_lift.py). A strong reference on purpose: the lift
// sits in a static library, whose members a weak reference never pulls in.
extern const ff7_code_variant_t ff7_code_variants[];
extern const uint32_t ff7_code_variant_count;
// generated/recomp/recomp_extents.c (tools/gen_extents.py): the guest ranges each lifted
// function's body covers, by start.
typedef struct { uint32_t fn, start, end; } ff7_fn_extent_t;
extern const ff7_fn_extent_t ff7_fn_extents[];
extern const uint32_t ff7_fn_extent_count;

// Every lifted function whose body holds guest bytes in [va, va+n): a block reached by
// falling into another function's entry is lifted inline in each function that reaches it
// (sub_00631945 runs its own copy of sub_00631AA7's code), so a patch there must switch all
// of them to the interpreter. Falls back to the nearest entry below va. Returns the count in
// out; functions left out for want of room are said in one line.
int ff7_functions_covering(uint32_t va, uint32_t n, uint32_t *out, int max) {
    int k = 0;
    bool dropped = false;
    uint32_t lo = 0, hi = ff7_fn_extent_count;
    while (lo < hi) {                       // first range starting at or after va + n
        uint32_t mid = lo + (hi - lo) / 2;
        if (ff7_fn_extents[mid].start < va + n) lo = mid + 1; else hi = mid;
    }
    for (uint32_t i = 0; i < lo && !dropped; i++) {
        const ff7_fn_extent_t &e = ff7_fn_extents[i];
        if (e.end <= va || !e.fn) continue;
        bool dup = false;
        for (int j = 0; j < k; j++) dup |= out[j] == e.fn;
        if (dup) continue;
        if (k < max) out[k++] = e.fn; else dropped = true;
    }
    if (dropped)
        std::fprintf(stderr, "[code] write 0x%08X (%u bytes): more than %d functions hold these bytes, functions may be missing: those keep the unpatched code\n", va, n, max);
    if (k == 0 && max > 0) {
        uint32_t fn = ff7_interp_function_of(va);
        if (fn) out[k++] = fn;
    }
    return k;
}
}

namespace {

constexpr uint32_t IMAGE_LO = 0x00401000u, IMAGE_HI = 0x00F6F000u;   // ff7_en sections
constexpr uint32_t TEXT_LO = 0x00401000u, TEXT_HI = 0x007B6000u;
constexpr uint32_t HEADER_LO = 0x00400000u;                            // its PE header page, not mapped
[[maybe_unused]] constexpr uint32_t STATIC_LO = 0x6B000000u, STATIC_HI = 0x6B010000u;   // FFNx's guest static block

bool readable(uint32_t va, uint32_t n) {
    uint64_t e = (uint64_t)va + n;
    uint32_t lo, hi;
    guest_alloc_arena(&lo, &hi);   // the heap and VirtualAlloc ranges (ff7_boot.c may move them)
    uint32_t vlo, vhi;
    ff7_virtual_range(&vlo, &vhi);
#ifdef RECOMP_FLAT_MEMORY
    return (va >= IMAGE_LO && e <= IMAGE_HI) || (va >= lo && e <= hi) || (va >= vlo && e <= vhi) ||
           (va >= STATIC_LO && e <= STATIC_HI);
#else
    // Base memory: those ranges are reserved in the guest window but only partly committed (the
    // heap up to its high-water mark, VirtualAlloc per reservation): a bad address is refused
    // here like one outside them, not a fault.
    bool in = (va >= IMAGE_LO && e <= IMAGE_HI) || (va >= lo && e <= hi);
    if (!in && va >= vlo && e <= vhi) {           // inside one VirtualAlloc reservation
        uint32_t pairs[2 * 1024];             // on the stack (this runs on the game thread or, without a frame hook, on a delayed file's thread; pairs[] is 8 KB)
        const int nr = ff7_virtual_regions(pairs, 1024);
        for (int i = 0; i < nr && i < 1024 && !in; i++)
            in = va >= pairs[2 * i] && e <= (uint64_t)pairs[2 * i] + pairs[2 * i + 1];
    }
#ifdef FF7_WITH_FFNX
    in = in || (va >= STATIC_LO && e <= STATIC_HI);   // FFNx's block: only where FFNx made it
#endif
    return in && guest_mem_committed(va, (uint32_t)e);
#endif
}

uint32_t read32(uint32_t va) {
    if (!readable(va, 4)) throw std::runtime_error("pointer read outside game memory");
    uint32_t v;
    std::memcpy(&v, G2H(va), 4);
    return v;
}

// Is the patched code at [va, va+n) (now in memory) something the lift can run?
const char *code_status(uint32_t va, const std::vector<uint8_t> &before, uint32_t n) {
    if (std::memcmp(before.data(), G2H(va), n) == 0) return nullptr;   // unchanged
    bool covered = false;
    for (uint32_t i = 0; i < ff7_code_variant_count; i++) {
        const ff7_code_variant_t &v = ff7_code_variants[i];
        if (v.end <= va || v.start >= va + n) continue;
        covered = true;
        const uint8_t *m = static_cast<const uint8_t *>(G2H(v.start));
        bool match = true;
        for (uint32_t k = 0; k < v.end - v.start && match; k++)
            match = !(uint8_t)v.mask[k] || m[k] == (uint8_t)v.bytes[k];
        if (match) return nullptr;
    }
    return covered ? "patched code differs from every lifted variant" : "patched code not lifted";
}

struct Ctx { int files = 0, writes = 0, data_writes = 0, code_ok = 0, code_bad = 0, errors = 0, delayed = 0, interpreted = 0, header_writes = 0; };
// M3-R27: the frame hook is a compile-time property. Builds that link the FFNx frame loop call
// ff7_hext_frame once per game frame (patch_recomp.cpp step_code); a delayed file's thread then only
// queues it once its wait is over, never touching the machine lock (the game thread holds it nearly
// always: a worker waiting for it starved for a whole run on the Mac), and a file whose delay ends
// before the first frame waits in the queue for it. Builds with no frame loop apply on the thread.
#ifdef FF7_WITH_FFNX
#define FF7_HEXT_FRAME_HOOK 1
#endif
struct Late { std::string mod, file, text; int ms; };
std::mutex g_late_lock;
std::vector<Late> g_late;              // delays that have passed, waiting for the game thread's next frame
void log_late(const std::string &mod, const std::string &file, int ms, const Ctx &d) {
    std::fprintf(stderr, "[hext] delayed %d write(s) after %d ms\n", d.writes, ms);
    std::fprintf(stderr, "[hext] delayed %s %s: %d writes (code: %d lifted, %d interpreted, %d without effect)\n",
                 mod.c_str(), file.c_str(), d.writes, d.code_ok, d.interpreted, d.code_bad);
}


// Every function holding [va, va+n) runs interpreted from now on (ff7_functions_covering).
void interpret_at(const std::string &mod, const std::string &file, uint32_t va, uint32_t n, const char *why, Ctx &c) {
    uint32_t fns[FF7_COVERING_MAX];
    const int nf = ff7_functions_covering(va, n, fns, FF7_COVERING_MAX);
    int rc = -1, marked = 0, full = 0;
    std::string list;
    for (int i = 0; i < nf; i++) {
        const int r = ff7_interp_mark(fns[i]);
        full += r == -3;
        if (r == 0) {
            marked++;
            char b[16];
            std::snprintf(b, sizeof b, "%s0x%08X", list.empty() ? "" : ", ", fns[i]);
            list += b;
        } else if (rc != -3) {
            rc = r;                         // the reason when none can be marked
        }
    }
    if (marked) {
        c.interpreted++;
        std::fprintf(stderr, "[hext] %s %s: code write 0x%08X (%u bytes), %s: %s %s interpreted\n",
                     mod.c_str(), file.c_str(), va, n, why, marked == 1 ? "function" : "functions", list.c_str());
        if (full)
            std::fprintf(stderr, "[hext] %s %s: code write 0x%08X (%u bytes): %d function(s) keep the unpatched code, the interpreter's table is full\n",
                         mod.c_str(), file.c_str(), va, n, full);
        return;
    }
    c.code_bad++;
    std::fprintf(stderr, "[hext] %s %s: code write 0x%08X (%u bytes), %s: %s -- the patch has no effect\n",
                 mod.c_str(), file.c_str(), va, n, why,
                 rc == -2 ? "its function is replaced by FFNx (as on Windows, the replacement runs)"
                          : rc == -3 ? "interpreter table full" : "not inside a lifted function");
}

// ---- the built-in letter-width fix (ff7_font_width.h): m w M W 8 -> 10 once the game has filled its width table.
// Not in the Android app (it keeps upstream behaviour: built with FF7_COMPANION ON, which defines __ANDROID__ there).
// Decided once, at the first frame, after every enabled mod's hext was scanned for writes into the table.
#ifndef __ANDROID__
#define FF7_FONT_WIDTH_BUILTIN 1
#endif
#ifdef FF7_FONT_WIDTH_BUILTIN
int g_fw_mod_writes;                    // hext writes of enabled mods into the table (found by the scan)
std::string g_fw_mod_first;             // the first such file, for the log
int g_fw_mode = -1;                     // ff7_fw_decide's answer; -1 until the first frame
int g_fw_applied;                       // times the four widths were set
bool g_fw_unexpected_said;

// What would this hext file write into the table? Nothing is written: the file is run with a write sink.
void scan_font_writes(const std::string &mod, const std::string &file, const std::string &text) {
    int hits = 0;
    ff7mods::hext_run(text, false, read32, [&](uint32_t va, const uint8_t *, uint32_t n) { hits += ff7_fw_overlaps(va, n); });
    if (!hits) return;
    if (!g_fw_mod_writes) g_fw_mod_first = mod + " " + file;
    g_fw_mod_writes += hits;
}

void font_width_frame() {
    if (g_fw_mode < 0) {
        const char *env = std::getenv("FF7_FONT_WIDTH_FIX");
        g_fw_mode = ff7_fw_decide(env, g_fw_mod_writes);
        if (g_fw_mode == FF7_FW_OFF_ENV)
            std::fprintf(stderr, "[font] letter widths m w M W left at 8: FF7_FONT_WIDTH_FIX=0\n");
        else if (g_fw_mode == FF7_FW_STEP_ASIDE)
            std::fprintf(stderr, "[font] letter widths m w M W left at the mods' values: %d hext write(s) into the width table 0x%06X (first: %s); FF7_FONT_WIDTH_FIX=0 also turns the fix off\n",
                         g_fw_mod_writes, FF7_FW_TABLE, g_fw_mod_first.c_str());
    }
    if (g_fw_mode != FF7_FW_APPLY) return;
    uint8_t cur[4];
    for (int i = 0; i < 4; i++) {
        const uint32_t va = FF7_FW_TABLE + ff7_fw_chars[i];
        if (!readable(va, 1)) return;
        cur[i] = *static_cast<const uint8_t *>(G2H(va));
    }
    switch (ff7_fw_state(cur)) {
    case FF7_FW_READY:
        for (int i = 0; i < 4; i++) *static_cast<uint8_t *>(G2H(FF7_FW_TABLE + ff7_fw_chars[i])) = FF7_FW_NEW;
        std::fprintf(stderr, "[font] letter widths m w M W 8 -> 10 (FF7_FONT_WIDTH_FIX=0 disables)%s\n",
                     g_fw_applied++ ? " (the game reloaded its width table)" : "");
        break;
    case FF7_FW_UNEXPECTED:
        if (!g_fw_unexpected_said) {
            g_fw_unexpected_said = true;
            std::fprintf(stderr, "[font] letter widths m w M W left alone: they are %u %u %u %u, not the stock 8 (FF7_FONT_WIDTH_FIX=0 disables the fix)\n",
                         cur[0], cur[1], cur[2], cur[3]);
        }
        break;
    default: break;   // not filled yet, or already ours
    }
}
#endif

// ---- the launcher's view: mods/hext_status.txt, one row per hext file of the last run
// (mod file, hext file, state, data writes, code lifted, code interpreted, code without effect)
struct Row { std::string mod, file, state; int data, lifted, interpreted, none; };
std::mutex g_rows_lock;
std::vector<Row> g_rows;
std::string g_status_path;
// While the mods' files are applied at the start, the rows are written once, after the last: the
// file used to be made again and renamed after every hext file, 60 and more of them with the large
// mods, each several round trips to an SD card (issue #76).
bool g_status_batch;

void write_status() {
    if (g_status_path.empty() || g_status_batch) return;
    std::string tmp = g_status_path + ".part";
    std::FILE *f = std::fopen(tmp.c_str(), "wb");
    if (!f) return;
    for (const Row &r : g_rows)
        std::fprintf(f, "%s\t%s\t%s\t%d\t%d\t%d\t%d\n", r.mod.c_str(), r.file.c_str(), r.state.c_str(),
                     r.data, r.lifted, r.interpreted, r.none);
    ff7_fclose_written(f);
    ff7_rename_replace(tmp.c_str(), g_status_path.c_str());
}

void record(const std::string &mod, const std::string &file, const char *state, const Ctx &before, const Ctx &after) {
    std::lock_guard<std::mutex> lk(g_rows_lock);
    Row row{ mod, file, state, after.data_writes - before.data_writes, after.code_ok - before.code_ok,
             after.interpreted - before.interpreted, after.code_bad - before.code_bad };
    for (Row &r : g_rows)
        if (r.mod == mod && r.file == file) { r = row; write_status(); return; }
    g_rows.push_back(row);
    write_status();
}

void apply_one(const std::string &mod, const std::string &file, const std::string &text, bool honour_delay, Ctx &c) {
    const Ctx before = c;
#ifdef FF7_FONT_WIDTH_BUILTIN
    if (honour_delay) scan_font_writes(mod, file, text);   // the start-up pass sees every file, delayed or not
#endif
    struct Done {                                   // the row for this file, however it ends
        const std::string &mod, &file; const Ctx &before, &c; const char *state = "applied";
        ~Done() { record(mod, file, state, before, c); }
    } done{ mod, file, before, c };
    ff7mods::HextResult r = ff7mods::hext_run(text, honour_delay, read32,
        [&](uint32_t va, const uint8_t *b, uint32_t n) {
            // The exe's PE header (DOS stub, section table) is not mapped here. On Windows a write
            // there lands but changes nothing: the loader has already read it. Mods do write it,
            // e.g. section flags after "+400000" (Caledor's Italian ReTranslation, GitHub #134):
            // skip those bytes and go on with the file instead of stopping at them. A write that
            // runs over the page's end into the image loses its header part only.
            uint32_t in_header = 0;
            if (va >= HEADER_LO && va < IMAGE_LO) {
                in_header = IMAGE_LO - va;
                if (n <= in_header) { c.header_writes++; return; }
                va += in_header; b += in_header; n -= in_header;
            }
            if (!readable(va, n)) throw std::runtime_error("write outside game memory");
            bool code = va < TEXT_HI && va + n > TEXT_LO;
            const uint8_t *at = static_cast<const uint8_t *>(G2H(va));
            std::vector<uint8_t> before(at, at + n);
            std::memcpy(G2H(va), b, n);
            c.writes++;
            if (in_header)
                std::fprintf(stderr, "[hext] %s %s: write 0x%08X (%u bytes): its first %u are the exe header's, skipped (no effect once the game runs); the other %u are written at 0x%08X\n",
                             mod.c_str(), file.c_str(), va - in_header, n + in_header, in_header, n, va);
            if (!code) { c.data_writes++; return; }
            if (const char *why = code_status(va, before, n)) {
                interpret_at(mod, file, va, n, why, c);
            } else {
                c.code_ok++;
            }
        });
    if (r.skipped) {
        done.state = "skipped";
        std::fprintf(stderr, "[hext] %s %s: Delay is not a number, not applied (as in 7th Heaven)\n", mod.c_str(), file.c_str());
        return;
    }
    if (r.delay_ms >= 0) {
        c.delayed++;
        done.state = "delayed";
#ifdef FF7_HEXT_FRAME_HOOK
        std::fprintf(stderr, "[hext] %s %s: Delay=%d, queued for the game thread's first frame after the wait\n", mod.c_str(), file.c_str(), r.delay_ms);
#else
        std::fprintf(stderr, "[hext] %s %s: Delay=%d, no frame hook in this build: applied by its own thread under the machine lock\n", mod.c_str(), file.c_str(), r.delay_ms);
#endif
        std::thread([mod, file, text, ms = r.delay_ms]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
#ifdef FF7_HEXT_FRAME_HOOK
            std::lock_guard<std::mutex> lk(g_late_lock);
            g_late.push_back({ mod, file, text, ms });
#else
            Ctx d;
            // under the machine lock, like any host thread touching the guest (guest_abi.h):
            // the game thread is running lifted code and reading the same bytes, overrides
            // and interpreter marks (GitHub #17)
            mach_enter();
            apply_one(mod, file, text, false, d);
            mach_leave();
            log_late(mod, file, ms, d);
#endif
        }).detach();
        return;
    }
    c.files++;
    if (c.header_writes > before.header_writes)
        std::fprintf(stderr, "[hext] %s %s: %d write(s) to the exe header skipped (no effect once the game runs)\n",
                     mod.c_str(), file.c_str(), c.header_writes - before.header_writes);
    if (!r.error.empty()) {
        c.errors++;
        done.state = "error";
        std::fprintf(stderr, "[hext] %s %s: stopped at: %s\n", mod.c_str(), file.c_str(), r.error.c_str());
    }
}

}  // namespace

// Once per game frame, on the game thread (ffnx_recomp::step_code: it already holds the machine lock):
// applies the delayed files whose wait is over.
extern "C" void ff7_hext_frame(void) {
#ifdef FF7_FONT_WIDTH_BUILTIN
    font_width_frame();
#endif
    std::vector<Late> due;
    {
        std::lock_guard<std::mutex> lk(g_late_lock);
        if (g_late.empty()) return;
        due.swap(g_late);
    }
    for (const Late &l : due) {
        Ctx d;
        apply_one(l.mod, l.file, l.text, false, d);
        log_late(l.mod, l.file, l.ms, d);
    }
}

extern "C" void ff7_hext_apply_mods(void) {
    Ctx c;
    {   // <game>/../mods/hext_status.txt (ff7_paths_parent) (the process runs in the game folder), next to profile.xml
        char sp[1100];
        if (ff7_paths_parent(sp, sizeof sp, "mods/hext_status.txt") == 0) g_status_path = sp;
        std::lock_guard<std::mutex> lk(g_rows_lock);
        g_rows.clear();
        write_status();                              // an empty file: no hext this run
        g_status_batch = true;
    }
    ff7_mods_hext([](const char *mod, const char *file, const char *text, unsigned len, void *ctx) {
        apply_one(mod, file, std::string(text, len), true, *static_cast<Ctx *>(ctx));
    }, &c);
    // Settings > Game boosters > Save anywhere (boosters.txt "saveanywhere=on", beside the game folder):
    // the main menu builds its lock mask from the save data, then always unlocks Quit
    // (and cx, 0xFBFF at 0x6CA3F5). Clearing the Save bit (0x200) there as well unlocks Save
    // everywhere, without changing what is saved.
    char boosters_path[1100];
    if (ff7_paths_parent(boosters_path, sizeof boosters_path, "boosters.txt") != 0) boosters_path[0] = 0;
    if (FILE *f = boosters_path[0] ? std::fopen(boosters_path, "rb") : nullptr) {
        char line[64];
        bool on = false;
        while (std::fgets(line, sizeof line, f)) on |= !std::strncmp(line, "saveanywhere=on", 15);
        std::fclose(f);
        if (on) apply_one("FF7Recomp", "Save anywhere", "FF7Recomp: Save anywhere\n6CA3F9 = F9\n", false, c);
    }
    {
        std::lock_guard<std::mutex> lk(g_rows_lock);
        g_status_batch = false;
        if (!g_rows.empty()) write_status();
    }
    if (c.files || c.delayed)
        std::fprintf(stderr, "[hext] %d file(s) applied, %d delayed: %d writes (%d data; code: %d lifted, %d interpreted, %d without effect), %d error(s)\n",
                     c.files, c.delayed, c.writes, c.data_writes, c.code_ok, c.interpreted, c.code_bad, c.errors);
}
