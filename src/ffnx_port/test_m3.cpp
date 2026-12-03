// test_m3.cpp - the M3 headless regression harness (FF7_TEST_M3=<script>; M3 Task 5). Ticked once per frame from
// ffnx_recomp::step_code, after quickboot_frame and test_title_frame. Off unless FF7_TEST_M3 is set.
//
// A script is a row of the table below: a name and a list of steps. Adding a script (the save-state, mods, quick-menu and
// soak tasks do) is one table entry, plus the `call` functions it uses. A step is one of
//   {wait_mode M, timeout_ms}     wait until the game driver mode is M (getmode_cached()->driver_mode); fail on timeout
//   {press buttons, hold_ms}      inject the XInput buttons (ff7_platform_pad_inject) for hold_ms, then release
//   {call fn, timeout_ms}         fn() returns 1 = done, 0 = not yet (called again each tick until the timeout), -1 = fail
//   {expect_log substring, timeout_ms} FFNx.log holds the substring (waits up to timeout_ms; 0 = LOG_WAIT_MS)
//   {exit code}                   finish the run with that exit code (0 = pass)
//   {wait_exit buttons, timeout_ms} inject the buttons (0 = none) and wait for the program to end the run itself (the
//                                 quick menu's Quit: exit 0 through the teardown, which this press chooses); fail if it
//                                 is still running after timeout_ms. tools/run_headless_mac.sh checks the exit code.
// Every step logs "[m3-test] step i: ..." when it starts; a script that ends without an exit step fails (exit 6).
// Exit codes: 0 pass, 4 a wait_mode or call timed out (or wait_exit: the program did not exit), 5 a step failed (call returned -1, expect_log not found),
// 6 script error (unknown script, ran off the end), 2 FF7_TEST_M3 names no script.
// The run's first lines: "[m3-test] FF7_TEST_M3=<name>: <n> steps".
//
// The `field` script rides on quickboot `newgame` (tools/run_headless_mac.sh --m3 sets FF7_QUICKBOOT=newgame): the
// credits, the title and the opening are quickboot's presses; this runner waits for the field and then checks it.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <time.h>
#include "common.h"
#include "globals.h"
#include "log.h"
#include "ff7.h"
#include "ff7_savestate.h"
#include "guest_mem.h"
#include "../hle/ff7_paths.h"

extern "C" void ff7_platform_pad_inject(unsigned short buttons);   // the platform layer (src/host, src/android, src/nx)
extern "C" long long ff7_boot_t0;                                 // src/host/ff7_boot.c (CLOCK_MONOTONIC ms)
extern "C" void ff7_teardown(const char *why);
extern "C" size_t ff7_shims_made(void);                            // src/ffnx_port/shim_ids.cpp (M3-R23)
extern "C" int ff7_quickmenu_open(void);                           // src/ffnx_port/quickmenu.cpp (M3 Task 11)
extern "C" void ff7_quickmenu_where(int *row, int *slot);

namespace {

enum class Op { wait_mode, press, call, expect_log, exit, wait_exit };
struct Step {
    Op op;
    uint32_t arg;               // wait_mode: the mode; press, wait_exit: the buttons; exit: the code
    long long ms;               // wait_mode/call/wait_exit: timeout; press: hold; expect_log: timeout (0 = LOG_WAIT_MS)
    int (*fn)();                // call
    const char *text;           // expect_log: the substring
};
struct Script {
    const char *name;
    const Step *steps;
    size_t n;
};

constexpr long long BOOT_TO_FIELD_MS = 180000;   // credits + title + opening on a loaded Mac (test_title gives up the title at 120 s)
constexpr long long CALL_MS = 10000;
constexpr long long LOG_WAIT_MS = 5000;

// ---- call functions ----

// The savemap's location (the field the party is in; 0 before a game has started).
int location() {
    struct savemap *sm = ff7_externals.savemap;
    return sm ? (int)sm->current_location : -1;
}

// The widescreen settings in effect (FFNx's config, as FFNx.toml set them): tools/nx/stage_sd.py's aspect_ratio = 2
// (16:9) and enable_uncrop = true. FFNx logs nothing for them, so this line is the log.
int widescreen_on() {
    std::fprintf(stderr, "[m3-test] widescreen: aspect_ratio=%ld widescreen_enabled=%d enable_uncrop=%d\n", (long)aspect_ratio,
                 (int)widescreen_enabled, (int)enable_uncrop);
    return (aspect_ratio == 2 && widescreen_enabled && enable_uncrop) ? 1 : -1;
}

int field_ready() {
    const int loc = location();
    if (loc <= 0) return 0;   // the location is set by the first field's script, a moment after the mode changes
    std::fprintf(stderr, "[m3-test] field: mode %d, location (map id) %d\n", (int)(getmode_cached() ? getmode_cached()->driver_mode : ~0u), loc);
    return 1;
}

// ---- save states (M3 Task 6) ----
// A hook of the test's own (registered for the savestate* scripts only) records the savemap's checksum in every state
// it saves, and compares it with the running game's right after a load (after_load: before a game frame runs).
// The cross-launch pair compares the checksum run 1 saved with the one run 2 loaded.

constexpr long long SS_SAVE_MS = 30000, SS_LOAD_MS = 60000, QUICKBOOT_MS = 45000;   // quickboot gives up at 40 s
constexpr const char *SS_SLOT = "1";            // the first numbered slot (savestates/slot01.ff7s)
constexpr unsigned short PAD_WALK = 0x0001;     // XInput DPAD_UP

uint32_t savemap_sum() {
    const uint8_t *p = reinterpret_cast<const uint8_t *>(ff7_externals.savemap);
    if (!p) return 0;
    uint32_t h = 2166136261u;                    // FNV-1a over the whole savemap
    for (size_t i = 0; i < sizeof(struct savemap); i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}
uint32_t g_ss_saved_sum;
bool g_ss_have_sum;
int g_ss_result;                                 // 0 no load yet, 1 the checksums matched, -1 they did not

int ssh_save(void *, ff7_ss_writer put, void *buf) {
    const uint32_t s = savemap_sum();
    std::fprintf(stderr, "[m3-test] savemap checksum at the save: 0x%08X\n", s);
    return put(buf, &s, sizeof s);
}
void ssh_restore(void *, const void *d, size_t n) {
    g_ss_have_sum = n >= sizeof g_ss_saved_sum;
    if (g_ss_have_sum) std::memcpy(&g_ss_saved_sum, d, sizeof g_ss_saved_sum);
}
void ssh_after_load(void *) {
    const uint32_t now = savemap_sum();
    if (!g_ss_have_sum) {
        std::fprintf(stderr, "[m3-test] savemap checksum after the load: 0x%08X; the state has no m3-test record\n", now);
        g_ss_result = -1;
        return;
    }
    std::fprintf(stderr, "[m3-test] savemap checksum after the load: 0x%08X, at the save 0x%08X: %s\n", now, g_ss_saved_sum,
                 now == g_ss_saved_sum ? "equal" : "DIFFERENT");
    g_ss_result = now == g_ss_saved_sum ? 1 : -1;
    g_ss_have_sum = false;
}
const ff7_savestate_hook g_ss_hook = {"m3-test-savemap", nullptr, ssh_save, nullptr, ssh_restore, ssh_after_load};

bool log_has(const char *s);

int ss_save() {
    std::fprintf(stderr, "[m3-test] save state: slot %s\n", SS_SLOT);
    ff7_savestate_request(0, SS_SLOT);
    return 1;
}
int ss_load() {
    std::fprintf(stderr, "[m3-test] savemap checksum before the load: 0x%08X; load state: slot %s\n", savemap_sum(), SS_SLOT);
    ff7_savestate_request(1, SS_SLOT);
    return 1;
}
// savestate_unknown_shim_key_refused (M3-R19): the saved state with one FFNx shim key changed to a valid-looking
// "off:<hex>@<this build id>" that no shim registered (2 bytes past a real one: never a function's start) must be
// refused by the load's validation, with no guest page committed. The same state unchanged must pass it (control).
std::string g_bad_key;
int edit_unknown_shim_key(const char *hook, const uint8_t *in, size_t n, uint8_t **out, size_t *out_n) {
    if (std::strcmp(hook, "ffnx-shims")) return 0;
    std::vector<uint8_t> v(in, in + n);
    size_t at = 4;
    uint32_t count = 0;
    if (n < 4) return 0;
    std::memcpy(&count, in, 4);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t len;
        at += 4;                                                   // the VA
        if (at + 4 > n) return 0;
        std::memcpy(&len, in + at, 4); at += 4 + len;              // the kind
        if (at + 4 > n) return 0;
        std::memcpy(&len, in + at, 4);
        const size_t key_at = at + 4;
        if (key_at + len > n) return 0;
        const std::string key(reinterpret_cast<const char *>(in + key_at), len);
        at = key_at + len;
        const size_t amp = key.find('@');
        if (key.compare(0, 4, "off:") || amp == std::string::npos) continue;
        char hex[32];
        std::snprintf(hex, sizeof hex, "%llx", std::strtoull(key.c_str() + 4, nullptr, 16) + 2);
        g_bad_key = std::string("off:") + hex + key.substr(amp);
        std::vector<uint8_t> w(in, in + key_at - 4);
        const uint32_t nl = (uint32_t)g_bad_key.size();
        w.insert(w.end(), reinterpret_cast<const uint8_t *>(&nl), reinterpret_cast<const uint8_t *>(&nl) + 4);
        w.insert(w.end(), g_bad_key.begin(), g_bad_key.end());
        w.insert(w.end(), in + key_at + len, in + n);
        *out = static_cast<uint8_t *>(std::malloc(w.size()));
        if (!*out) return 0;
        std::memcpy(*out, w.data(), w.size());
        *out_n = w.size();
        return 1;
    }
    return 0;
}
int ss_unknown_shim_key_refused() {
    unsigned commits = 0;
    const char *why = nullptr;
    int rc = ff7_savestate_test_validate(SS_SLOT, nullptr, &commits, &why);
    if (rc != 0) {
        std::fprintf(stderr, "[m3-test] savestate_unknown_shim_key_refused: the unchanged state does not validate (rc %d: %s)\n", rc, why ? why : "?");
        return -1;
    }
    why = nullptr;
    rc = ff7_savestate_test_validate(SS_SLOT, edit_unknown_shim_key, &commits, &why);
    std::fprintf(stderr, "[m3-test] savestate_unknown_shim_key_refused: key %s: rc %d (%s), %u guest commit(s)\n", g_bad_key.c_str(), rc,
                 why ? why : "accepted", commits);
    if (rc != -1 || commits || !why || !std::strstr(why, "unknown shim key")) return -1;
    std::fprintf(stderr, "[m3-test] savestate_unknown_shim_key_refused passed\n");
    return 1;
}

// M3 Task 6 fix rounds 1-2: the state's ffnx-files list replaced by one entry the hook's check must refuse before
// anything is committed: a file outside the game and save-state folders, a device inside a guest path (M3-R25), a mode
// FFNx does not open files with, a path too long.
std::string g_ff_mode, g_ff_path;
int edit_ffnx_files(const char *hook, const uint8_t *, size_t, uint8_t **out, size_t *out_n) {
    if (std::strcmp(hook, "ffnx-files")) return 0;
    std::vector<uint8_t> w(4, 0);
    w[0] = 1;                                                      // the version word
    const uint32_t v[4] = { 0x00F00000u, 0, (uint32_t)g_ff_mode.size(), (uint32_t)g_ff_path.size() };
    w.insert(w.end(), reinterpret_cast<const uint8_t *>(v), reinterpret_cast<const uint8_t *>(v + 4));
    w.insert(w.end(), g_ff_mode.begin(), g_ff_mode.end());
    w.insert(w.end(), g_ff_path.begin(), g_ff_path.end());
    *out = static_cast<uint8_t *>(std::malloc(w.size()));
    if (!*out) return 0;
    std::memcpy(*out, w.data(), w.size());
    *out_n = w.size();
    return 1;
}
int ffnx_files_case(const char *name, const char *mode, const std::string &path, const char *want) {
    g_ff_mode = mode;
    g_ff_path = path;
    unsigned commits = 0;
    const char *why = nullptr;
    const int rc = ff7_savestate_test_validate(SS_SLOT, edit_ffnx_files, &commits, &why);
    std::fprintf(stderr, "[m3-test] %s: rc %d (%s), %u guest commit(s)\n", name, rc, why ? why : "accepted", commits);
    if (rc != -1 || commits || !why || !std::strstr(why, want)) return -1;
    std::fprintf(stderr, "[m3-test] %s passed\n", name);
    return 1;
}
int ss_ffnx_files_refused() {
    if (ffnx_files_case("savestate_ffnx_files_outside_refused", "rb", "/etc/hosts",
                        "ffnx-files: names a path outside the game and save-state folders") < 0) return -1;
    if (ffnx_files_case("savestate_ffnx_files_device_refused", "r+b", "C:\\FF7\\sdmc:\\atmosphere\\x",
                        "ffnx-files: names a path with a device (':') inside") < 0) return -1;
    if (ffnx_files_case("savestate_ffnx_files_mode_refused", "a", "C:\\FF7\\data\\x.lgp",
                        "ffnx-files: has a mode FFNx does not open files with") < 0) return -1;
    if (ffnx_files_case("savestate_ffnx_files_long_path_refused", "rb", "data/" + std::string(1100, 'x'),
                        "ffnx-files: has an empty or overlong path") < 0) return -1;
    return 1;
}

// ---- M3-R23: the cross-launch gap, measured ----
// "[shims] made N": how many host functions the run has made at a point of the game. A state lists every function
// its run had made; a later launch refuses it until it has made them all (M3-R19), so N at the save against N at the
// next launch's first field is the gap.
long long now_ms();
int shims_log(const char *where) {
    std::fprintf(stderr, "[shims] made %zu (%s)\n", ff7_shims_made(), where);
    return 1;
}
int shims_first_field() { return shims_log("the first field"); }
int shims_in_battle() { return shims_log("in the battle"); }
int shims_after_battle() { return shims_log("back in the field after the battle"); }


constexpr unsigned short PAD_OK = 0x2000;       // XInput B: OK (Circle), as quickboot presses it
constexpr unsigned short PAD_DIRS[] = { 0x0001, 0x0004, 0x0002, 0x0008 };   // up, left, down, right
long long g_walk_t0;
uint32_t driver_mode() { struct game_mode *m = getmode_cached(); return m ? m->driver_mode : ~0u; }
// Walk the first field (a second each way, round and round) until the guards' battle starts (the swirl, then battle).
int walk_to_battle() {
    const uint32_t mode = driver_mode();
    if (mode == MODE_SWIRL || mode == MODE_BATTLE) {
        ff7_platform_pad_inject(0);
        std::fprintf(stderr, "[m3-test] a battle starts (mode %u)\n", mode);
        return 1;
    }
    const long long t = now_ms();
    if (!g_walk_t0) g_walk_t0 = t;
    const long long k = (t - g_walk_t0) / 1000;
    static long long said = -1;
    if (k % 3 == 0 && k != said) {   // where the player is, every 3 s (the walk moves him, or the field holds him)
        said = k;
        const short id = ff7_externals.field_player_model_id ? *ff7_externals.field_player_model_id : -1;
        field_event_data *ev = ff7_externals.field_event_data_ptr ? (field_event_data *)*ff7_externals.field_event_data_ptr : nullptr;
        if (ev && id >= 0) std::fprintf(stderr, "[m3-test] walk %llds: player model %d at (%d, %d), mode %u\n", k, id, ev[id].model_pos.x >> 12,
                                        ev[id].model_pos.y >> 12, mode);
        else std::fprintf(stderr, "[m3-test] walk %llds: no player model yet, mode %u\n", k, mode);
    }
    // every 4th second press OK too, for any line of dialogue in the way
    ff7_platform_pad_inject((unsigned short)(PAD_DIRS[k % 4] | (((t - g_walk_t0) % 4000) < 120 ? PAD_OK : 0)));
    return 0;
}
int wait_battle_mode() { return driver_mode() == MODE_BATTLE ? 1 : 0; }
// Press OK (80 ms on, 170 off) through the battle: Attack, its target, the victory screens; done back in the field.
long long g_ok_t0;
int win_battle() {
    const uint32_t mode = driver_mode();
    if (mode == MODE_FIELD) {
        ff7_platform_pad_inject(0);
        std::fprintf(stderr, "[m3-test] the battle is over: back in the field\n");
        return 1;
    }
    const long long t = now_ms();
    if (!g_ok_t0) g_ok_t0 = t;
    ff7_platform_pad_inject(((t - g_ok_t0) % 250) < 80 ? PAD_OK : 0);
    return 0;
}
// a moment in the field after the battle before the save (the field's own lines and fade-in)
long long g_settle_t0;
int settle_in_field() {
    const long long t = now_ms();
    if (!g_settle_t0) g_settle_t0 = t;
    if (driver_mode() != MODE_FIELD) return -1;
    return t - g_settle_t0 >= 3000 ? 1 : 0;
}

// done once a load has run the hook's after_load; a refused load fails at once
int ss_loaded_same() {
    if (g_ss_result) return g_ss_result;
    if (log_has("Cannot load the state")) return -1;
    return 0;
}

// M3 Task 7 (mods): the profile <game>/../mods/profile.xml loaded HextTest and DataTest. The hext status file is
// written beside it, and 0x6CA3F9 (Save anywhere) holds 0xF9 once HextTest's delayed file has run (3 s after boot: the
// delay is waited out on a thread, the write is made by the game thread at a frame); the "[path] ... (mod)", "[mods]" and "[hext] delayed 1 write(s) after 3000 ms" lines are on
// stderr, which tools/run_headless_mac.sh checks in the run's log (check_m3).
int mods_hext_done() {
    char status[1100];
    if (ff7_paths_parent(status, sizeof status, "mods/hext_status.txt") != 0) return -1;
    std::FILE *f = (std::fopen)(status, "rb");
    if (!f) return 0;
    std::string all;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) all.append(buf, n);
    std::fclose(f);
    const size_t late = all.find("save_anywhere_late.hext\t");   // its row says "delayed" until the delay has run
    if (late == std::string::npos || all.compare(late + 24, 7, "applied") != 0) return 0;
    if (!guest_mem_committed(0x6CA3F9, 0x6CA3FA)) return 0;
    const uint8_t b = *G2HT(uint8_t, 0x6CA3F9);
    if (b != 0xF9) return 0;
    std::fprintf(stderr, "[m3-test] mods: hext_status.txt written, 0x6CA3F9 == 0x%02X\n", b);
    return 1;
}

// ---- the quick menu (M3 Task 11) ----
// Driven only by pad presses (the fixture's press step: ff7_platform_pad_inject, which ff7_pad_finish merges into pad 0
// as it does the player's buttons). The field's player does not move on the Mac, so nothing here depends on movement.
int qm_is_open() { return ff7_quickmenu_open() ? 1 : 0; }
int qm_is_closed() { return ff7_quickmenu_open() ? 0 : 1; }
int qm_where(int want_row, int want_slot) {
    int row = -1, slot = -1;
    ff7_quickmenu_where(&row, &slot);
    if (row == want_row && slot == want_slot) return 1;
    std::fprintf(stderr, "[m3-test] quick menu: row %d, slot %d; expected row %d, slot %d\n", row, slot, want_row, want_slot);
    return -1;
}
int qm_picking_slot1_save() { return qm_where(0, 1); }   // row 0 Save state, the slot picker on slot 1
int qm_picking_slot1_load() { return qm_where(1, 1); }   // row 1 Load state
int qm_on_quit() { return qm_where(6, 0); }               // row 6 Quit, no picker

// ---- the script table: one entry per script ----

const Step FIELD[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::call, 0, CALL_MS, field_ready, nullptr},
    {Op::call, 0, CALL_MS, widescreen_on, nullptr},
    {Op::expect_log, 0, 0, nullptr, "quickboot: new game"},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// M3 Task 7: boot with the test profile (tools/run_headless_mac.sh --m3 mods stages HextTest and DataTest from the
// game's own files, beside the run's game folder). No abort: the run reaches the field and exits 0.
const Step MODS[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::call, 0, CALL_MS, field_ready, nullptr},
    {Op::call, 0, 20000, mods_hext_done, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// New game to the field, save a state (and check that the same state with an unknown shim key, or an ffnx-files list
// the hook's check must refuse, is refused), walk for
// 2 s, load it: the savemap is the one saved, and FFNx's texture sets were rebuilt.
const Step SAVESTATE[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::call, 0, CALL_MS, field_ready, nullptr},
    {Op::expect_log, 0, QUICKBOOT_MS, nullptr, "quickboot: in the field after"},   // the opening FMV is over: a state can be saved
    {Op::call, 0, CALL_MS, ss_save, nullptr},
    {Op::expect_log, 0, SS_SAVE_MS, nullptr, "savestate: State saved"},
    {Op::call, 0, CALL_MS, ss_unknown_shim_key_refused, nullptr},
    {Op::call, 0, CALL_MS, ss_ffnx_files_refused, nullptr},
    {Op::press, PAD_WALK, 2000, nullptr, nullptr},
    {Op::call, 0, CALL_MS, ss_load, nullptr},
    {Op::call, 0, SS_LOAD_MS, ss_loaded_same, nullptr},
    {Op::expect_log, 0, 0, nullptr, "texture sets rebuilt"},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// The cross-launch pair (tools/run_headless_mac.sh --m3 savestate_resume runs both in one run directory):
// run 1 saves a state in the field and exits;
const Step SAVESTATE_SAVE[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::call, 0, CALL_MS, field_ready, nullptr},
    {Op::expect_log, 0, QUICKBOOT_MS, nullptr, "quickboot: in the field after"},   // the opening FMV is over: a state can be saved
    {Op::call, 0, CALL_MS, shims_first_field, nullptr},
    {Op::call, 0, CALL_MS, ss_save, nullptr},
    {Op::expect_log, 0, SS_SAVE_MS, nullptr, "savestate: State saved"},
    {Op::exit, 0, 0, nullptr, nullptr},
};
// M3-R23: run 1 of the battle pair (--m3 savestate_battle_resume): the first field, its guards' battle (won by pressing
// OK), back in the field, then the save; "[shims] made N" at each. Run 2 is savestate_resume.
// On the Mac it does not reach the battle (fix round 1): in the headless first field the player does not move (the walk
// logs the same position for 90 s) and Triangle does not open the menu, so the field holds the pad; kept for the
// console, where the opening plays as on a PC.
const Step SAVESTATE_BATTLE_SAVE[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::call, 0, CALL_MS, field_ready, nullptr},
    {Op::expect_log, 0, QUICKBOOT_MS, nullptr, "quickboot: in the field after"},
    {Op::call, 0, CALL_MS, shims_first_field, nullptr},
    {Op::call, 0, 30000, walk_to_battle, nullptr},
    {Op::call, 0, 30000, wait_battle_mode, nullptr},
    {Op::call, 0, CALL_MS, shims_in_battle, nullptr},
    {Op::call, 0, 300000, win_battle, nullptr},
    {Op::call, 0, CALL_MS, settle_in_field, nullptr},
    {Op::call, 0, CALL_MS, shims_after_battle, nullptr},
    {Op::call, 0, CALL_MS, ss_save, nullptr},
    {Op::expect_log, 0, SS_SAVE_MS, nullptr, "savestate: State saved"},
    {Op::exit, 0, 0, nullptr, nullptr},
};
// run 2 starts with FF7_QUICKBOOT="resume 1": quickboot loads it in the field, and the savemap is run 1's.
const Step SAVESTATE_RESUME[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::expect_log, 0, 0, nullptr, "quickboot: resume the save state"},
    {Op::call, 0, SS_LOAD_MS, ss_loaded_same, nullptr},
    {Op::expect_log, 0, 0, nullptr, "texture sets rebuilt"},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// M3 Task 11: new game to the field; open the quick menu (hold Minus, then press Plus), save slot 1, close it, open it,
// load slot 1, then Quit: the program exits 0 through the teardown (tools/run_headless_mac.sh checks the log order).
// XInput bits: Minus 0x20, Plus 0x10, OK 0x2000 (A), back 0x1000 (B), up 0x1, down 0x2. Each tap is the button for
// 150 ms, then 150 ms of nothing, so the menu sees every press and release.
constexpr unsigned short QM_MINUS = 0x0020, QM_PLUS = 0x0010, QM_OK = 0x2000, QM_BACK = 0x1000, QM_UP = 0x0001, QM_DOWN = 0x0002;
#define QM_TAP(b) {Op::press, b, 150, nullptr, nullptr}, {Op::press, 0, 150, nullptr, nullptr}
#define QM_OPEN {Op::press, QM_MINUS, 300, nullptr, nullptr}, {Op::press, QM_MINUS | QM_PLUS, 300, nullptr, nullptr}, \
                {Op::press, 0, 200, nullptr, nullptr}, {Op::call, 0, CALL_MS, qm_is_open, nullptr}
const Step QUICKMENU[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::call, 0, CALL_MS, field_ready, nullptr},
    {Op::expect_log, 0, QUICKBOOT_MS, nullptr, "quickboot: in the field after"},   // the opening FMV is over: a state can be saved
    {Op::press, QM_PLUS, 300, nullptr, nullptr}, {Op::press, 0, 200, nullptr, nullptr},   // Plus alone: no menu
    {Op::call, 0, CALL_MS, qm_is_closed, nullptr},
    QM_OPEN,
    QM_TAP(QM_OK),                                                   // Save state: the slot picker
    {Op::call, 0, CALL_MS, qm_picking_slot1_save, nullptr},
    QM_TAP(QM_OK),                                                   // slot 1
    {Op::expect_log, 0, SS_SAVE_MS, nullptr, "savestate: State saved"},
    QM_TAP(QM_BACK),                                                 // close
    {Op::call, 0, CALL_MS, qm_is_closed, nullptr},
    QM_OPEN,
    QM_TAP(QM_DOWN), QM_TAP(QM_OK),                                  // Load state: the slot picker
    {Op::call, 0, CALL_MS, qm_picking_slot1_load, nullptr},
    QM_TAP(QM_OK),                                                   // slot 1
    {Op::expect_log, 0, SS_LOAD_MS, nullptr, "savestate: State loaded"},
    QM_TAP(QM_UP), QM_TAP(QM_UP),                                    // Load state -> Save state -> (wraps) Quit
    {Op::call, 0, CALL_MS, qm_on_quit, nullptr},
    {Op::wait_exit, QM_OK, 20000, nullptr, nullptr},                 // OK on Quit: the program exits 0 by itself
};
#undef QM_TAP
#undef QM_OPEN

#define SCRIPT(n, a) {n, a, sizeof a / sizeof a[0]}
const Script SCRIPTS[] = {
    SCRIPT("field", FIELD),
    SCRIPT("savestate", SAVESTATE),
    SCRIPT("savestate_save", SAVESTATE_SAVE),
    SCRIPT("savestate_resume", SAVESTATE_RESUME),
    SCRIPT("savestate_battle_save", SAVESTATE_BATTLE_SAVE),
    SCRIPT("mods", MODS),
    SCRIPT("quickmenu", QUICKMENU),
    // soak: added by task 12
};
#undef SCRIPT

// ---- the runner ----

const Script *g_script;
bool g_checked;
size_t g_i;                      // the current step
bool g_started;                  // the current step has been announced
long long g_step_t;              // when it started (now_ms)

long long now_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

[[noreturn]] void finish(int code) {
    ff7_platform_pad_inject(0);
    std::fflush(stderr);
    ff7_teardown("test_m3");   // as test_title.cpp: the engine's threads stop here, on the game thread (M2-R34)
    std::exit(code);
}

[[noreturn]] void fail(int code, const char *why) {
    std::fprintf(stderr, "[m3-test] FAIL step %zu: %s\n", g_i, why);
    finish(code);
}

// FFNx.log (the run directory's, flushed on every line) holds `s`? A host read, around FFNx's fopen.
bool log_has(const char *s) {
    std::FILE *f = (std::fopen)("FFNx.log", "rb");
    if (!f) return false;
    std::string all;
    char buf[8192];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) all.append(buf, n);
    std::fclose(f);
    return all.find(s) != std::string::npos;
}

void next() { g_i++; g_started = false; }

}  // namespace

namespace ffnx_recomp {

void test_m3_frame() {
    if (!g_checked) {
        g_checked = true;
        const char *e = std::getenv("FF7_TEST_M3");
        if (!e || !*e) return;
        for (const Script &s : SCRIPTS)
            if (!std::strcmp(s.name, e)) g_script = &s;
        if (!g_script) {
            std::fprintf(stderr, "[m3-test] FF7_TEST_M3=%s: no such script\n", e);
            finish(2);
        }
        std::fprintf(stderr, "[m3-test] FF7_TEST_M3=%s: %zu steps\n", e, g_script->n);
        if (!std::strncmp(e, "savestate", 9)) ff7_savestate_register(&g_ss_hook);   // before any state is saved or loaded
    }
    if (!g_script) return;
    if (g_i >= g_script->n) fail(6, "the script ended without an exit step");

    const Step &s = g_script->steps[g_i];
    const long long t = now_ms();
    struct game_mode *m = getmode_cached();
    const uint32_t mode = m ? m->driver_mode : ~0u;
    if (!g_started) {
        g_started = true;
        g_step_t = t;
        switch (s.op) {
        case Op::wait_mode: std::fprintf(stderr, "[m3-test] step %zu: wait_mode %u (up to %lld ms)\n", g_i, s.arg, s.ms); break;
        case Op::press: std::fprintf(stderr, "[m3-test] step %zu: press 0x%04X for %lld ms\n", g_i, s.arg, s.ms); break;
        case Op::call: std::fprintf(stderr, "[m3-test] step %zu: call (up to %lld ms)\n", g_i, s.ms); break;
        case Op::expect_log: std::fprintf(stderr, "[m3-test] step %zu: expect_log \"%s\" (up to %lld ms)\n", g_i, s.text, s.ms ? s.ms : LOG_WAIT_MS); break;
        case Op::exit: std::fprintf(stderr, "[m3-test] step %zu: exit %u after %lld ms\n", g_i, s.arg, t - ff7_boot_t0); break;
        case Op::wait_exit:
            std::fprintf(stderr, "[m3-test] step %zu: wait_exit: press 0x%04X, the program exits by itself (up to %lld ms)\n", g_i, s.arg, s.ms);
            break;
        }
        if (s.op == Op::press || s.op == Op::wait_exit) { ff7_platform_pad_inject((unsigned short)s.arg); }
    }
    const long long in_step = t - g_step_t;
    switch (s.op) {
    case Op::wait_mode:
        if (mode == s.arg) { std::fprintf(stderr, "[m3-test] mode %u reached after %lld ms\n", mode, t - ff7_boot_t0); next(); }
        else if (in_step > s.ms) {
            std::fprintf(stderr, "[m3-test] mode %u not reached; the mode is %d\n", s.arg, (int)mode);
            fail(4, "wait_mode timed out");
        }
        break;
    case Op::press:
        if (in_step >= s.ms) { ff7_platform_pad_inject(0); next(); }
        break;
    case Op::call: {
        const int r = s.fn();
        if (r > 0) next();
        else if (r < 0) fail(5, "call failed");
        else if (in_step > s.ms) fail(4, "call timed out");
        break;
    }
    case Op::expect_log:
        if (log_has(s.text)) next();
        else if (in_step > (s.ms ? s.ms : LOG_WAIT_MS)) fail(5, "expect_log: not in FFNx.log");
        break;
    case Op::exit:
        finish((int)s.arg);
    case Op::wait_exit:
        if (in_step > s.ms) fail(4, "wait_exit: the program did not exit");
        break;
    }
}

}  // namespace ffnx_recomp
