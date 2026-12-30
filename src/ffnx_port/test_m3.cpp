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
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <mutex>
#include <string>
#include <vector>
#include <time.h>
#ifdef __APPLE__
#include <malloc/malloc.h>
#endif
#include "audio.h"               // nxAudioEngine
#include "common.h"
#include "globals.h"
#include "log.h"
#include "ff7.h"
#include "ff7_boot.h"             // ff7_pad_state
#include "ff7_hotkeys.h"          // FF7_HK_UP_MS
#include "ff7_savestate.h"
#include "guest_mem.h"
#include "../hle/ff7_paths.h"
#include "gamehacks.h"
#include "renderer.h"            // bgfx
#include "ff7/world/camera.h"   // the world map's camera (the worldmap script turns it)
#include "movies.h"         // is_movie_bgfield (FFNx movies.cpp)
#include "video/movies.h"   // ff7r_movie_open (patches/ffnx nx-0014; movies_no_ffmpeg.cpp without FFmpeg)

extern "C" void ff7_platform_pad_inject(unsigned short buttons);   // the platform layer (src/host, src/android, src/nx)
extern "C" long long ff7_boot_t0;                                 // src/host/ff7_boot.c (CLOCK_MONOTONIC ms)
extern "C" void ff7_teardown(const char *why);
extern "C" size_t ff7_shims_made(void);                            // src/ffnx_port/shim_ids.cpp (M3-R23)
extern "C" int ff7_quickmenu_open(void);                           // src/ffnx_port/quickmenu.cpp (M3 Task 11)
extern "C" void ff7_quickmenu_where(int *row, int *slot);
extern "C" int ff7_quickmenu_paused(void);                         // the menu holds the game (FF7_QUICKMENU_PAUSE)
extern "C" unsigned ff7_quickmenu_holds(void);                     // how many times it has started holding it
uint32_t ff7_start_movie();                                        // FFNx movies.cpp
uint32_t ff7_stop_movie();
uint32_t ff7_get_movie_frame();
void ff7_release_movie_objects();
namespace ffnx_recomp { uint64_t game_frames(); }                  // patch_recomp.cpp: step_code's count
extern "C" void ff7_platform_stats(int *heap_free_mb, int *heap_used_mb, int *threads);   // src/host, src/nx (M3 Task 12)

namespace {

// ---- FFNx's log, in memory ----
// The fixture used to reopen FFNx.log and search it. On Horizon that fails (the console showed "expect_log: not in
// FFNx.log" with the line in the file: the file FFNx holds open for writing cannot be opened a second time; see the
// task-12 report), so the lines are kept here instead: FFNx's debug_print calls ff7r_log_line (patches/ffnx/
// nx-0011) after every line it writes, and the searches below read this copy. The copy is the very text written to the
// file (with its "[frame] " prefix). Kept only when FF7_TEST_M3 is set; bounded (the oldest half goes at 8 MB).
std::mutex g_log_mu;
std::string g_log;
size_t g_log_drop;                // bytes dropped from the front: a mark is an absolute position
constexpr size_t LOG_KEEP = 8u << 20;
bool log_kept() {
    static const bool on = [] { const char *e = std::getenv("FF7_TEST_M3"); return e && *e; }();
    return on;
}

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

// The built-in letter-width fix (src/host/ff7_font_width.h, ff7_hext.cpp): m w M W (0x4D 0x57 0x2D 0x37) of the width table at
// 0x99DDA8 are 10 once the game has filled it (a frame hook run: the first field is well after the table is filled).
int font_widths_ready() {
    const uint32_t at[4] = {0x99DDA8 + 0x4D, 0x99DDA8 + 0x57, 0x99DDA8 + 0x2D, 0x99DDA8 + 0x37};
    uint8_t v[4];
    for (int i = 0; i < 4; i++) {
        if (!guest_mem_committed(at[i], at[i] + 1)) return 0;
        v[i] = *G2HT(uint8_t, at[i]);
    }
    if (v[0] != 10 || v[1] != 10 || v[2] != 10 || v[3] != 10) return 0;   // not yet: the call times out (exit 4) if they never get there
    std::fprintf(stderr, "[m3-test] font widths m w M W: %u %u %u %u\n", v[0], v[1], v[2], v[3]);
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
size_t log_mark();
bool log_has_since(const char *s, size_t mark);
[[noreturn]] void fail(int code, const char *why);
[[noreturn]] void finish(int code);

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
    // FFNx's list has the names the game gives, never the file a mod puts there (iro:/ or its copy): the mapping finds that anew
    if (ffnx_files_case("savestate_ffnx_files_iro_refused", "rb", "iro:/a.iro/data/x.bin",
                        "ffnx-files: names a path outside the game and save-state folders") < 0) return -1;
    if (ffnx_files_case("savestate_ffnx_files_mode_refused", "a", "C:\\FF7\\data\\x.lgp",
                        "ffnx-files: has a mode FFNx does not open files with") < 0) return -1;
    if (ffnx_files_case("savestate_ffnx_files_long_path_refused", "rb", "data/" + std::string(1100, 'x'),
                        "ffnx-files: has an empty or overlong path") < 0) return -1;
    return 1;
}

// The battle camera's record (the formation's view and the player's part of it): one that is cut short, or holds no number, refuses
// the state; an older build's, which had the flags alone, is taken for what it is.
int g_cam_case;
int edit_camera(const char *hook, const uint8_t *in, size_t n, uint8_t **out, size_t *out_n) {
    if (std::strcmp(hook, "ffnx-battle-camera")) return 0;
    std::vector<uint8_t> v(in, in + n);
    if (n < 24) v.resize(56, 0);                                   // saved without the free camera: the flags alone
    if (g_cam_case == 0) v.resize(v.size() - 4);
    else if (g_cam_case == 1) std::memset(v.data() + 20, 0xFF, 4);   // not a number
    else v.resize(16);
    *out = static_cast<uint8_t *>(std::malloc(v.size()));
    if (!*out) return 0;
    std::memcpy(*out, v.data(), v.size());
    *out_n = v.size();
    return 1;
}
int ss_camera_refused() {
    for (g_cam_case = 0; g_cam_case < 3; g_cam_case++) {
        unsigned commits = 0;
        const char *why = nullptr;
        const int rc = ff7_savestate_test_validate(SS_SLOT, edit_camera, &commits, &why);
        std::fprintf(stderr, "[m3-test] savestate_camera: %s: rc %d (%s), %u guest commit(s)\n",
                     g_cam_case == 0 ? "cut short" : g_cam_case == 1 ? "no number" : "an older build's", rc, why ? why : "accepted", commits);
        if (g_cam_case < 2 ? rc != -1 || commits || !why || !std::strstr(why, "the battle camera") : rc != 0) return -1;
    }
    std::fprintf(stderr, "[m3-test] savestate_camera_refused passed\n");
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

// ---- M4b-R45: the language pairs (tools/run_headless_mac.sh --m3 savestate_lang) ----
// A state holds the LGP archives' tables of contents, not the archives: this run opened its own language's at boot. An
// English state loaded in French crashed at the next field load (the English offsets read from fflevel.lgp), so a state
// made in the other language must be refused, for the language, before anything is touched; the game then goes on
// from where it was.
int ss_refused_language() {
    if (g_ss_result) {
        std::fprintf(stderr, "[m3-test] savestate_lang_refused: the state was loaded (it was made in the other language)\n");
        return -1;
    }
    if (log_has("Cannot load the state: This save state was made with the game in ")) {
        std::fprintf(stderr, "[m3-test] savestate_lang_refused passed (refused for the language, nothing loaded)\n");
        return 1;
    }
    if (log_has("Cannot load the state")) {
        std::fprintf(stderr, "[m3-test] savestate_lang_refused: refused, but not for the language\n");
        return -1;
    }
    return 0;
}
// tools/run_headless_mac.sh --m3 savestate_mod: a state from before a mod whose code a state would take away is refused.
int ss_refused_mod() {
    if (g_ss_result) { std::fprintf(stderr, "[m3-test] savestate_mod_refused: the state was loaded over the mod's code\n"); return -1; }
    return log_has("Cannot load the state: ") ? 1 : 0;
}
// A field transition through the field's first gateway: the MAPJUMP opcode's first phase (0x6131C4) written into the
// field object at *0xCBF9D8 (+1 = 1, +0x26 = 0, +2 = the field id, +4/+6 = x/y, +0x22 = the triangle, +0x24 = the
// direction); the field loop then fades out and loads that field from the running language's flevel archive.
short g_jump_from = -1, g_jump_to = -1;
long long g_jump_t0, g_jump_arrived, g_jump_said;
int jump_settle() {
    if (!g_jump_t0) g_jump_t0 = now_ms();
    if (driver_mode() != MODE_FIELD) return -1;
    return now_ms() - g_jump_t0 >= 3000 ? 1 : 0;
}
int jump_gateway() {
    field_trigger_header *h = ff7_externals.field_triggers_header ? (field_trigger_header *)*ff7_externals.field_triggers_header : nullptr;
    uint8_t *obj = ff7_externals.field_global_object_ptr ? (uint8_t *)(ff7_modules_global_object *)*ff7_externals.field_global_object_ptr : nullptr;
    if (!h || !obj) { std::fprintf(stderr, "[m3-test] jump: no trigger header (%p) or field object (%p)\n", (void *)h, (void *)obj); return -1; }
    g_jump_from = (short)*common_externals.current_field_id;
    for (int i = 0; i < 12; i++) {
        const field_gateway &g = h->gateways[i];
        if (g.field_id <= 0 || g.field_id >= 0x7FFF) continue;
        g_jump_to = g.field_id;
        obj[1] = 1;
        *(uint16_t *)(obj + 0x26) = 0;
        *(uint16_t *)(obj + 2) = (uint16_t)g.field_id;
        *(uint16_t *)(obj + 4) = (uint16_t)g.destination_vertex.x;
        *(uint16_t *)(obj + 6) = (uint16_t)g.destination_vertex.y;
        *(uint16_t *)(obj + 0x22) = (uint16_t)g.destination_vertex.z;
        *(uint16_t *)(obj + 0x24) = g.unknown[0];
        std::fprintf(stderr, "[m3-test] jump: field %d -> %d (gateway %d of '%.9s')\n", g_jump_from, g_jump_to, i, (const char *)h->field_name);
        return 1;
    }
    std::fprintf(stderr, "[m3-test] jump: no usable gateway in field %d\n", g_jump_from);
    return -1;
}
int jump_arrived() {   // 5 s in the new field
    const short now = (short)*common_externals.current_field_id;
    const uint32_t mode = driver_mode();
    if (now_ms() - g_jump_said > 1000) { g_jump_said = now_ms(); std::fprintf(stderr, "[m3-test] jump: waiting (field %d, mode %u)\n", now, mode); }
    if (now != g_jump_to || mode != MODE_FIELD) return 0;
    if (!g_jump_arrived) g_jump_arrived = now_ms();
    if (now_ms() - g_jump_arrived < 5000) return 0;
    field_trigger_header *h = (field_trigger_header *)*ff7_externals.field_triggers_header;
    std::fprintf(stderr, "[m3-test] field transition: %d -> %d ('%.9s'), 5 s there, no crash\n", g_jump_from, now,
                 h ? (const char *)h->field_name : "?");
    return 1;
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
int qm_on_quit() { return qm_where(7, 0); }               // row 7 Quit to launcher, no picker

// The pause (FF7_QUICKMENU_PAUSE, on by default): while the menu is open the game's time stands still. Three counters:
//   ticks   the game's own timer tick, 0x9A070C: its multimedia timer callback (0x40AB81, set by timeSetEvent at
//           0x40AB37) adds 1 on every tick, about 60 a second of wall time, whenever the game polls timeGetTime or Sleep
//           (src/hle/ff7_winmm.c). The callback is what moves the game's clocks, so a tick that stands still is a clock
//           that stands still;
//   play    the savemap's play time in 1/65536 s: seconds (+0xB80) and the fraction the same callback adds 0x444 to
//           per tick (+0xB88, 0xDC08C0); the countdown timer (+0xB84/+0xB8C) moves with it. The callback skips both
//           while the game's own flags 0xDC0E6C or 0xDC0E70 are set; in the first field they are clear, so it moves;
//   frames  game frames: ffnx_recomp::step_code's count (once per frame of the mode's loop: battle ATB, field and
//           world-map movement and scripts advance only in those frames).
constexpr uint32_t QM_TICKS = 0x9A070C;
static_assert(offsetof(struct savemap, seconds) == 0xB80, "savemap layout: play time seconds at +0xB80");
struct QmClocks { uint32_t ticks; uint64_t play; uint64_t frames; long long t; };
QmClocks qm_clocks() {
    QmClocks c{};
    c.ticks = *G2HT(uint32_t, QM_TICKS);
    if (const uint8_t *sm = reinterpret_cast<const uint8_t *>(ff7_externals.savemap)) {
        uint32_t sec, frac;
        std::memcpy(&sec, sm + 0xB80, 4);
        std::memcpy(&frac, sm + 0xB88, 4);
        c.play = (uint64_t)sec * 65536u + (frac & 0xFFFFu);
    }
    c.frames = ffnx_recomp::game_frames();
    c.t = now_ms();
    return c;
}
QmClocks g_qm_clk;
int qm_clocks_mark(const char *what) {
    g_qm_clk = qm_clocks();
    std::fprintf(stderr, "[m3-test] pause: %s: ticks %u, play time %.3f s, game frames %llu, quick menu %s\n", what, g_qm_clk.ticks,
                 g_qm_clk.play / 65536.0, (unsigned long long)g_qm_clk.frames, ff7_quickmenu_paused() ? "holding the game" : "not holding");
    return 1;
}
// The menu is open and holds the game: the counters from here must stand still.
int qm_pause_held() {
    if (!ff7_quickmenu_paused()) return 0;   // the hold starts at the end of a presented frame
    return qm_clocks_mark("held");
}
// After 3 s with the menu open: nothing moved.
int qm_pause_frozen() {
    const QmClocks c = qm_clocks();
    const long long dt = c.t - g_qm_clk.t;
    const uint32_t dticks = c.ticks - g_qm_clk.ticks;
    const uint64_t dplay = c.play - g_qm_clk.play, dframes = c.frames - g_qm_clk.frames;
    const bool ok = ff7_quickmenu_paused() && !dticks && !dplay && !dframes;
    std::fprintf(stderr, "[m3-test] pause: %s: after %lld ms held: ticks +%u, play time +%.3f s, game frames +%llu\n",
                 ok ? "frozen" : "NOT FROZEN", dt, dticks, dplay / 65536.0, (unsigned long long)dframes);
    return ok ? 1 : -1;
}
// The menu closed: the counters move again.
int qm_resumed_mark() {
    if (ff7_quickmenu_paused()) return 0;
    return qm_clocks_mark("resumed");
}
int qm_running_again() {
    const QmClocks c = qm_clocks();
    const uint32_t dticks = c.ticks - g_qm_clk.ticks;
    const uint64_t dplay = c.play - g_qm_clk.play, dframes = c.frames - g_qm_clk.frames;
    if (c.t - g_qm_clk.t < 2000 || !dticks || !dplay || !dframes) return 0;   // 2 s at least, then until all three moved
    std::fprintf(stderr, "[m3-test] pause: running again: after %lld ms: ticks +%u, play time +%.3f s, game frames +%llu\n",
                 c.t - g_qm_clk.t, dticks, dplay / 65536.0, (unsigned long long)dframes);
    return 1;
}
// Save states across the two safe points: the one every frame reaches and the held one (the same call in common_flip,
// so the same host stack depth). Slot 1 saved in the hold is loaded with the game running, saved again running and
// loaded in the hold (the menu's load further on).
size_t g_qm_mark;
unsigned g_qm_holds;
int qm_mark() { g_qm_mark = log_mark(); g_qm_holds = ff7_quickmenu_holds(); return 1; }
int qm_saw_since_mark(const char *ok) {
    if (log_has_since("Cannot load the state", g_qm_mark) || log_has_since("Cannot save now", g_qm_mark)) return -1;
    return log_has_since(ok, g_qm_mark) ? 1 : 0;
}
int qm_load1_running() {
    qm_mark();
    std::fprintf(stderr, "[m3-test] pause: load slot 1 (saved in the hold) with the game running\n");
    ff7_savestate_request(1, "1");
    return 1;
}
int qm_save1_running() {
    qm_mark();
    std::fprintf(stderr, "[m3-test] pause: save slot 1 with the game running (the menu loads it in the hold)\n");
    ff7_savestate_request(0, "1");
    return 1;
}
int qm_loaded_since_mark() { return qm_saw_since_mark("savestate: State loaded"); }
int qm_saved_since_mark() { return qm_saw_since_mark("savestate: State saved"); }
// The menu's load in the hold: one frame runs to draw the state, then the game is held again.
int qm_held_again() {
    // the hold restarted since the mark (the load's frame ran: "[quickmenu] paused again" on stderr)
    if (!ff7_quickmenu_paused() || !ff7_quickmenu_open() || ff7_quickmenu_holds() == g_qm_holds) return 0;
    return qm_clocks_mark("held again after the load");
}

// ---- the script table: one entry per script ----

const Step FIELD[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::call, 0, CALL_MS, field_ready, nullptr},
    {Op::call, 0, CALL_MS, widescreen_on, nullptr},
    {Op::call, 0, CALL_MS, font_widths_ready, nullptr},
    {Op::expect_log, 0, 0, nullptr, "quickboot: new game"},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// The day/night clock's write path (tools/run_headless_mac.sh --time-cycle: enable_time_cycle, frames_per_minute 1, and a
// time/config.toml of the harness's own with the eight clock addresses at TC_BASE..+7, month 0's characters 'A' 'B' 'C').
// test_m3_frame sets the clock to 23:59 on day 31 of month 11 with options bits 0 and 1 (clock on, running) before the
// first frame's script step, so the first minute that passes rolls minutes, hours, days and months over, and the clock
// writes all eight addresses: afterwards days 1, month 0, characters 'A' 'B' 'C'.
constexpr uint32_t TC_BASE = 0xE00000;
void time_cycle_prime() {
    const uint8_t init[8] = {3, 59, 23, 31, 11, 0, 0, 0};
    for (uint32_t i = 0; i < 8; i++) *G2HT(uint8_t, TC_BASE + i) = init[i];
}
int time_clock_ran() {
    const uint8_t d = *G2HT(uint8_t, TC_BASE + 3), mo = *G2HT(uint8_t, TC_BASE + 4);
    const uint8_t c0 = *G2HT(uint8_t, TC_BASE + 5), c1 = *G2HT(uint8_t, TC_BASE + 6), c2 = *G2HT(uint8_t, TC_BASE + 7);
    if (d != 1 || mo != 0 || c0 != 'A' || c1 != 'B' || c2 != 'C') return 0;
    std::fprintf(stderr, "[m3-test] time cycle: the clock ran and wrote all eight addresses (day %u, month %u, hours %u, minutes %u, characters %c%c%c)\n",
                 d, mo, *G2HT(uint8_t, TC_BASE + 2), *G2HT(uint8_t, TC_BASE + 1), c0, c1, c2);
    return 1;
}
const Step TIME_CYCLE[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::call, 0, CALL_MS, field_ready, nullptr},
    {Op::call, 0, CALL_MS, time_clock_ran, nullptr},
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
    {Op::call, 0, CALL_MS, ss_camera_refused, nullptr},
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
// M4b-R45, the language pairs (tools/run_headless_mac.sh --m3 savestate_lang; run 1 is savestate_save in one language):
// run 2 resumes it in the other language: refused for the language, nothing loaded; the game goes on and a field
// transition loads the next field (an English state in French crashed there before the refusal).
const Step SAVESTATE_LANG_REFUSED[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::expect_log, 0, 0, nullptr, "quickboot: resume the save state"},
    {Op::call, 0, SS_LOAD_MS, ss_refused_language, nullptr},
    {Op::call, 0, CALL_MS, jump_settle, nullptr},
    {Op::call, 0, CALL_MS, jump_gateway, nullptr},
    {Op::call, 0, 60000, jump_arrived, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};
const Step SAVESTATE_MOD_REFUSED[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::expect_log, 0, 0, nullptr, "quickboot: resume the save state"},
    {Op::call, 0, SS_LOAD_MS, ss_refused_mod, nullptr},
    {Op::call, 0, CALL_MS, jump_settle, nullptr},
    {Op::call, 0, CALL_MS, jump_gateway, nullptr},
    {Op::call, 0, 60000, jump_arrived, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};
// the control: the state resumed in its own language loads (the savemap is the one saved), and the field transition
// after it loads the next field
const Step SAVESTATE_LANG_RESUME[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::expect_log, 0, 0, nullptr, "quickboot: resume the save state"},
    {Op::call, 0, SS_LOAD_MS, ss_loaded_same, nullptr},
    {Op::expect_log, 0, 0, nullptr, "texture sets rebuilt"},
    {Op::call, 0, CALL_MS, jump_settle, nullptr},
    {Op::call, 0, CALL_MS, jump_gateway, nullptr},
    {Op::call, 0, 60000, jump_arrived, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// M3 Task 11: new game to the field; open the quick menu (hold Minus, then press Plus), check the pause (3 s with the
// menu open move none of the game's counters), save slot 1, close it (the counters move again), load slot 1 and save it
// again with the game running, open the menu, load slot 1 (in the hold: one frame draws it, then held again), then
// Quit to launcher: the program exits 0 through the teardown (tools/run_headless_mac.sh checks the log order).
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
    {Op::call, 0, CALL_MS, qm_pause_held, nullptr},                  // the pause: held, the counters marked
    {Op::press, 0, 3000, nullptr, nullptr},                          // 3 s with the menu open
    {Op::call, 0, CALL_MS, qm_pause_frozen, nullptr},                // nothing moved
    QM_TAP(QM_OK),                                                   // Save state: the slot picker
    {Op::call, 0, CALL_MS, qm_picking_slot1_save, nullptr},
    QM_TAP(QM_OK),                                                   // slot 1 (saved at the held safe point)
    {Op::expect_log, 0, SS_SAVE_MS, nullptr, "savestate: State saved"},
    QM_TAP(QM_BACK),                                                 // close
    {Op::call, 0, CALL_MS, qm_is_closed, nullptr},
    {Op::call, 0, CALL_MS, qm_resumed_mark, nullptr},
    {Op::call, 0, CALL_MS, qm_running_again, nullptr},               // the counters move again
    {Op::call, 0, CALL_MS, qm_load1_running, nullptr},               // the held save, loaded with the game running
    {Op::call, 0, SS_LOAD_MS, qm_loaded_since_mark, nullptr},
    {Op::call, 0, CALL_MS, qm_save1_running, nullptr},               // a running save, for the menu's load below
    {Op::call, 0, SS_SAVE_MS, qm_saved_since_mark, nullptr},
    QM_OPEN,
    QM_TAP(QM_DOWN), QM_TAP(QM_OK),                                  // Load state: the slot picker
    {Op::call, 0, CALL_MS, qm_picking_slot1_load, nullptr},
    {Op::call, 0, CALL_MS, qm_mark, nullptr},
    QM_TAP(QM_OK),                                                   // slot 1 (applied at the held safe point)
    {Op::call, 0, SS_LOAD_MS, qm_loaded_since_mark, nullptr},
    {Op::call, 0, CALL_MS, qm_held_again, nullptr},                  // one frame drew it; held again
    QM_TAP(QM_UP), QM_TAP(QM_UP), QM_TAP(QM_UP),                     // Load state -> Save state -> (wraps) Quit to
                                                                     // hbmenu -> Quit to launcher
    {Op::call, 0, CALL_MS, qm_on_quit, nullptr},
    {Op::wait_exit, QM_OK, 20000, nullptr, nullptr},                 // OK on Quit to launcher: the program exits 0 by itself
};
#undef QM_TAP
#undef QM_OPEN


// ---- a movie still open at a load or at the exit (M4a, Q-M4a-4) ----
// The console's "a problem occurred" exit: a state loaded during the opening FMV replaced the game that knew of the movie,
// so nobody released it, and its FFmpeg decoder's frame threads ran on until the exit (svcExitProcess). Both scripts need
// the real movie player (tools/run_headless_mac.sh --ffmpeg: without FFmpeg a movie ends at its first frame) and run
// without quickboot (FF7_QUICKBOOT=off: quickboot skips the opening), so the opening plays as it does for a player:
//   savestate_movie  run 2 of a pair (run 1, savestate_save, saves slot 1 in the field): New Game, load slot 1 while the
//                    opening plays; after the load no movie may be open (the loaded game knows of none);
//   movie_quit       New Game, then the teardown while the opening plays (the quick menu's Quit during a movie): after it
//                    no movie may be open.
// "threads" is the task's thread count (ff7_platform_stats), logged to show the decoder's frame threads end.
constexpr uint32_t TITLE_CURSOR = 0x00DD6F24u;   // the title menu: 0 New Game, 1 Continue (as quickboot.cpp)
constexpr unsigned short PAD_START = 0x0010, PAD_UP = 0x0001;
long long g_ng_mode_since, g_ng_last_press;
uint32_t g_ng_mode = ~0u;
bool g_ng_ok_pressed;
// One press: held ~80 ms, then released, at most every `gap` ms (as quickboot.cpp's).
void ng_press(unsigned short b, long long t, int gap) {
    if (t - g_ng_last_press >= gap) { ff7_platform_pad_inject(b); g_ng_last_press = t; }
    else if (t - g_ng_last_press >= 80) ff7_platform_pad_inject(0);
}
// The credits (Start), the title (New Game, OK): done in the field.
int to_new_game() {
    const long long t = now_ms();
    const uint32_t mode = driver_mode();
    if (mode != g_ng_mode) { g_ng_mode = mode; g_ng_mode_since = t; ff7_platform_pad_inject(0); }
    switch (mode) {
    case MODE_FIELD: ff7_platform_pad_inject(0); return 1;
    case MODE_CREDITS: if (t - g_ng_mode_since > 300) ng_press(PAD_START, t, 250); break;
    case MODE_MAIN_MENU:
        if (t - g_ng_mode_since < 800) break;            // the menu fading in
        if (g_ng_ok_pressed) { ff7_platform_pad_inject(0); break; }
        if (*gva_ptr<volatile uint8_t>(TITLE_CURSOR) != 0) ng_press(PAD_UP, t, 300);
        else if (t - g_ng_last_press >= 300) { ng_press(PAD_OK, t, 0); g_ng_ok_pressed = true; }
        else ff7_platform_pad_inject(0);
        break;
    default: ff7_platform_pad_inject(0); break;
    }
    return 0;
}
int threads_now() { int fr = -1, used = -1, thr = -1; ff7_platform_stats(&fr, &used, &thr); return thr; }
int g_movie_threads = -1;          // the task's threads while the movie played
long long g_movie_since;
// The opening plays: a movie is open (the player's) and the game plays it, 2 s in (its decoder threads are all up).
int movie_playing() {
    const char *open = ff7r_movie_open();
    if (driver_mode() != MODE_FIELD || !open || !ff7_externals.movie_object || !ff7_externals.movie_object->is_playing) { g_movie_since = 0; return 0; }
    const long long t = now_ms();
    if (!g_movie_since) g_movie_since = t;
    if (t - g_movie_since < 2000) return 0;
    g_movie_threads = threads_now();
    std::fprintf(stderr, "[m3-test] movie open: %s, playing (frame %u); threads %d\n", open, ffmpeg_get_movie_frame(), g_movie_threads);
    return 1;
}
// After the load: the loaded game holds no movie (states are saved with none playing), so none may be open.
int movie_closed_after_load() {
    const char *open = ff7r_movie_open();
    const int flag = ff7_externals.movie_object ? (int)ff7_externals.movie_object->global_movie_flag : -1;
    const int playing = ff7_externals.movie_object ? (int)ff7_externals.movie_object->is_playing : -1;
    if (open) {
        std::fprintf(stderr, "[m3-test] after the load a movie is still open: %s (the loaded game: global_movie_flag %d, is_playing %d); threads %d (%d with the movie)\n",
                     open, flag, playing, threads_now(), g_movie_threads);
        return -1;
    }
    std::fprintf(stderr, "[m3-test] after the load: no movie open (the loaded game: global_movie_flag %d, is_playing %d); threads %d (%d with the movie)\n",
                 flag, playing, threads_now(), g_movie_threads);
    return 1;
}
// The quick menu's Quit during a movie: the teardown, then no movie may be open. Ends the run (the engine is down).
int teardown_in_movie() {
    ff7_platform_pad_inject(0);
    ff7_teardown("test_m3 movie_quit");
    const char *open = ff7r_movie_open();
    if (open) {
        std::fprintf(stderr, "[m3-test] after the teardown a movie is still open: %s; threads %d (%d with the movie)\n", open, threads_now(), g_movie_threads);
        fail(5, "the teardown left a movie open");
    }
    std::fprintf(stderr, "[m3-test] after the teardown: no movie open; threads %d (%d with the movie)\n", threads_now(), g_movie_threads);
    finish(0);
}
const Step SAVESTATE_MOVIE[] = {
    {Op::call, 0, BOOT_TO_FIELD_MS, to_new_game, nullptr},
    {Op::call, 0, 60000, movie_playing, nullptr},
    {Op::call, 0, CALL_MS, ss_load, nullptr},
    {Op::call, 0, SS_LOAD_MS, ss_loaded_same, nullptr},
    {Op::call, 0, CALL_MS, movie_closed_after_load, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};
const Step MOVIE_QUIT[] = {
    {Op::call, 0, BOOT_TO_FIELD_MS, to_new_game, nullptr},
    {Op::call, 0, 60000, movie_playing, nullptr},
    {Op::call, 0, CALL_MS, teardown_in_movie, nullptr},
};

// FF7_TEST_M3=movie_speed (0.3.1, GitHub #2 of this fork): while a story movie plays, the speed booster leaves no picture out and the
// game runs as at 1x; the speed that is set stays set. The opening plays at 1x, 2x, 3x and half speed, 3 s each, with
// every frame on the screen; after it 2x is 2x again.
extern "C" double ff7_booster_speed_x();
extern "C" int ff7_booster_slow();
constexpr double MS_SPEEDS[] = {1.0, 2.0, 3.0, 0.5};
size_t g_ms_i;
long long g_ms_since;
int g_ms_shown, g_ms_undrawn, g_ms_pictures;
uint32_t g_ms_picture;
bool g_ms_bad;
int movie_at_speeds() {
    if (!ff7r_movie_open() || !ff7_externals.movie_object->is_playing) { std::fprintf(stderr, "[m3-test] movie speed: the movie ended too soon\n"); return -1; }
    const long long t = now_ms();
    static long long note;   // the first note on the screen ("Speed: 2x") loads the font: 0.9 s on the Mac, before the measuring
    if (!note) { gamehacks.companionSetSpeed(2.0); note = t; }
    if (t - note < 2500) return 0;
    if (!g_ms_since) {
        gamehacks.companionSetSpeed(MS_SPEEDS[g_ms_i]);
        g_ms_since = t;
        g_ms_shown = g_ms_undrawn = g_ms_pictures = 0;
        return 0;
    }
    if (t - g_ms_since < 500) return 0;   // the frames under way at the change
    (newRenderer.ff7rFrameShown() ? g_ms_shown : g_ms_undrawn)++;
    const uint32_t picture = ffmpeg_get_movie_frame();
    if (newRenderer.ff7rFrameShown() && picture != g_ms_picture) { g_ms_picture = picture; g_ms_pictures++; }
    if (t - g_ms_since < 3500) return 0;
    const double pictures = g_ms_pictures / 3.0, set = MS_SPEEDS[g_ms_i];
    const double says = set < 1.0 ? ff7_booster_slow() / 100.0 : ff7_booster_speed_x();
    std::fprintf(stderr, "[m3-test] movie speed %gx: %.1f pictures of the movie a second; %d game frames shown, %d not shown; the booster says %gx\n", set, pictures, g_ms_shown, g_ms_undrawn, says);
    if (says != set) return -1;
    // the pictures a second are for the reader (a busy Mac shows fewer at any speed): without the fix 1/2 of the frames are not
    // shown at 2x, 2/3 at 3x
    if (g_ms_undrawn || !g_ms_pictures || gamehacks.getCurrentSpeedhack() != 1.0) g_ms_bad = true;   // the other speeds are measured all the same
    g_ms_since = 0;
    if (++g_ms_i < sizeof MS_SPEEDS / sizeof *MS_SPEEDS) return 0;
    // a movie the game loops is a field's background: the speed set counts there; and a story movie is one also when the scene
    // before it left the background mark set (las4_3 to las4_42, near the end)
    const uint32_t loop = ff7_externals.movie_object->loop;
    ff7_externals.movie_object->loop = 1;
    const double background = gamehacks.getCurrentSpeedhack();
    ff7_externals.movie_object->loop = 0;
    is_movie_bgfield = true;
    const double after_background = gamehacks.getCurrentSpeedhack();
    is_movie_bgfield = false;
    ff7_externals.movie_object->loop = loop;
    std::fprintf(stderr, "[m3-test] movie speed: %gx is set; a background movie runs at %gx, a story movie after one at %gx\n", set, background, after_background);
    return g_ms_bad || background != set || after_background != 1.0 ? -1 : 1;
}
// In a field with the player's hands on it (no movie), 2x is 2x again: every second frame is left out.
int movie_speed_after() {
    if (ff7r_movie_open()) { ff7_stop_movie(); ffmpeg_release_movie_objects(); }
    const long long t = now_ms();
    if (!g_ms_since) { gamehacks.companionSetSpeed(2.0); g_ms_since = t; g_ms_shown = g_ms_undrawn = 0; return 0; }
    if (t - g_ms_since < 500) return 0;
    (newRenderer.ff7rFrameShown() ? g_ms_shown : g_ms_undrawn)++;
    if (t - g_ms_since < 2500) return 0;
    std::fprintf(stderr, "[m3-test] after the movie, 2x: %d shown, %d not shown\n", g_ms_shown, g_ms_undrawn);
    return g_ms_undrawn > g_ms_shown / 2 ? 1 : -1;
}
const Step MOVIE_SPEED[] = {
    {Op::call, 0, BOOT_TO_FIELD_MS, to_new_game, nullptr},
    {Op::call, 0, 60000, movie_playing, nullptr},
    {Op::call, 0, 60000, movie_at_speeds, nullptr},
    {Op::call, 0, 60000, movie_speed_after, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// FF7_TEST_M3=movie_files (final test, session 5): the movie player opens a file by its host path, whatever is before the
// path's first ':' (on the console a mod's movie is "sdmc:/...", which FFmpeg read as a protocol: no mod's movie played).
// FF7_TEST_MOVIES names the files, ';' between them (the runner's: a folder of the run directory that is called "sdmc:",
// a relative path, an absolute one). Each is played to its end by the player itself, in the field, with no game movie on.
std::vector<std::string> g_mf;
size_t g_mf_i;
bool g_mf_on;
uint32_t g_mf_frames, g_mf_last;
double g_mf_sound;
int movie_files() {
    if (g_mf.empty()) {
        const char *e = std::getenv("FF7_TEST_MOVIES");
        for (const char *p = e ? e : ""; *p;) {
            const size_t n = std::strcspn(p, ";");
            if (n) g_mf.emplace_back(p, n);
            p += n + (p[n] == ';');
        }
        if (g_mf.empty()) { std::fprintf(stderr, "[m3-test] movie files: FF7_TEST_MOVIES names none\n"); return -1; }
    }
    if (g_mf_i == g_mf.size()) return 1;
    const char *name = g_mf[g_mf_i].c_str();
    if (!g_mf_on) {
        g_mf_frames = ffmpeg_prepare_movie(name);
        const char *open = ff7r_movie_open();
        if (!open || std::strcmp(open, name) || !g_mf_frames) {
            std::fprintf(stderr, "[m3-test] movie file %s: not opened (open: %s, %u frames)\n", name, open ? open : "none", g_mf_frames);
            return -1;
        }
        g_mf_on = true;
        g_mf_last = 0;
        g_mf_sound = 0;
    }
    if (ffmpeg_update_movie_sample(false)) {
        g_mf_last = std::max(g_mf_last, ffmpeg_get_movie_frame());
        g_mf_sound = std::max(g_mf_sound, nxAudioEngine.getStreamPlaybackTime());
        return 0;
    }
    ffmpeg_stop_movie();
    ffmpeg_release_movie_objects();
    std::fprintf(stderr, "[m3-test] movie file %s: played to its end, frame %u of %u, %.1f s of sound\n", name, g_mf_last, g_mf_frames, g_mf_sound);
    // the last frames, still in the decoder at the file's end (its threads, the B-frames), are never shown: FFNx's player
    if (g_mf_last + 20 < g_mf_frames) return -1;
    g_mf_on = false;
    g_mf_i++;
    return 0;
}
const Step MOVIE_FILES[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::expect_log, 0, QUICKBOOT_MS, nullptr, "quickboot: in the field after"},
    {Op::call, 0, 600000, movie_files, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// FF7_TEST_M3=movie_damaged (final test, session 5): the opening cannot be opened (the runner puts a text file in its place).
// Then the movie is missing and nothing else: the first field's script, which waits for the movie's frame 20 before it takes the
// black away, goes on, and the picture is there. A movie the game loops (some field backgrounds) ends too: it went round
// for good, or crashed (ffmpeg_loop with the sound stream of the movie before).
long long g_md_clear;
int damaged_opening_shows_the_field() {
    const ff7_modules_global_object *g = ff7_externals.field_global_object_ptr ? ff7_externals.field_global_object_ptr->get() : nullptr;
    if (driver_mode() != MODE_FIELD || !g || !log_has("couldn't open movie file: ") || !log_has("override/movies/opening.avi")) return 0;
    static int said = -1;
    if (said != g->fade_type) {
        said = g->fade_type;
        std::fprintf(stderr, "[m3-test] damaged opening: the field's fade is %d (4: held black, 0: none), level %d\n", said, (int)g->fade_adjustment);
    }
    if (g->fade_type != 0 || ff7_externals.movie_object->is_playing || ff7r_movie_open()) { g_md_clear = 0; return 0; }
    if (!g_md_clear) g_md_clear = now_ms();
    if (now_ms() - g_md_clear < 3000) return 0;
    std::fprintf(stderr, "[m3-test] damaged opening: the field's picture is there\n");
    return 1;
}
int damaged_loop_ends() {
    ff7_externals.movie_object->loop = 1;
    std::fprintf(stderr, "[m3-test] damaged movie, looped: started\n");
    ff7_start_movie();   // the one prepared last: the opening, which is not open
    const int ended = (int)ff7_externals.movie_object->movie_end;
    // until the stop the game's movie camera (0x40AC9A) takes the frame, unchecked, as its place in the .cam file: the first.
    // After it only the scripts ask, and the frame they wait for is past.
    const unsigned playing = ff7_get_movie_frame();
    ff7_stop_movie();
    const unsigned stopped = ff7_get_movie_frame();
    ff7_externals.movie_object->loop = 0;
    std::fprintf(stderr, "[m3-test] damaged movie, looped: %s; its frame 0x%X until the stop, 0x%X after it\n", ended ? "it ended" : "it did not end", playing, stopped);
    return ended && playing == 0 && stopped == 0x7FFF ? 1 : -1;
}
const Step MOVIE_DAMAGED[] = {
    {Op::call, 0, BOOT_TO_FIELD_MS, to_new_game, nullptr},
    {Op::call, 0, 30000, damaged_opening_shows_the_field, nullptr},
    {Op::call, 0, CALL_MS, damaged_loop_ends, nullptr},
    {Op::press, 0, 1000, nullptr, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// ---- the soak (M3 Task 12; platform map G.2) ----
// FF7_TEST_M3=soak, FF7_SOAK_MIN minutes (default 30; tools/nx_check.sh --full runs 3). From a resumed state or a new
// game (FF7_QUICKBOOT), one call step runs the whole loop, frame by frame:
//   walk        Left, Right, Up, Down, 2.5 s each (OK for 120 ms every 4 s, for any line of dialogue in the way);
//   battle      MODE_BATTLE (or the swirl into it): OK pulses (80 ms on, 170 off) until it is over;
//   a cycle     at 1 min, then every 3 min: the game's own menu (Triangle) opened and closed, the quick menu opened and
//               closed (Minus held, Plus: the combo of ff7_pad_finish), a save state to slot 2 and a load of it;
//   every minute one line:
//     [soak] min N: heap free X MB used U MB, threads T, saves S loads L, battles B, mode M, frames p50/p99 A/B ms (n N, max C ms)
//   (X is -1 on the Mac, where the footprint is the "used" figure; T is the registered threads on the console and the
//   task's on the Mac);
//   the end     at FF7_SOAK_MIN: "[soak] done: ..." and exit 0 through the teardown; exit 4 on MODE_GAMEOVER
//               (external/FFNx/src/common.h: the driver mode enum) or a cycle stuck for 60 s.
// The headless Mac player's field character does not move (the presses do not walk Cloud), so the Mac soak reaches no battle;
// it proves the loop, the state cycling and flat heap and thread counts. The battles are the console's.
constexpr unsigned short PAD_MENU_Y = 0x8000, PAD_BACK_B = 0x1000, PAD_MINUS = 0x0020, PAD_PLUS_ = 0x0010;
constexpr long long SOAK_FIRST_CYCLE_MS = 60000, SOAK_CYCLE_MS = 180000, SOAK_WAIT_MS = 60000, SOAK_READY_MS = 180000;
struct SoakAct { unsigned short b; int ms; };
enum class SoakPhase { ready, play, acts, save_wait, load_wait, settle };
struct Soak {
    SoakPhase phase = SoakPhase::ready;
    long long t0 = 0, minutes = 0, next_min = 60000, next_cycle = SOAK_FIRST_CYCLE_MS, last_us = 0, phase_t = 0, act_t = 0, wait_poll = 0;
    long long frames = 0, min_frames = 0;
    std::vector<unsigned> dt_us;          // this minute's frame times
    unsigned max_us = 0;
    std::vector<SoakAct> acts;            // the pad sequence of a cycle (next one first)
    size_t act_i = 0;
    int saves = 0, loads = 0, battles = 0, cycles = 0, retries = 0;
    size_t save_mark = 0, load_mark = 0;
    uint32_t last_mode = ~0u;
    int heap_free_min = 1 << 30, heap_used_max = -1;
};
Soak g_sk;

long long now_us() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

void soak_minute_line(long long e_ms, uint32_t mode) {
    int fr = -1, used = -1, thr = -1;
    ff7_platform_stats(&fr, &used, &thr);
    if (fr >= 0 && fr < g_sk.heap_free_min) g_sk.heap_free_min = fr;
    if (used > g_sk.heap_used_max) g_sk.heap_used_max = used;
    double p50 = 0, p99 = 0;
    if (!g_sk.dt_us.empty()) {
        std::sort(g_sk.dt_us.begin(), g_sk.dt_us.end());
        p50 = g_sk.dt_us[g_sk.dt_us.size() / 2] / 1000.0;
        p99 = g_sk.dt_us[std::min(g_sk.dt_us.size() - 1, g_sk.dt_us.size() * 99 / 100)] / 1000.0;
    }
    std::fprintf(stderr, "[soak] min %lld: heap free %d MB used %d MB, threads %d, saves %d loads %d, battles %d, mode %u, frames p50/p99 %.1f/%.1f ms (n %lld, max %.1f ms)\n",
                 e_ms / 60000, fr, used, thr, g_sk.saves, g_sk.loads, g_sk.battles, mode, p50, p99, g_sk.min_frames, g_sk.max_us / 1000.0);
    g_sk.dt_us.clear();
    g_sk.min_frames = 0;
    g_sk.max_us = 0;
}

void soak_queue_cycle() {
    g_sk.cycles++;
    g_sk.acts = {
        {0, 500},
        {PAD_MENU_Y, 150}, {0, 1500},                   // the game's menu: open, ...
        {PAD_BACK_B, 150}, {0, 1000},                   // ... close
        {PAD_MINUS, 300}, {PAD_MINUS | PAD_PLUS_, 300}, {0, 600},   // the quick menu: open (Minus, then Plus), ...
        {PAD_BACK_B, 150}, {0, 800},                    // ... close
    };
    g_sk.act_i = 0;
    g_sk.act_t = 0;
    g_sk.phase = SoakPhase::acts;
    std::fprintf(stderr, "[soak] cycle %d: menu, quick menu, save state slot 2, load it\n", g_sk.cycles);
}

int soak_run() {
    const long long t = now_ms(), tu = now_us();
    const uint32_t mode = driver_mode();
    if (g_sk.phase == SoakPhase::ready) {
        if (!g_sk.t0) {
            g_sk.t0 = t;
            const char *e = std::getenv("FF7_SOAK_MIN");
            g_sk.minutes = e && *e && std::atoll(e) > 0 ? std::atoll(e) : 30;
            std::fprintf(stderr, "[soak] start: %lld minute(s) (FF7_SOAK_MIN), game over = mode %d, first cycle at %lld s, then every %lld s\n",
                         g_sk.minutes, (int)MODE_GAMEOVER, SOAK_FIRST_CYCLE_MS / 1000, SOAK_CYCLE_MS / 1000);
        }
        // quickboot's end ("in the field", or "..., loading the save state"), then a few seconds for a resumed state to land
        if (log_has("quickboot: in the field")) {
            if (!g_sk.phase_t) g_sk.phase_t = t;
            if (t - g_sk.phase_t < 8000 || mode != MODE_FIELD) return 0;
        } else if (t - g_sk.t0 > SOAK_READY_MS) {
            std::fprintf(stderr, "[soak] FAIL: quickboot did not reach the field\n");
            fail(4, "soak: not ready");
        } else return 0;
        g_sk.t0 = t;
        g_sk.last_us = tu;
        g_sk.phase = SoakPhase::play;
        std::fprintf(stderr, "[soak] begin: mode %u\n", mode);
        soak_minute_line(0, mode);   // minute 0: the baseline
        return 0;
    }

    const long long e = t - g_sk.t0;
    if (mode == MODE_GAMEOVER) {
        std::fprintf(stderr, "[soak] FAIL: game over (mode %u) at %lld s\n", mode, e / 1000);
        fail(4, "soak: game over");
    }
    if (g_sk.last_us) {
        const unsigned dt = (unsigned)(tu - g_sk.last_us);
        g_sk.dt_us.push_back(dt);
        if (dt > g_sk.max_us) g_sk.max_us = dt;
        g_sk.frames++;
        g_sk.min_frames++;
    }
    g_sk.last_us = tu;
    if ((mode == MODE_BATTLE) != (g_sk.last_mode == MODE_BATTLE) && mode == MODE_BATTLE) g_sk.battles++;
    if (mode != g_sk.last_mode && g_sk.last_mode != ~0u) std::fprintf(stderr, "[soak] mode %u -> %u at %lld s\n", g_sk.last_mode, mode, e / 1000);
    g_sk.last_mode = mode;

    if (e >= g_sk.next_min) {
        soak_minute_line(e, mode);
        g_sk.next_min += 60000;
    }
    if (e >= g_sk.minutes * 60000) {
        ff7_platform_pad_inject(0);
        int fr = -1, used = -1, thr = -1;
        ff7_platform_stats(&fr, &used, &thr);
        std::fprintf(stderr, "[soak] done: %lld minutes, %lld frames, saves %d loads %d, battles %d, heap free min %d MB (end %d), used max %d MB, threads %d\n",
                     e / 60000, g_sk.frames, g_sk.saves, g_sk.loads, g_sk.battles, g_sk.heap_free_min == (1 << 30) ? -1 : g_sk.heap_free_min, fr,
                     g_sk.heap_used_max, thr);
        return 1;
    }

    switch (g_sk.phase) {
    case SoakPhase::acts: {
        if (!g_sk.act_t) g_sk.act_t = t, ff7_platform_pad_inject(g_sk.acts[g_sk.act_i].b);
        if (t - g_sk.act_t >= g_sk.acts[g_sk.act_i].ms) {
            g_sk.act_t = 0;
            if (++g_sk.act_i >= g_sk.acts.size() && mode != MODE_FIELD && g_sk.retries < 20) {
                // the game's menu (or something else) is still up: back out of it, a slow press at a time (the Mac
                // runs at ~8 frames a second, where a 150 ms press can fall between two frames)
                g_sk.retries++;
                std::fprintf(stderr, "[soak] mode %u after the menus: back out (try %d)\n", mode, g_sk.retries);
                g_sk.acts.push_back({PAD_BACK_B, 400});
                g_sk.acts.push_back({0, 600});
            }
            if (g_sk.act_i >= g_sk.acts.size()) {
                g_sk.retries = 0;
                ff7_platform_pad_inject(0);
                std::fprintf(stderr, "[soak] menu closed, quick menu %s; save state slot 2\n", ff7_quickmenu_open() ? "STILL OPEN" : "closed");
                if (ff7_quickmenu_open()) { ff7_platform_pad_inject(PAD_BACK_B); }   // the next phase's first tick releases it
                g_sk.save_mark = log_mark();
                ff7_savestate_request(0, "2");
                g_sk.phase = SoakPhase::save_wait;
                g_sk.phase_t = t;
            }
        }
        return 0;
    }
    case SoakPhase::save_wait:
        if (t - g_sk.wait_poll >= 500) {
            g_sk.wait_poll = t;
            if (log_has_since("savestate: State saved", g_sk.save_mark)) {
                g_sk.saves++;
                ff7_platform_pad_inject(0);
                g_sk.load_mark = log_mark();
                ff7_savestate_request(1, "2");
                g_sk.phase = SoakPhase::load_wait;
                g_sk.phase_t = t;
            } else if (t - g_sk.phase_t > SOAK_WAIT_MS) { std::fprintf(stderr, "[soak] FAIL: the save did not finish in 60 s\n"); fail(4, "soak: save stuck"); }
        }
        return 0;
    case SoakPhase::load_wait:
        if (t - g_sk.wait_poll >= 500) {
            g_sk.wait_poll = t;
            if (log_has_since("Cannot load the state", g_sk.load_mark)) { std::fprintf(stderr, "[soak] FAIL: the load was refused\n"); fail(5, "soak: load refused"); }
            if (log_has_since("savestate: State loaded", g_sk.load_mark)) {
                g_sk.loads++;
                g_sk.phase = SoakPhase::settle;
                g_sk.phase_t = t;
                std::fprintf(stderr, "[soak] cycle %d done: saves %d loads %d\n", g_sk.cycles, g_sk.saves, g_sk.loads);
            } else if (t - g_sk.phase_t > SOAK_WAIT_MS) { std::fprintf(stderr, "[soak] FAIL: the load did not finish in 60 s\n"); fail(4, "soak: load stuck"); }
        }
        return 0;
    case SoakPhase::settle:
        if (t - g_sk.phase_t >= 3000) { g_sk.phase = SoakPhase::play; g_sk.next_cycle += SOAK_CYCLE_MS; }
        return 0;
    default: break;
    }

    // play: a battle is OK pulses; otherwise the cycle when due, otherwise the walk
    if (mode == MODE_BATTLE || mode == MODE_SWIRL) {
        ff7_platform_pad_inject(((t - g_sk.t0) % 250) < 80 ? PAD_OK : 0);
        return 0;
    }
    if (e >= g_sk.next_cycle && mode == MODE_FIELD) { ff7_platform_pad_inject(0); soak_queue_cycle(); return 0; }
    ff7_platform_pad_inject((unsigned short)(PAD_DIRS[(e / 2500) % 4] | ((e % 4000) < 120 ? PAD_OK : 0)));
    return 0;
}

const Step SOAK[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::call, 0, CALL_MS, field_ready, nullptr},
    {Op::call, 0, 12LL * 3600 * 1000, soak_run, nullptr},     // the whole run (its own ready/stuck limits inside)
    {Op::exit, 0, 0, nullptr, nullptr},
};

// ---- the world map (S1c Task 19) ----
// FF7_TEST_M3=worldmap with FF7_QUICKBOOT=continue and a save whose slot 1 starts on the world map (tools/
// run_headless_mac.sh --m3 worldmap takes it from FF7_WORLDMAP_SAVE): the world map is reached and the player given
// control (an entry message is answered with OK), the player walks, the camera turns all the way round (24 s: what is
// in view changes at every heading), then once more looking further ahead, 20 degrees down (the most of the world in
// view; FFNx's camera, analogue controls), the game's menu opens and closes (the map is left and entered again), and the
// player walks once more. The runner switches random battles off (boosters.txt), so leaving the map while walking or
// turning is a failure.
constexpr long long WM_LEG_MS = 2500, WM_TURN_MS = 24000;
constexpr unsigned short WM_DIRS[] = {0x0002, 0x0004, 0x0008, 0x0002};   // down (away from the town the save starts at), left, right, down
constexpr double WM_MOVED = 500;                 // units: a walk of WM_LEG_MS moves the player thousands, noise none
long long g_wm_t0, g_wm_said;
int g_wm_leg = -1;
vector4<int> g_wm_from;
double g_wm_walked;                              // the longest leg of this walk
const vector4<int> *wm_pos() { return ff7_externals.world_player_pos_E04918; }
bool wm_on_map(const char *where) {
    const uint32_t mode = driver_mode();
    if (mode == MODE_WORLDMAP) return true;
    ff7_platform_pad_inject(0);
    const vector4<int> *p = wm_pos();
    std::fprintf(stderr, "[m3-test] world map: left it %s: mode %u, location (map id) %d, field %d, last at (%d, %d)\n", where, mode, location(),
                 (int)*common_externals.current_field_id, p ? p->x : 0, p ? p->z : 0);
    return false;
}
int wm_ready() {   // 3 s on the map with the player placed
    if (!wm_on_map("while starting")) return -1;
    const vector4<int> *p = wm_pos();
    const long long t = now_ms();
    if (!g_wm_t0) g_wm_t0 = t;
    if (t - g_wm_t0 < 3000 || !p || (!p->x && !p->z)) return 0;
    if (!*ff7_externals.world_is_control_enabled_DE6B5C) {   // the map's own script holds the player (a message, an entry scene)
        if (t - g_wm_said >= 3000) {
            g_wm_said = t;
            std::fprintf(stderr, "[m3-test] world map: no control yet after %lld ms at (%d, %d, %d), entity model %d; pressing OK\n", t - g_wm_t0,
                         p->x, p->y, p->z, ff7_externals.world_get_player_model_id());
        }
        ff7_platform_pad_inject(((t - g_wm_t0) % 1000) < 200 ? PAD_OK : 0);
        return 0;
    }
    ff7_platform_pad_inject(0);
    std::fprintf(stderr, "[m3-test] world map: mode %u, map type %d, progress %d, player at (%d, %d, %d)\n", driver_mode(),
                 *ff7_externals.world_map_type_E045E8, *ff7_externals.world_progress_E28CB4, p->x, p->y, p->z);
    g_wm_t0 = 0;
    return 1;
}
int wm_walk() {
    if (!wm_on_map("while walking")) return -1;
    const long long t = now_ms();
    if (!g_wm_t0) { g_wm_t0 = t; g_wm_leg = -1; g_wm_walked = 0; }
    const int leg = (int)((t - g_wm_t0) / WM_LEG_MS);
    const vector4<int> p = *wm_pos();
    if (leg != g_wm_leg) {
        if (g_wm_leg >= 0) {
            const double dx = p.x - g_wm_from.x, dz = p.z - g_wm_from.z, d = std::sqrt(dx * dx + dz * dz);
            std::fprintf(stderr, "[m3-test] world map: walked 0x%04X: (%d, %d) -> (%d, %d), %.0f units (the game's keys 0x%X, control %d)\n",
                         WM_DIRS[g_wm_leg], g_wm_from.x, g_wm_from.z, p.x, p.z, d, ff7_externals.world_get_current_key_input_status(),
                         (int)*ff7_externals.world_is_control_enabled_DE6B5C);
            if (d > g_wm_walked) g_wm_walked = d;
        }
        g_wm_leg = leg;
        g_wm_from = p;
    }
    if (leg >= 4) {
        ff7_platform_pad_inject(0);
        g_wm_t0 = 0;
        if (g_wm_walked >= WM_MOVED) return 1;
        std::fprintf(stderr, "[m3-test] world map: the player did not walk (longest leg %.0f units)\n", g_wm_walked);
        return -1;
    }
    ff7_platform_pad_inject(WM_DIRS[leg]);
    return 0;
}
float g_wm_pitch;                                // FFNx's camera's angle down before the far turn
int wm_look_far() { g_wm_pitch = ff7::world::camera.localTargetRotation.x; ff7::world::camera.localTargetRotation.x = -160.0f; return 1; }
int wm_look_down() { ff7::world::camera.localTargetRotation.x = g_wm_pitch; return 1; }
int wm_turn() {   // FFNx's camera (analogue controls) follows its own target, the game's its front angle: both are turned
    if (!wm_on_map("while turning")) return -1;
    const long long t = now_ms();
    static double from;
    if (!g_wm_t0) { g_wm_t0 = g_wm_said = t; from = ff7::world::camera.localTargetRotation.y; }
    const double deg = 360.0 * (double)(t - g_wm_t0) / WM_TURN_MS;
    ff7::world::camera.localTargetRotation.y = (float)std::remainder(from + deg, 360.0);
    if (!enable_analogue_controls) *ff7_externals.world_camera_front_DFC484 = (int)(deg * 4096 / 360) & 4095;
    if (t - g_wm_said >= 3000) {
        g_wm_said = t;
        std::fprintf(stderr, "[m3-test] world map: camera turned %.0f degrees (the game's angle %d of 4096; FFNx's camera %.0f down)\n", deg,
                     *ff7_externals.world_camera_rotation_y_DFC474, 180.0 + ff7::world::camera.rotationOffset.x);
    }
    if (deg < 360) return 0;
    g_wm_t0 = 0;
    return 1;
}
int wm_menu_closed() {   // the back button, a slow press a second (the menu fades in first), until the map is back
    const long long t = now_ms();
    if (!g_wm_t0) g_wm_t0 = t;
    if (driver_mode() == MODE_WORLDMAP) { ff7_platform_pad_inject(0); g_wm_t0 = 0; return 1; }
    ff7_platform_pad_inject((t - g_wm_t0) % 1000 < 400 ? 0 : (t - g_wm_t0) % 1000 < 800 ? PAD_BACK_B : 0);
    return 0;
}
const Step WORLDMAP[] = {
    {Op::wait_mode, MODE_WORLDMAP, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::expect_log, 0, 0, nullptr, "quickboot: continue"},
    {Op::call, 0, 60000, wm_ready, nullptr},
    {Op::call, 0, 30000, wm_walk, nullptr},
    {Op::call, 0, 60000, wm_turn, nullptr},
    {Op::call, 0, CALL_MS, wm_look_far, nullptr},
    {Op::call, 0, 60000, wm_turn, nullptr},
    {Op::call, 0, CALL_MS, wm_look_down, nullptr},
    {Op::press, PAD_MENU_Y, 300, nullptr, nullptr},
    {Op::wait_mode, MODE_MENU, 20000, nullptr, nullptr},
    {Op::press, 0, 1500, nullptr, nullptr},
    {Op::call, 0, 40000, wm_menu_closed, nullptr},
    {Op::call, 0, 60000, wm_ready, nullptr},
    {Op::call, 0, 30000, wm_walk, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// ---- the world map left and entered again (S1c Task 28) ----
// FF7_TEST_M3=worldmap_return, with worldmap's save: a mod's world mesh stays loaded between visits (FF7_WORLDMESH_KEEP), so the
// map is left and entered in the ways the game has, by the game's own code: into the town the save starts beside (walked in) and
// out through that field's own gateway; a random battle, won; a save state made on the map, loaded in the town and on the map;
// a later story moment (the savemap's, as a field would set it); and out of the town onto the snow map (the field's map jump, with
// the snow map's entry). The menu does not leave the map. Each visit stands still for STAND_MS, so that FF7_PERF's windows can be
// compared, and says what is in memory.
constexpr long long STAND_MS = 12000;
constexpr int WM_ENTRIES = 64, WM_SNOW_ENTRY = 0x3C;   // field numbers under 64 are places on the world map (0x74DB8C: from 0x3C on the snow map)
int g_visits;
const char *g_way = "the save";
int wv_stand() {
    if (!wm_on_map("while standing")) return -1;
    if (!g_wm_t0) g_wm_t0 = now_ms();
    if (now_ms() - g_wm_t0 < STAND_MS) return 0;
    g_wm_t0 = 0;
    int fr = -1, used = -1, thr = -1;
    ff7_platform_stats(&fr, &used, &thr);
#ifdef __APPLE__
    malloc_statistics_t st;                      // malloc's blocks: the footprint above moves with what macOS compresses
    malloc_zone_statistics(nullptr, &st);
    used = (int)(st.size_in_use >> 20);
#endif
    const vector4<int> *p = wm_pos();
    std::fprintf(stderr, "[m3-test] world visit %d (from %s): map type %d, progress %d, at (%d, %d), %d MB in use, %u bgfx textures\n", ++g_visits, g_way,
                 *ff7_externals.world_map_type_E045E8, *ff7_externals.world_progress_E28CB4, p->x, p->z, used, (unsigned)bgfx::getStats()->numTextures);
    return 1;
}
int wv_into_town() {   // up, where the town is; a step aside now and then
    const uint32_t mode = driver_mode();
    const long long t = now_ms();
    if (!g_wm_t0) g_wm_t0 = t;
    if (mode == MODE_FIELD) { ff7_platform_pad_inject(0); g_wm_t0 = 0; std::fprintf(stderr, "[m3-test] world map: walked into field %d\n", (int)*common_externals.current_field_id); return 1; }
    ff7_platform_pad_inject(mode != MODE_WORLDMAP ? 0 : (t - g_wm_t0) % 5000 < 4000 ? 0x0001 : (t - g_wm_t0) % 10000 < 5000 ? 0x0004 : 0x0008);
    return 0;
}
int wv_settled() {   // 3 s in the field
    if (driver_mode() != MODE_FIELD) return -1;
    if (!g_wm_t0) g_wm_t0 = now_ms();
    if (now_ms() - g_wm_t0 < 3000) return 0;
    g_wm_t0 = 0;
    return 1;
}
int wv_jump(int entry) {   // jump_gateway's map jump, to a place on the world map
    field_trigger_header *h = (field_trigger_header *)*ff7_externals.field_triggers_header;
    uint8_t *obj = (uint8_t *)(ff7_modules_global_object *)*ff7_externals.field_global_object_ptr;
    if (!h || !obj) return -1;
    for (int i = 0; i < 12; i++) {
        const field_gateway &g = h->gateways[i];
        if (g.field_id <= 0 || g.field_id >= WM_ENTRIES) continue;
        obj[1] = 1;
        *(uint16_t *)(obj + 0x26) = 0;
        *(uint16_t *)(obj + 2) = (uint16_t)(entry ? entry : g.field_id);
        *(uint16_t *)(obj + 4) = (uint16_t)g.destination_vertex.x;
        *(uint16_t *)(obj + 6) = (uint16_t)g.destination_vertex.y;
        *(uint16_t *)(obj + 0x22) = (uint16_t)g.destination_vertex.z;
        *(uint16_t *)(obj + 0x24) = g.unknown[0];
        std::fprintf(stderr, "[m3-test] world map: out of field %d through its gateway %d to place %d\n", (int)*common_externals.current_field_id, i, entry ? entry : g.field_id);
        return 1;
    }
    std::fprintf(stderr, "[m3-test] world map: field %d has no gateway to the world map\n", (int)*common_externals.current_field_id);
    return -1;
}
int wv_out() { g_way = "a town"; return wv_jump(0); }
int wv_out_snow() { g_way = "a town, onto another map"; return wv_jump(WM_SNOW_ENTRY); }
int wv_out_later() {   // the savemap's main progress (bank 1, 0x00): late in the story
    *(uint16_t *)((uint8_t *)ff7_externals.savemap + 0xBA4) = 1700;
    g_way = "a town, later in the story";
    return wv_jump(0);
}
int wv_out_moment() {   // the next moment of the same story step: a mod may have another file for it (a Conditional folder)
    uint16_t *moment = (uint16_t *)((uint8_t *)ff7_externals.savemap + 0xBA4);
    std::fprintf(stderr, "[m3-test] world map: the story's moment %u -> %u\n", *moment, *moment + 1);
    ++*moment;
    g_way = "a town, a moment later";
    return wv_jump(0);
}
int wv_menu() { g_way = "the menu"; return 1; }
int wv_state() { g_way = "a save state"; return ss_load(); }
int wv_menu_save() { ff7_savestate_request(0, "2"); return 1; }   // the menu lies over the map, which is not left
int wv_menu_state() { g_way = "a save state of the menu"; ff7_savestate_request(1, "2"); return 1; }
// The legs are short: the walk counts towards the next battle all the same, and the battle leaves the player a few hundred
// units from where the fight began. Four seconds each way left him thousands of units off, from where up misses the town.
constexpr long long FIGHT_LEG_MS = 250;
constexpr int WM_BACK = 120, WM_LOST = 6000;     // units: near enough to where the fight began (one step in these runs), and never this far
constexpr int WM_SAME = 240;                     // units, two steps: a battle gives the player back where it took him (0 in all of 7 battles; one step could fall between)
vector4<int> g_fight_from;                       // where the fight began: the first leg
vector4<int> g_battle_at;                        // where the player stood when the battle began
int wv_fight() {   // left and right with random battles on, until one starts
    const uint32_t mode = driver_mode();
    const long long t = now_ms();
    if (!g_wm_t0) { g_wm_t0 = t; g_fight_from = *wm_pos(); g_way = "a battle"; gamehacks.companionSetBattles(true); }
    if (mode == MODE_SWIRL || mode == MODE_BATTLE) {
        ff7_platform_pad_inject(0);
        g_wm_t0 = 0;
        gamehacks.companionSetBattles(false);
        g_battle_at = *wm_pos();
        std::fprintf(stderr, "[m3-test] world map: a battle starts at (%d, %d)\n", g_battle_at.x, g_battle_at.z);
        if (const char *mb = std::getenv("FF7_TEST_HEAP_MB")) {   // the battle's mods take 150 MB of it (src/host/ff7_headless_main.c)
            setenv("FF7_TEST_HEAP_MB", std::to_string(std::atoi(mb) - 150).c_str(), 1);
            std::fprintf(stderr, "[m3-test] FF7_TEST_HEAP_MB: 150 MB less from here on\n");
        }
        return 1;
    }
    ff7_platform_pad_inject((t - g_wm_t0) % (2 * FIGHT_LEG_MS) < FIGHT_LEG_MS ? 0x0004 : 0x0008);
    return 0;
}
int wv_same_place() {   // before any step: the return from the battle put the player where it began
    if (!wm_on_map("after the battle")) return -1;
    const vector4<int> *p = wm_pos();
    const int dx = p->x - g_battle_at.x, dz = p->z - g_battle_at.z;
    const bool same = std::abs(dx) <= WM_SAME && std::abs(dz) <= WM_SAME;
    std::fprintf(stderr, "[m3-test] world map: after the battle the player is (%d, %d) units from where it began%s\n", dx, dz, same ? "" : ": another place");
    return same ? 1 : -1;
}
int wv_walk_back() {   // to where the fight began, by the coordinates: right is where x grows (the map is seen from the south)
    if (!wm_on_map("while walking back")) return -1;
    const vector4<int> *p = wm_pos();
    const int dx = g_fight_from.x - p->x, dz = g_fight_from.z - p->z;
    static int start;
    if (!g_wm_t0) { g_wm_t0 = now_ms(); start = dx; }
    if (std::abs(dx) > WM_LOST || std::abs(dz) > WM_LOST) {
        ff7_platform_pad_inject(0);
        std::fprintf(stderr, "[m3-test] world map: (%d, %d) from where the fight began, and not on the way back\n", -dx, -dz);
        return -1;
    }
    if (std::abs(dx) > WM_BACK || std::abs(dz) > WM_BACK) {
        ff7_platform_pad_inject(std::abs(dx) > WM_BACK ? (dx > 0 ? 0x0008 : 0x0004) : (dz > 0 ? 0x0002 : 0x0001));
        return 0;
    }
    ff7_platform_pad_inject(0);
    g_wm_t0 = 0;
    std::fprintf(stderr, "[m3-test] world map: walked back %d units, to (%d, %d) from where the fight began\n", start, -dx, -dz);
    return 1;
}
int wv_win() {   // OK through the battle and its spoils
    if (driver_mode() == MODE_WORLDMAP) {
        ff7_platform_pad_inject(0);
        g_ok_t0 = 0;
        std::fprintf(stderr, "[m3-test] world map: the battle is over\n");
        return 1;
    }
    if (!g_ok_t0) g_ok_t0 = now_ms();
    ff7_platform_pad_inject((now_ms() - g_ok_t0) % 250 < 80 ? PAD_OK : 0);
    return 0;
}
#define WV_MAP {Op::wait_mode, MODE_WORLDMAP, 60000, nullptr, nullptr}, {Op::call, 0, 60000, wm_ready, nullptr}, {Op::call, 0, 30000, wv_stand, nullptr}
#define WV_INTO(then) {Op::call, 0, 60000, wv_into_town, nullptr}, {Op::call, 0, 20000, wv_settled, nullptr}, {Op::call, 0, CALL_MS, then, nullptr}
#define WV_TOWN(then) WV_INTO(then), WV_MAP
const Step WORLDMAP_RETURN[] = {
    {Op::wait_mode, MODE_WORLDMAP, BOOT_TO_FIELD_MS, nullptr, nullptr},
    WV_MAP,
    {Op::call, 0, CALL_MS, wv_menu, nullptr},
    {Op::press, PAD_MENU_Y, 300, nullptr, nullptr},
    {Op::wait_mode, MODE_MENU, 20000, nullptr, nullptr},
    {Op::press, 0, 1500, nullptr, nullptr},
    {Op::call, 0, CALL_MS, wv_menu_save, nullptr},
    {Op::press, 0, 3000, nullptr, nullptr},
    {Op::call, 0, 40000, wm_menu_closed, nullptr},
    WV_MAP,
    {Op::call, 0, CALL_MS, ss_save, nullptr},
    {Op::press, 0, 3000, nullptr, nullptr},
    WV_INTO(wv_menu_state), {Op::wait_mode, MODE_MENU, 20000, nullptr, nullptr}, {Op::press, 0, 1500, nullptr, nullptr},
    {Op::call, 0, 40000, wm_menu_closed, nullptr}, WV_MAP,
    WV_TOWN(wv_state),
    WV_TOWN(wv_out),
    {Op::call, 0, 180000, wv_fight, nullptr}, {Op::call, 0, 180000, wv_win, nullptr}, WV_MAP, {Op::call, 0, CALL_MS, wv_same_place, nullptr}, {Op::call, 0, 20000, wv_walk_back, nullptr},
    WV_TOWN(wv_out), WV_TOWN(wv_out), WV_TOWN(wv_out_moment), WV_TOWN(wv_out), WV_TOWN(wv_out), WV_TOWN(wv_out),
    WV_TOWN(wv_out_later), WV_TOWN(wv_out),
    {Op::call, 0, CALL_MS, wv_state, nullptr}, WV_MAP,          // the earlier story step's state, loaded on the map itself
    WV_TOWN(wv_out_snow),
    {Op::call, 0, CALL_MS, wv_state, nullptr}, WV_MAP,          // and on the other map
    {Op::exit, 0, 0, nullptr, nullptr},
};

// FF7_TEST_M3=worldmap_battle (S1c Task 35), with worldmap's save: two random battles, fought to their end with OK presses. The
// runner turns the battle enhancement on (boosters.txt), so that the party does not lose to what it happens to meet.
const Step WORLDMAP_BATTLE[] = {
    {Op::wait_mode, MODE_WORLDMAP, BOOT_TO_FIELD_MS, nullptr, nullptr},
    WV_MAP,
    {Op::call, 0, 180000, wv_fight, nullptr}, {Op::call, 0, 180000, wv_win, nullptr}, WV_MAP, {Op::call, 0, CALL_MS, wv_same_place, nullptr},
    {Op::call, 0, 180000, wv_fight, nullptr}, {Op::call, 0, 180000, wv_win, nullptr}, WV_MAP, {Op::call, 0, CALL_MS, wv_same_place, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// ---- a battle's clock left held (upstream 2.0.48, #108) ----
// FF7_TEST_M3=worldmap_clock, with worldmap's save: in a random battle the clock is held as a battle script holds it (the byte and
// the flag; its own script would let go some seconds later), the game is reset to its title in the middle of it, the save is
// continued and the next battle's gauges must move. FF7_WORLDMAP_PROFILE can name a mod that changed the set-up's call.
constexpr uint32_t BC_HOLD = 0xBFCDF0, BC_FLAGS = 0xBF2E08, BC_RECORDS = 0x9A8B14, BC_STRIDE = 0x44;
uint8_t bc_hold() { return *gva_ptr<volatile uint8_t>(BC_HOLD); }
unsigned bc_flags() { return *gva_ptr<volatile uint16_t>(BC_FLAGS); }
int bc_moving(long long limit, const char *what) {   // the ten actors' gauges (the first word of each record): 1 five changes, -1 none in `limit` ms
    static uint16_t last[10];
    static int changes;
    if (driver_mode() != MODE_BATTLE) return -1;
    const bool first = !g_wm_t0;
    if (first) { g_wm_t0 = now_ms(); changes = 0; }
    for (int i = 0; i < 10; i++) {
        const uint16_t v = *gva_ptr<volatile uint16_t>(BC_RECORDS + BC_STRIDE * i);
        if (!first && v != last[i]) changes++;
        last[i] = v;
    }
    const long long t = now_ms() - g_wm_t0;
    if (changes < 5 && t < limit) return 0;
    g_wm_t0 = 0;
    std::fprintf(stderr, "[m3-test] battle clock, %s: %s after %lld ms (hold 0x%02X, flags 0x%04X; gauges %u %u %u, %u %u)\n", what,
                 changes >= 5 ? "the gauges move" : "THE GAUGES STAND STILL", t, bc_hold(), bc_flags(), last[0], last[1], last[2], last[4], last[5]);
    return changes >= 5 ? 1 : -1;
}
int bc_first() { return bc_moving(40000, "the first battle"); }
int bc_next() { return bc_moving(40000, "the next battle"); }
int bc_held() {   // held, the gauges stand still: the test's hold is the real one
    *gva_ptr<volatile uint8_t>(BC_HOLD) = 0x58;
    *gva_ptr<volatile uint16_t>(BC_FLAGS) = (uint16_t)(bc_flags() | 1);
    const int r = bc_moving(5000, "held");
    return r > 0 ? -1 : r < 0 ? 1 : 0;
}
int bc_to_title() {   // the soft reset (FFNx common.cpp), as the pad's shortcut asks for it
    const uint32_t mode = driver_mode();
    if (mode == MODE_MAIN_MENU || mode == MODE_CREDITS) {
        ff7_platform_pad_inject(0);
        std::fprintf(stderr, "[m3-test] battle clock, at the title: hold 0x%02X, flags 0x%04X\n", bc_hold(), bc_flags());
        return 1;
    }
    if (mode == MODE_BATTLE) {   // it goes over the game over picture, which waits for a button; the limiter, and so this script, stands still there
        ff7_do_reset = 1;
        ff7_platform_pad_inject(PAD_OK);
    }
    return 0;
}
int bc_continue() {   // the title's Continue, the save file, its first slot (as quickboot.cpp's)
    const long long t = now_ms();
    const uint32_t mode = driver_mode();
    if (mode != g_ng_mode) { g_ng_mode = mode; g_ng_mode_since = t; ff7_platform_pad_inject(0); }
    if (mode == MODE_WORLDMAP) { g_ng_ok_pressed = false; g_ok_t0 = 0; return 1; }
    if (mode == MODE_CREDITS && t - g_ng_mode_since > 300) ng_press(PAD_START, t, 250);
    if (mode != MODE_MAIN_MENU || t - g_ng_mode_since < 800) return 0;
    if (g_ng_ok_pressed) ng_press(PAD_OK, t, 600);
    else if (*gva_ptr<volatile uint8_t>(TITLE_CURSOR) != 1) ng_press(PAD_UP, t, 300);
    else if (t - g_ng_last_press >= 300) { ng_press(PAD_OK, t, 0); g_ng_ok_pressed = true; }
    else ff7_platform_pad_inject(0);
    return 0;
}
// FF7_TEST_M3=worldmap_battle_res, with worldmap's save (tools/nx/check_battle_res.py): a random battle, left for the title after some seconds
// in it, in which FF7_TEST_DOCK_FRAMES can dock and undock.
int br_stay() {
    if (driver_mode() != MODE_BATTLE) return -1;
    if (!g_wm_t0) g_wm_t0 = now_ms();
    if (now_ms() - g_wm_t0 < 8000) return 0;
    g_wm_t0 = 0;
    return 1;
}
const Step WORLDMAP_BATTLE_RES[] = {
    {Op::wait_mode, MODE_WORLDMAP, BOOT_TO_FIELD_MS, nullptr, nullptr},
    WV_MAP,
    {Op::call, 0, 180000, wv_fight, nullptr}, {Op::wait_mode, MODE_BATTLE, 60000, nullptr, nullptr},
    {Op::call, 0, 60000, br_stay, nullptr},
    {Op::call, 0, 60000, bc_to_title, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};

const Step WORLDMAP_CLOCK[] = {
    {Op::wait_mode, MODE_WORLDMAP, BOOT_TO_FIELD_MS, nullptr, nullptr},
    WV_MAP,
    {Op::call, 0, 180000, wv_fight, nullptr}, {Op::wait_mode, MODE_BATTLE, 60000, nullptr, nullptr},
    {Op::call, 0, 60000, bc_first, nullptr},
    {Op::call, 0, 60000, bc_held, nullptr},
    {Op::call, 0, 60000, bc_to_title, nullptr},
    {Op::call, 0, 120000, bc_continue, nullptr},
    WV_MAP,
    {Op::call, 0, 180000, wv_fight, nullptr}, {Op::wait_mode, MODE_BATTLE, 60000, nullptr, nullptr},
    {Op::call, 0, 60000, bc_next, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// ---- the battle camera after a load (upstream 2.0.64) ----
// tools/run_headless_mac.sh --m3 worldmap_camera, with worldmap's save, a pair in one run directory: run 1 holds the clock of a
// random battle (nobody acts, the camera rests), notes the formation's own view, turns the camera and moves it closer with the right
// stick and a trigger, and saves slot 1; run 2, a fresh start with its memory elsewhere, loads it on the world map: the camera must
// rest where it did, and R3 must bring it back to the formation's own view. FFNx's free camera must be on (enable_analogue_controls).
struct CamView { int16_t at[3], to[3]; };
struct CamRecord { CamView now, own; } g_cam_saved;   // at the save, and before the player turned it
CamView g_cam_own;
bool g_cam_have;
extern "C" void ff7_test_hand(const ff7_pad_state *st) __attribute__((weak));   // src/host/ff7_headless_main.c
int cam_hand(short rx, unsigned char trigger, unsigned short buttons, long long ms) {   // the player's hand on the pad for ms
    static long long t0;
    if (!ff7_test_hand) { std::fprintf(stderr, "[m3-test] battle camera: this runner has no hand for the pad\n"); return -1; }
    ff7_pad_state st;
    std::memset(&st, 0, sizeof st);
    const bool over = t0 && now_ms() - t0 >= ms;
    if (!t0) t0 = now_ms();
    if (over) t0 = 0;
    else { st.rx = rx; st.right_trigger = trigger; st.buttons = buttons; }
    ff7_test_hand(&st);
    return over;
}
CamView cam_now() {
    const vector3<short> &p = *ff7_externals.g_battle_camera_position, &f = *ff7_externals.g_battle_camera_focal_point;
    return {{p.x, p.y, p.z}, {f.x, f.y, f.z}};
}
bool cam_near(const CamView &a, const CamView &b) {
    for (int i = 0; i < 3; i++)
        if (std::abs(a.at[i] - b.at[i]) > 2 || std::abs(a.to[i] - b.to[i]) > 2) return false;
    return true;
}
void cam_say(const char *what, const CamView &v) {
    std::fprintf(stderr, "[m3-test] battle camera %s: at (%d, %d, %d), looking at (%d, %d, %d)\n", what, v.at[0], v.at[1], v.at[2], v.to[0], v.to[1], v.to[2]);
}
int cam_save(void *, ff7_ss_writer put, void *buf) { const CamRecord v = {cam_now(), g_cam_own}; return put(buf, &v, sizeof v); }
void cam_restore(void *, const void *d, size_t n) { g_cam_have = n == sizeof g_cam_saved; if (g_cam_have) std::memcpy(&g_cam_saved, d, n); }
const ff7_savestate_hook g_cam_hook = {"m3-test-camera", nullptr, cam_save, nullptr, cam_restore, nullptr};
int cam_rests() {   // the clock held, the camera the same for 3 s
    static CamView last;
    if (driver_mode() != MODE_BATTLE) return -1;
    *gva_ptr<volatile uint8_t>(0xBFCDF0) = 0x58;
    *gva_ptr<volatile uint16_t>(0xBF2E08) |= 1;
    const CamView v = cam_now();
    if (!g_wm_t0 || !cam_near(v, last)) { g_wm_t0 = now_ms(); last = v; }
    if (now_ms() - g_wm_t0 < 3000) return 0;
    g_wm_t0 = 0;
    return 1;
}
int cam_own() {
    const int r = cam_rests();
    if (r > 0) { g_cam_own = cam_now(); cam_say("of the formation", g_cam_own); }
    return r;
}
int cam_turn() { return cam_hand(24000, 255, 0, 1500); }
int cam_at_save() {
    const int r = cam_rests();
    if (r <= 0) return r;
    cam_say("at the save", cam_now());
    if (!cam_near(cam_now(), g_cam_own)) return 1;
    std::fprintf(stderr, "[m3-test] battle camera: the stick did not turn it\n");
    return -1;
}
int cam_loaded() {
    if (log_has("Cannot load the state")) return -1;
    return log_has("savestate: State loaded") ? 1 : 0;
}
int cam_same() {
    const int r = cam_rests();
    if (r <= 0) return r;
    const CamView v = cam_now();
    const bool same = g_cam_have && cam_near(v, g_cam_saved.now);
    cam_say("at the save", g_cam_saved.now);
    cam_say(same ? "after the load, the same" : "after the load, ELSEWHERE", v);
    return same ? 1 : -1;
}
int cam_r3() { return cam_hand(0, 0, 0x0080, 300); }
int cam_back() {
    const int r = cam_rests();
    if (r <= 0) return r;
    const bool same = cam_near(cam_now(), g_cam_saved.own);
    cam_say("of the formation, before the save", g_cam_saved.own);
    cam_say(same ? "after R3, the formation's" : "after R3, NOT THE FORMATION'S", cam_now());
    return same ? 1 : -1;
}
const Step WORLDMAP_CAMERA_SAVE[] = {
    {Op::wait_mode, MODE_WORLDMAP, BOOT_TO_FIELD_MS, nullptr, nullptr},
    WV_MAP,
    {Op::call, 0, 180000, wv_fight, nullptr}, {Op::wait_mode, MODE_BATTLE, 60000, nullptr, nullptr},
    {Op::press, 0, 8000, nullptr, nullptr},          // the battle's opening flight
    {Op::call, 0, 60000, cam_own, nullptr}, {Op::call, 0, CALL_MS, cam_turn, nullptr}, {Op::call, 0, 60000, cam_at_save, nullptr},
    {Op::call, 0, CALL_MS, shims_in_battle, nullptr},
    {Op::call, 0, CALL_MS, ss_save, nullptr},
    {Op::expect_log, 0, SS_SAVE_MS, nullptr, "savestate: State saved"},
    {Op::exit, 0, 0, nullptr, nullptr},
};
const Step WORLDMAP_CAMERA_LOAD[] = {
    {Op::wait_mode, MODE_WORLDMAP, BOOT_TO_FIELD_MS, nullptr, nullptr},
    WV_MAP,
    {Op::call, 0, CALL_MS, ss_load, nullptr}, {Op::call, 0, SS_LOAD_MS, cam_loaded, nullptr},
    {Op::wait_mode, MODE_BATTLE, 20000, nullptr, nullptr},
    {Op::call, 0, 60000, cam_same, nullptr}, {Op::call, 0, CALL_MS, cam_r3, nullptr}, {Op::call, 0, 60000, cam_back, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// tools/run_headless_mac.sh --m3 worldmap_camera_setting: the same with the launcher's "Analog stick" off or on (FFNx's free camera is
// in the game only with it), four runs: off saves; off loads that state; on loads it, turns the camera, takes it back with R3, turns it
// again and saves; off is refused that one, which names functions of FFNx's that this run has not made, and the game goes on.
CamView cam_formation() {   // the battle's formation camera, to which the game brings the camera back after each action
    const auto &f = ff7_externals.formation_camera[*ff7_externals.curr_formation_camera_idx];
    return {{f.position.x, f.position.y, f.position.z}, {f.focal_point.x, f.focal_point.y, f.focal_point.z}};
}
int cam_unturned() {
    const int r = cam_rests();
    if (r <= 0) return r;
    if (g_cam_have) g_cam_own = g_cam_saved.own;
    const bool same = cam_near(cam_now(), g_cam_own) && cam_near(cam_formation(), g_cam_own);
    cam_say("of the formation, before the save", g_cam_own);
    cam_say("the game brings back", cam_formation());
    cam_say(same ? "with the stick off, the formation's" : "with the stick off, NOT THE FORMATION'S", cam_now());
    return same ? 1 : -1;
}
int cam_turned() {
    const int r = cam_rests();
    if (r <= 0) return r;
    g_cam_own = g_cam_saved.own;
    const bool turned = !cam_near(cam_now(), g_cam_own);
    cam_say(turned ? "turned by the stick" : "NOT TURNED BY THE STICK", cam_now());
    return turned ? 1 : -1;
}
int cam_refused() {
    if (log_has("savestate: State loaded")) { std::fprintf(stderr, "[m3-test] battle camera: the state was loaded\n"); return -1; }
    return log_has("Cannot load the state: it calls a host function this run does not know") ? 1 : 0;
}
#define CAM_SAVE {Op::call, 0, CALL_MS, ss_save, nullptr}, {Op::expect_log, 0, SS_SAVE_MS, nullptr, "savestate: State saved"}
const Step WORLDMAP_CAMERA_OFF_SAVE[] = {
    {Op::wait_mode, MODE_WORLDMAP, BOOT_TO_FIELD_MS, nullptr, nullptr},
    WV_MAP,
    {Op::call, 0, 180000, wv_fight, nullptr}, {Op::wait_mode, MODE_BATTLE, 60000, nullptr, nullptr},
    {Op::press, 0, 8000, nullptr, nullptr},
    {Op::call, 0, 60000, cam_own, nullptr}, {Op::call, 0, CALL_MS, cam_turn, nullptr}, {Op::call, 0, 60000, cam_unturned, nullptr},
    CAM_SAVE,
    {Op::exit, 0, 0, nullptr, nullptr},
};
const Step WORLDMAP_CAMERA_ON[] = {
    {Op::wait_mode, MODE_WORLDMAP, BOOT_TO_FIELD_MS, nullptr, nullptr},
    WV_MAP,
    {Op::call, 0, CALL_MS, ss_load, nullptr}, {Op::call, 0, SS_LOAD_MS, cam_loaded, nullptr},
    {Op::wait_mode, MODE_BATTLE, 20000, nullptr, nullptr},
    {Op::call, 0, 60000, cam_same, nullptr}, {Op::call, 0, CALL_MS, cam_turn, nullptr}, {Op::call, 0, 60000, cam_turned, nullptr},
    {Op::call, 0, CALL_MS, cam_r3, nullptr}, {Op::call, 0, 60000, cam_back, nullptr},
    {Op::call, 0, CALL_MS, cam_turn, nullptr}, {Op::call, 0, 60000, cam_at_save, nullptr}, CAM_SAVE,
    {Op::exit, 0, 0, nullptr, nullptr},
};
const Step WORLDMAP_CAMERA_OFF_LOAD[] = {
    {Op::wait_mode, MODE_WORLDMAP, BOOT_TO_FIELD_MS, nullptr, nullptr},
    WV_MAP,
    {Op::call, 0, CALL_MS, ss_load, nullptr}, {Op::call, 0, SS_LOAD_MS, cam_loaded, nullptr},
    {Op::wait_mode, MODE_BATTLE, 20000, nullptr, nullptr},
    {Op::call, 0, 60000, cam_unturned, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};
const Step WORLDMAP_CAMERA_OFF_REFUSED[] = {
    {Op::wait_mode, MODE_WORLDMAP, BOOT_TO_FIELD_MS, nullptr, nullptr},
    WV_MAP,
    {Op::call, 0, CALL_MS, ss_load, nullptr}, {Op::call, 0, SS_LOAD_MS, cam_refused, nullptr},
    {Op::press, 0, 2000, nullptr, nullptr}, WV_MAP,
    {Op::exit, 0, 0, nullptr, nullptr},
};

// ---- the facing a field script reads (upstream 2.0.68, #154) ----
// FF7_TEST_M3=getdir: the game's own GETDIR (0x61849A, through FFNx's hook of its call) for every facing, in the first field and
// with the name of the ice floes' field, of games_1 and of a name that only begins like it. Four bytes of the running script and
// the fields it writes are borrowed for the call and put back.
int getdir_all() {
    uint8_t *script = (uint8_t *)(byte *)*ff7_externals.field_script_ptr, *models = gva_ptr<uint8_t>(0xCBFB70);
    char *name = get_current_field_name();
    const byte id = *ff7_externals.current_entity_id;
    const uint16_t pos = gva_ptr<uint16_t>(0xCC0CF8)[id];
    int ent = 0;
    while (ent < 64 && models[ent] == 0xFF) ent++;
    if (!script || !name || ent == 64) return 0;
    uint8_t *dir = gva_ptr<uint8_t>(*gva_ptr<uint32_t>(0xCC0B60)) + 0x88 * models[ent] + 0x38, *out = gva_ptr<uint8_t>(0xDC08DC) + 0xFF;
    uint8_t was[4];
    char had[16];
    std::memcpy(was, script + pos, 4);
    std::memcpy(had, name, sizeof had);
    const uint8_t was_dir = *dir, was_out = *out;
    const uint8_t op[4] = {0xB7, 0x01, (uint8_t)ent, 0xFF};   // into bank 1, place 255
    std::memcpy(script + pos, op, 4);
    int wrong = 0;
    for (const char *f : {(const char *)had, "hyou5_2", "games_1", "hyou5_1"}) {
        std::memcpy(name, f, sizeof had > std::strlen(f) + 1 ? std::strlen(f) + 1 : sizeof had);
        const bool quarters = !std::strcmp(f, "hyou5_2") || !std::strcmp(f, "games_1");
        int bad = 0;
        for (int d = 0; d < 256; d++) {
            *dir = (uint8_t)d;
            *out = 0x55;
            gva_ptr<uint16_t>(0xCC0CF8)[id] = pos;
            guest::gfn<int()>::from_va(0x61849A)();
            int want = d;
            if (quarters) want = d < 32 || d >= 224 ? 0 : d < 96 ? 64 : d < 160 ? 128 : 192;
            if (*out != want && bad++ < 3) std::fprintf(stderr, "[m3-test] getdir: field %.9s, facing %d reads %d, not %d\n", f, d, *out, want);
        }
        std::fprintf(stderr, "[m3-test] getdir: field %.9s: %d of 256 facings read wrong (%s)\n", f, bad, quarters ? "quarter turns" : "as they are");
        wrong += bad;
    }
    gva_ptr<uint16_t>(0xCC0CF8)[id] = pos;
    std::memcpy(name, had, sizeof had);
    std::memcpy(script + pos, was, 4);
    *dir = was_dir;
    *out = was_out;
    return wrong ? -1 : 1;
}
const Step GETDIR_FACINGS[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::call, 0, CALL_MS, field_ready, nullptr},
    {Op::expect_log, 0, QUICKBOOT_MS, nullptr, "quickboot: in the field after"},
    {Op::call, 0, CALL_MS, getdir_all, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// ---- a save whose disc number is wrong, at a movie (upstream 2.0.74, #163) ----
// FF7_TEST_M3=movie_disc: in the first field, the field's movie call as PMVIE asks for it (the field object at 0xCC0D88: +1 = 3,
// +2 the movie, +0x26 = 0; the field loop opens it and sets +0x26 to 2), with the savemap's disc and story moment of each row. The
// rows that are left alone come first; then #163's, which ran off the end of disc 3's list, and a late save on disc 1.
struct DiscCase { int disc, moment, field, movie, want; const char *what; };
constexpr DiscCase DISC_CASES[] = {
    {1, 538, 0, 0x2D, 1, "the right disc"},
    {3, 538, 95, 0x15, 3, "the developers' room blackbg3"},
    {3, 538, 99, 0x15, 3, "the developers' room blackbg7"},
    {2, 675, 0, 0x14, 2, "the change to disc 2"},
    {1, 675, 0, 0x14, 1, "the change to disc 2, before it"},
    {2, 1620, 0, 0x15, 2, "the change to disc 3"},
    {3, 1620, 0, 0x15, 3, "the change to disc 3, after it"},
    {3, 538, 0, 0x05, 3, "a movie every disc has"},
    {3, 538, 0, 0x2D, 1, "#163: the rocket in Cid's flashback on disc 3"},
    {1, 1999, 0, 0x14, 3, "the last story moment on disc 1"},
};
int movie_discs() {
    static size_t i;
    static bool asked;
    static uint16_t was_field, was_moment;
    static uint8_t was_disc;
    uint8_t *obj = gva_ptr<uint8_t>(0xCC0D88);
    uint8_t &disc = *gva_ptr<uint8_t>(0xDC0BDC);
    uint16_t &moment = *gva_ptr<uint16_t>(0xDC08DC), &field = *gva_ptr<uint16_t>(0xCC15D0);
    const DiscCase &c = DISC_CASES[i];
    if (!asked) {
        if (obj[1] || *(uint16_t *)(obj + 0x26)) return 0;      // the field's own request
        was_field = field; was_moment = moment; was_disc = disc;
        if (c.field) field = (uint16_t)c.field;
        disc = (uint8_t)c.disc; moment = (uint16_t)c.moment;
        *(uint16_t *)(obj + 2) = (uint16_t)c.movie;
        obj[1] = 3;
        std::fprintf(stderr, "[m3-test] movie disc: %s: disc %d, moment %d, movie 0x%02X\n", c.what, c.disc, c.moment, c.movie);
        asked = true;
        return 0;
    }
    if (*(uint16_t *)(obj + 0x26) != 2) return 0;               // not opened yet
    const int now = disc;
    obj[1] = 0; *(uint16_t *)(obj + 0x26) = 0;
    ff7_release_movie_objects();
    field = was_field; moment = was_moment; disc = was_disc;
    asked = false;
    std::fprintf(stderr, "[m3-test] movie disc: %s: disc %d afterwards%s\n", c.what, now, now == c.want ? "" : ", WRONG");
    if (now != c.want) return -1;
    return ++i == sizeof DISC_CASES / sizeof DISC_CASES[0] ? 1 : 0;
}
const Step MOVIE_DISC[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::call, 0, CALL_MS, field_ready, nullptr},
    {Op::expect_log, 0, QUICKBOOT_MS, nullptr, "quickboot: in the field after"},
    {Op::call, 0, 60000, movie_discs, nullptr},
    {Op::press, 0, 2000, nullptr, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// ---- auto battle (upstream 2.0.72, #161) ----
// FF7_TEST_M3=worldmap_auto, with worldmap's save: auto battle in the game's own battle menu. The player's hand is the headless
// runner's (ff7_test_hand: what the hardware would say), never an injected press; what the game reads is read as it reads it.
extern "C" void ff7_boosters_command(int cmd);
extern "C" double ff7_booster_speed_x();
extern "C" int ff7_booster_auto;
extern "C" unsigned short ff7_bm_pressed();
extern "C" void ff7_test_at_press(void (*fn)(void)) __attribute__((weak));
constexpr unsigned short AU_MINUS = 0x0020, AU_PLUS = 0x0010, AU_L = 0x0100, AU_R = 0x0200, AU_UP = 0x0001;
long long g_au_t;                                // the phase's start
int g_au_phase;
int au_window() { return *gva_ptr<volatile int16_t>(0x91EF9C); }
unsigned short au_read() { ff7_pad_state st; std::memset(&st, 0, sizeof st); ff7_platform_pad_state(0, &st); return st.buttons; }
void au_hand(unsigned short b) { ff7_pad_state st; std::memset(&st, 0, sizeof st); st.buttons = b; ff7_test_hand(&st); }
void au_phase(int p) { g_au_phase = p; g_au_t = now_ms(); }
int au_done() { g_au_phase = 0; g_au_t = 0; return 1; }
int au_bad(const char *what) {
    std::fprintf(stderr, "[m3-test] auto battle: WRONG: %s (phase %d, window %d, mode %u, it presses 0x%04X, the game reads 0x%04X)\n", what, g_au_phase,
                 au_window(), driver_mode(), ff7_bm_pressed(), au_read());
    if (ff7_test_hand) au_hand(0);
    return -1;
}
// Every window as it opens: whose, on which command, at whom. A window opens with no button down: a press belongs to the window
// it was made for. False when one was.
bool au_watch() {
    static int was = -1, quiet;
    if (driver_mode() != MODE_BATTLE) { was = -1; return true; }
    const int slot = *gva_ptr<volatile uint8_t>(0xDC3C7C), st = au_window(), now = st < 0 || slot > 2 ? -1 : st << 8 | slot;
    if (now != was) {
        was = now;
        quiet = 3;
        const uint32_t cur = 0xDC20A0 + 0x700 * (slot % 3);
        const unsigned at = *gva_ptr<volatile uint32_t>(cur) * 4 + *gva_ptr<volatile uint32_t>(cur + 4);
        if (now >= 0) std::fprintf(stderr, "[m3-test] auto battle: window %d of member %d (command 0x%02X, target %u, can be aimed at 0x%03X)\n", st, slot,
                                   *gva_ptr<volatile uint8_t>(0xDBA498 + 0x440 * slot + 0x4C + 6 * (at % 16)), *gva_ptr<volatile uint8_t>(0xDC3C9C),
                                   *gva_ptr<volatile uint16_t>(0x9A889A));
    }
    if (quiet > 0 && quiet-- && ff7_bm_pressed()) return false;
    return true;
}
// What a step does in the middle of a press (ff7_test_at_press): 0 until it is done, then what `act` said.
int (*g_au_act)();
int g_au_said;
void au_at_press() { g_au_said = g_au_act(); }
int au_in_press(int (*act)()) {
    static bool asked;
    if (!asked) { asked = true; g_au_said = 0; g_au_act = act; ff7_test_at_press(au_at_press); }
    if (!g_au_said) return au_watch() ? 0 : au_bad("a button into a window that just opened");
    asked = false;
    return g_au_said;
}
int au_seen() { return 1; }
// The party's HP full, once a frame: the script lets the enemies act for a minute, and whatever it meets must not end the first battle on
// the game over picture, where no frame of the script follows. The battle enhancement does that too (boosters.cpp has the three places),
// but fills the Limit gauges, and that battle is for Attack.
void au_party_lives() {
    if (driver_mode() != MODE_BATTLE || !ff7_externals.battle_context) return;
    for (int slot = 0; slot < 3; slot++) {
        battle_actor_vars &a = ff7_externals.battle_context->actor_vars[slot];
        uint16_t *rec = gva_ptr<uint16_t>(0xDBA498 + 0x440 * slot + 0x10);
        if (a.maxHP <= 0 || !rec[1]) continue;
        a.statusMask &= ~1u;
        a.currentHP = a.maxHP;
        rec[0] = rec[1];
        *gva_ptr<uint16_t>(0x9A8B14 + 0x44 * slot + 0x38) = rec[1];
    }
}

int au_off_first() {   // somebody's command menu is open for 4 s and nothing is pressed; then it is switched on
    if (!ff7_test_hand) { std::fprintf(stderr, "[m3-test] auto battle: this runner has no hand for the pad\n"); return -1; }
    if (driver_mode() != MODE_BATTLE) return -1;
    if (ff7_booster_auto || ff7_bm_pressed()) return au_bad("not off at the start");
    if (au_window() < 1) { g_au_t = 0; return 0; }
    if (!g_au_t) g_au_t = now_ms();
    if (au_read()) return au_bad("a button with auto battle off");
    if (now_ms() - g_au_t < 4000) return 0;
    ff7_boosters_command(7);
    std::fprintf(stderr, "[m3-test] auto battle: off for 4 s with a menu open, now %s\n", ff7_booster_auto ? "on" : "STILL OFF");
    return ff7_booster_auto ? au_done() : -1;
}
int au_player() {   // D-pad Up held for 1 s from the middle of a press: only Up is read; 3 s of peace; then it goes on
    const long long t = now_ms() - g_au_t;
    int r;
    switch (g_au_phase) {
    case 0:
        r = au_in_press([] { au_hand(AU_UP); return au_read() == AU_UP ? 1 : au_bad("its button beside the player's"); });
        if (r > 0) au_phase(1);
        return r < 0 ? r : 0;
    case 1:
        if (ff7_bm_pressed() || au_read() != AU_UP) return au_bad("its button beside the player's");
        if (t < 1000) return 0;
        au_hand(0);
        au_phase(2);
        return 0;
    default:
        if (t < 2900) return au_read() ? au_bad("pressed within 3 s of the player") : 0;
        if ((r = au_in_press(au_seen)) <= 0) return r;
        std::fprintf(stderr, "[m3-test] auto battle: the player's Up alone for 1 s, then nothing for %lld ms, then it went on\n", t);
        return au_done();
    }
}
// The hand on the last command of the first column, as the Cursor setting "Memory" can have it; auto battle presses Up, and there the
// player presses OK: what it opens stays the player's.
int au_own_choice() {
    const long long t = now_ms() - g_au_t;
    static int st, at;
    int r;
    switch (g_au_phase) {
    case 0:
        if (au_window() != 1 || driver_mode() != MODE_BATTLE) return 0;
        au_hand(AU_UP);                          // the player's hand: auto battle waits, and the cursor can be put somewhere
        au_phase(1);
        return 0;
    case 1: {
        if (t < 200) return 0;
        au_hand(0);
        if (t < 600) return 0;
        if (au_window() != 1) { au_phase(0); return 0; }
        const int slot = *gva_ptr<volatile uint8_t>(0xDC3C7C) % 3;
        volatile uint32_t *cur = gva_ptr<volatile uint32_t>(0xDC20A0 + 0x700 * slot);
        for (uint32_t i = 1; i < 4; i++) if (*gva_ptr<volatile uint8_t>(0xDBA498 + 0x440 * slot + 0x4C + 6 * i) != 0xFF) { cur[0] = 0; cur[1] = i; }
        if (cur[0] || !cur[1]) return au_bad("no second command to put the hand on");
        au_phase(2);
        return 0; }
    case 2:
        r = au_in_press([] {
            const int slot = *gva_ptr<volatile uint8_t>(0xDC3C7C) % 3;
            const uint32_t row = *gva_ptr<volatile uint32_t>(0xDC20A0 + 0x700 * slot + 4);
            std::fprintf(stderr, "[m3-test] auto battle: it presses 0x%04X at command 0x%02X of member %d; there the player's OK\n", ff7_bm_pressed(),
                         *gva_ptr<volatile uint8_t>(0xDBA498 + 0x440 * slot + 0x4C + 6 * (row % 4)), slot);
            if (ff7_bm_pressed() != AU_UP || !row) return au_bad("not on the way to the first command");
            au_hand(PAD_OK);
            return 1;
        });
        if (r > 0) au_phase(3);
        return r < 0 ? r : 0;
    case 3:
        if (t < 300) return 0;
        au_hand(0);
        st = au_window();
        if (st >= 1 && st <= 3) return au_bad("the player's OK opened nothing");
        au_phase(4);
        return 0;
    case 4:                                      // and the first entry of the list, for its target window
        if (t < 1000) return 0;
        au_hand(t < 1200 ? PAD_OK : 0);
        if (t < 2000) return 0;
        st = au_window();
        at = *gva_ptr<volatile uint8_t>(0xDC3C9C);
        au_phase(5);
        return 0;
    case 5:
        if (ff7_bm_pressed() || au_read() || au_window() != st || *gva_ptr<volatile uint8_t>(0xDC3C9C) != at) return au_bad("the player's window was not left alone");
        if (t < 6000) return 0;                  // twice as long as it waits for the player
        std::fprintf(stderr, "[m3-test] auto battle: the player's window %d (the hand on %d) left alone for %lld ms\n", st, at, t);
        au_phase(6);
        return 0;
    default:                                     // Back, once a second, to the command menu
        au_hand(au_window() != 1 && t % 1000 < 200 ? PAD_BACK_B : 0);
        return au_window() == 1 && t % 1000 > 500 ? au_done() : 0;
    }
}
int au_quickmenu() {   // Minus and Plus from the middle of a press: the menu opens, reads nothing of it, and the game neither
    const long long t = now_ms() - g_au_t;
    int r;
    switch (g_au_phase) {
    case 0:
        r = au_in_press([] { au_hand(AU_MINUS | AU_PLUS); return !au_read() && !ff7_bm_pressed() ? 1 : au_bad("a button into the quick menu's opening"); });
        if (r > 0) au_phase(1);
        return r < 0 ? r : 0;
    case 1:
        if (t < 200) return 0;
        au_hand(0);
        au_phase(2);
        return 0;
    case 2: {
        int row = -1, slot = -1;
        ff7_quickmenu_where(&row, &slot);
        if (au_read() || ff7_bm_pressed() || !ff7_quickmenu_open() || row || slot) return au_bad("the quick menu is not as it opened");
        if (t < 4000) return 0;                  // longer than it waits for the player
        au_hand(AU_PLUS);
        au_phase(3);
        return 0; }
    case 3:
        if (t < 200) return 0;
        au_hand(0);
        if (ff7_quickmenu_open()) return au_bad("the quick menu is still open");
        au_phase(4);
        return 0;
    default:
        if (t < 2900) return au_read() ? au_bad("pressed within 3 s of the player") : 0;
        if ((r = au_in_press(au_seen)) <= 0) return r;
        std::fprintf(stderr, "[m3-test] auto battle: quick menu opened in a press and closed; it went on after %lld ms\n", t);
        return au_done();
    }
}
int au_state(unsigned short button, const char *said) {   // Minus + L or R from the middle of a press
    static size_t mark;
    static unsigned short buttons;
    const long long t = now_ms() - g_au_t;
    int r;
    switch (g_au_phase) {
    case 0:
        buttons = (unsigned short)(AU_MINUS | button);
        r = au_in_press([] { mark = log_mark(); au_hand(buttons); return !au_read() && !ff7_bm_pressed() ? 1 : au_bad("a button beside the save state's"); });
        if (r > 0) au_phase(1);
        return r < 0 ? r : 0;
    case 1:
        if (ff7_bm_pressed()) return au_bad("a button beside the save state's");
        if (t < 300) return 0;
        au_hand(0);
        au_phase(2);
        return 0;
    default:
        if (ff7_bm_pressed()) return au_bad("a button after the save state's, within 3 s");
        if (log_has_since("Cannot", mark)) return au_bad("the save state was refused");
        if (!log_has_since(said, mark)) return 0;
        std::fprintf(stderr, "[m3-test] auto battle: \"%s\" in a press, window %d\n", said, au_window());
        return au_done();
    }
}
int au_save() { return au_state(AU_L, "savestate: State saved"); }
int au_load() { return au_state(AU_R, "savestate: State loaded"); }
int au_goes_on() {   // from whatever window the loaded state holds open
    if (!g_au_t) g_au_t = now_ms();
    const int r = au_in_press(au_seen);
    if (r <= 0) return r;
    std::fprintf(stderr, "[m3-test] auto battle: it goes on %lld ms later\n", now_ms() - g_au_t);
    return au_done();
}
int au_to_the_end() {   // nobody touches the pad until the battle is over; then 3 s on the results with no button down
    if (driver_mode() == MODE_BATTLE) { g_au_t = 0; return au_watch() ? 0 : au_bad("a button into a window that just opened"); }
    if (!g_au_t) { g_au_t = now_ms(); std::fprintf(stderr, "[m3-test] auto battle: the battle is over (mode %u), nobody touched the pad\n", driver_mode()); }
    if (ff7_bm_pressed() || au_read()) return au_bad("a button after the battle");
    if (now_ms() - g_au_t < 3000) return 0;
    if (driver_mode() == MODE_WORLDMAP || driver_mode() == MODE_GAMEOVER) return au_bad("not the results screen");
    return au_done();
}
int au_still() {   // on the map again: nothing pressed, the player stands
    if (!wm_on_map("after auto battle")) return -1;
    static vector4<int> from;
    if (!g_au_t) { g_au_t = now_ms(); from = *wm_pos(); }
    if (ff7_bm_pressed() || au_read() || wm_pos()->x != from.x || wm_pos()->z != from.z) return au_bad("moved or pressed on the map");
    return now_ms() - g_au_t < 3000 ? 0 : au_done();
}
int au_faster() {   // the next battle: 3x, and the enhancement keeps the Limit gauges full
    gamehacks.companionSetSpeed(3.0);
    ff7_boosters_command(5);
    return ff7_booster_auto ? 1 : au_bad("switched itself off");
}
int au_off_mid_press() {
    const long long t = now_ms() - g_au_t;
    if (!g_au_phase) {
        const int r = au_in_press([] {
            ff7_boosters_command(7);
            return !ff7_booster_auto && !ff7_bm_pressed() && !au_read() ? 1 : au_bad("a button after it was switched off");
        });
        if (r > 0) au_phase(1);
        return r < 0 ? r : 0;
    }
    if (au_read()) return au_bad("a button after it was switched off");
    if (t < 3000) return 0;
    ff7_boosters_command(7);
    std::fprintf(stderr, "[m3-test] auto battle: switched off in a press, nothing for 3 s, on again\n");
    return au_done();
}
const Step WORLDMAP_AUTO[] = {
    {Op::wait_mode, MODE_WORLDMAP, BOOT_TO_FIELD_MS, nullptr, nullptr},
    WV_MAP,
    {Op::call, 0, 180000, wv_fight, nullptr}, {Op::wait_mode, MODE_BATTLE, 60000, nullptr, nullptr},
    {Op::call, 0, 60000, au_off_first, nullptr},
    {Op::call, 0, 60000, au_player, nullptr},
    {Op::call, 0, 60000, au_own_choice, nullptr},
    {Op::call, 0, 60000, au_quickmenu, nullptr},
    {Op::call, 0, 60000, au_save, nullptr},
    {Op::call, 0, 60000, au_load, nullptr},
    {Op::call, 0, 60000, au_goes_on, nullptr},
    {Op::call, 0, 240000, au_to_the_end, nullptr}, {Op::call, 0, 60000, wv_win, nullptr}, {Op::call, 0, 60000, wm_ready, nullptr}, {Op::call, 0, 20000, au_still, nullptr},
    {Op::call, 0, CALL_MS, au_faster, nullptr},
    {Op::call, 0, 180000, wv_fight, nullptr}, {Op::wait_mode, MODE_BATTLE, 60000, nullptr, nullptr},
    {Op::call, 0, 60000, au_off_mid_press, nullptr},
    {Op::call, 0, 240000, au_to_the_end, nullptr}, {Op::call, 0, 60000, wv_win, nullptr}, {Op::call, 0, 60000, wm_ready, nullptr}, {Op::call, 0, 20000, au_still, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// ---- the game boosters' commands ----
// FF7_TEST_M3=boosters: in the first field, with "speedsteps=4" in boosters.txt (tools/run_headless_mac.sh writes it), the speed
// button turns 3x on and off, also from another speed (upstream 2.0.59, #149); auto battle is off, and goes on and off (2.0.72).
int bo_speed() {
    const double start = ff7_booster_speed_x();
    ff7_boosters_command(1);
    const double on = ff7_booster_speed_x();
    ff7_boosters_command(1);
    const double off = ff7_booster_speed_x();
    gamehacks.companionSetSpeed(2.0);   // as FFNx's shortcut can leave it
    ff7_boosters_command(1);
    const double other = ff7_booster_speed_x();
    std::fprintf(stderr, "[m3-test] speed button, 3x on/off: %gx, pressed %gx, pressed again %gx; from 2x %gx\n", start, on, off, other);
    return start == 1.0 && on == 3.0 && off == 1.0 && other == 1.0 ? 1 : -1;
}
int bo_auto() {
    const int start = ff7_booster_auto;
    ff7_boosters_command(7);
    const int on = ff7_booster_auto;
    ff7_boosters_command(7);
    std::fprintf(stderr, "[m3-test] auto battle: %d at the start, switched %d, switched %d\n", start, on, ff7_booster_auto);
    return !start && on == 1 && !ff7_booster_auto ? 1 : -1;
}
const Step BOOSTERS[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::call, 0, CALL_MS, field_ready, nullptr},
    {Op::call, 0, CALL_MS, bo_speed, nullptr},
    {Op::call, 0, CALL_MS, bo_auto, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};

// ---- hotkeys (upstream 2.0.57, #149) ----
// FF7_TEST_M3=hotkeys: in the first field, with the hotkeys of tools/run_headless_mac.sh's boosters.txt (speed on L3, save on R3, one
// damaged value, one button given twice), the sticks clicked by the player's hand (ff7_test_hand): what they do, once per click, and
// what the game and FFNx's shortcut mode still see of them; then other hotkeys, set as the file sets them.
extern "C" int ff7_hotkeys_setting(const char *key, const char *value);   // src/ffnx_port/quickmenu.cpp
extern "C" void ff7_hotkeys_apply(void);
extern "C" int ff7_booster_slow();
constexpr unsigned short HK_L3 = 0x0040, HK_R3 = 0x0080;
size_t g_hk_mark;
unsigned g_hk_loads;
int hk_bad(const char *what) {
    std::fprintf(stderr, "[m3-test] hotkeys: WRONG: %s (phase %d, speed %gx, slow %d, auto battle %d, the game reads 0x%04X, on the screen \"%s\")\n", what,
                 g_au_phase, ff7_booster_speed_x(), ff7_booster_slow(), ff7_booster_auto, au_read(), get_popup_time() ? popup_msg : "");
    if (ff7_test_hand) au_hand(0);
    return -1;
}
// A worn stick: up and down again between two reads, for the first 100 ms after it was pressed or let go. No bounce once the last one
// (or the release) is FF7_HK_UP_MS ago: a busy host can stop this program for that long, and the game rightly takes a stick that it saw
// up for that long as ready for a new click.
bool hk_bounce(unsigned short to, unsigned short from, long long t) {
    static long long last;
    if (t >= 100) return true;
    const long long now = now_ms();
    if (now - std::max(last, g_au_t) >= FF7_HK_UP_MS) return true;
    last = now;
    au_hand(from);
    const bool seen = au_read() != 0;
    au_hand(to);
    return !au_read() && !seen;
}
// One click, held for 1 s: neither the game nor FFNx may see it. 1 when it is over, and `ok` said yes all the while from 300 ms on.
int hk_click(unsigned short b, bool (*ok)()) {
    const long long t = now_ms() - g_au_t;
    switch (g_au_phase) {
    case 0:
        if (!ff7_test_hand) return -1;
        clear_popup_msg();
        g_hk_mark = log_mark();
        au_hand(b);
        au_phase(1);
        return 0;
    case 1:
        if (!hk_bounce(b, 0, t) || (au_read() & b)) return hk_bad("the game reads the click");
        if (t < 300) return 0;
        if (!ok()) return hk_bad("the click did not do it, or did it twice");
        if (t < 1000) return 0;
        au_hand(0);
        au_phase(2);
        return 0;
    default:
        if (!hk_bounce(0, b, t)) return hk_bad("the game reads the click's end");
        if (t < 300) return 0;
        if (!std::strncmp(popup_msg, "Waiting for shortcut", 20)) return hk_bad("FFNx's shortcut mode saw the click");
        return ok() ? au_done() : hk_bad("the release did something");
    }
}
bool hk_shown(const char *note) { return get_popup_time() > 0 && !std::strcmp(popup_msg, note); }
int hk_speed_on() {
    static bool noted;
    if (g_au_phase == 1 && hk_shown("Speed: 3x")) noted = true;
    const int r = hk_click(HK_L3, [] { return ff7_booster_speed_x() == 3.0; });
    if (r > 0) std::fprintf(stderr, "[m3-test] hotkeys: speed 3x, note %s\n", noted ? "shown" : "NOT SHOWN");
    return r > 0 && !noted ? -1 : r;
}
int hk_speed_off() { return hk_click(HK_L3, [] { return ff7_booster_speed_x() == 1.0; }); }
int hk_save() { return hk_click(HK_R3, [] { return log_has_since("savestate: Saving state", g_hk_mark); }); }
// After a change of the hotkeys the sticks must be seen up for a while before a click counts, as at the game's start.
int hk_settled() {
    if (!g_au_t) { ff7_hotkeys_apply(); g_au_t = now_ms(); }
    return now_ms() - g_au_t < 300 ? 0 : au_done();
}
int hk_others() {   // other hotkeys; the savemap changed, so that the load can be seen
    for (const char *k : {"hotkey_speed", "hotkey_save", "hotkey_battles"}) ff7_hotkeys_setting(k, "off");
    ff7_hotkeys_setting("hotkey_auto", "l3");
    ff7_hotkeys_setting("hotkey_load", "r3");
    ff7_externals.savemap->gil += 1234;
    g_hk_loads = ff7_savestate_loads_applied();
    return 1;
}
int hk_auto() { return hk_click(HK_L3, [] { return ff7_booster_auto == 1; }); }
bool hk_asks() { return log_has_since("Load slot ", g_hk_mark) && ff7_savestate_loads_applied() == g_hk_loads; }
int hk_ask() { return hk_click(HK_R3, hk_asks); }
int hk_ask_over() {   // nobody answered: 4 s later the question is gone and nothing was loaded; a click asks again
    static bool waited;
    if (!waited) {
        if (!g_au_t) g_au_t = now_ms();
        if (now_ms() - g_au_t < 4000) return 0;
        if (get_popup_time() && std::strstr(popup_msg, "Load slot")) return hk_bad("the question is still on the screen");
        waited = true;
        au_done();
    }
    const int r = hk_click(HK_R3, hk_asks);
    if (r > 0) std::fprintf(stderr, "[m3-test] hotkeys: the question ended by itself and was asked again\n");
    return r;
}
int hk_load() {   // the second click, held until 1 s after the load: it loads once and asks nothing
    const long long t = now_ms() - g_au_t;
    switch (g_au_phase) {
    case 0: g_hk_mark = log_mark(); au_hand(HK_R3); au_phase(1); return 0;
    case 1: if (ff7_savestate_loads_applied() != g_hk_loads) au_phase(2); return 0;
    default:
        if (t < 1000) return 0;
        if (ff7_savestate_loads_applied() != g_hk_loads + 1 || log_has_since("Load slot ", g_hk_mark)) return hk_bad("the held click did something after the load");
        au_hand(0);
        return au_done();
    }
}
int hk_to_slow() {
    ff7_hotkeys_setting("hotkey_auto", "off");
    ff7_hotkeys_setting("hotkey_slow", "l3");
    ff7_hotkeys_setting("hotkey_notes", "off");
    return 1;
}
int hk_quiet() {   // "Hotkey notes" off: slow motion, and nothing on the screen
    return hk_click(HK_L3, [] { return ff7_booster_slow() == 50 && !get_popup_time(); });
}
int hk_none() {   // no hotkey: both sticks are the game's again, and L3 starts FFNx's shortcut mode
    const long long t = now_ms() - g_au_t;
    switch (g_au_phase) {
    case 0:
        for (const char *k : {"hotkey_slow", "hotkey_load"}) ff7_hotkeys_setting(k, "off");
        ff7_hotkeys_apply();
        au_hand(HK_L3 | HK_R3);
        au_phase(1);
        return 0;
    default:
        if (au_read() != (HK_L3 | HK_R3)) return hk_bad("the game does not read the clicks");
        if (std::strncmp(popup_msg, "Waiting for shortcut", 20)) return t < 2000 ? 0 : hk_bad("L3 no longer starts FFNx's shortcut mode");
        au_hand(0);
        return ff7_booster_slow() == 50 ? au_done() : hk_bad("a hotkey that is off did something");
    }
}
const Step HOTKEYS[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::call, 0, CALL_MS, field_ready, nullptr},
    {Op::expect_log, 0, QUICKBOOT_MS, nullptr, "quickboot: in the field after"},   // the opening FMV is over: a state can be saved
    {Op::call, 0, CALL_MS, hk_speed_on, nullptr},
    {Op::call, 0, CALL_MS, hk_speed_off, nullptr},
    {Op::call, 0, CALL_MS, hk_save, nullptr},
    {Op::expect_log, 0, SS_SAVE_MS, nullptr, "savestate: State saved"},
    {Op::call, 0, CALL_MS, hk_others, nullptr}, {Op::call, 0, CALL_MS, hk_settled, nullptr},
    {Op::call, 0, CALL_MS, hk_auto, nullptr},
    {Op::call, 0, CALL_MS, hk_ask, nullptr},
    {Op::call, 0, 2 * CALL_MS, hk_ask_over, nullptr},
    {Op::call, 0, SS_LOAD_MS, hk_load, nullptr},
    {Op::call, 0, CALL_MS, ss_loaded_same, nullptr},
    {Op::call, 0, CALL_MS, hk_to_slow, nullptr}, {Op::call, 0, CALL_MS, hk_settled, nullptr},
    {Op::call, 0, CALL_MS, hk_quiet, nullptr},
    {Op::call, 0, CALL_MS, hk_none, nullptr},
    {Op::exit, 0, 0, nullptr, nullptr},
};

#define SCRIPT(n, a) {n, a, sizeof a / sizeof a[0]}
const Script SCRIPTS[] = {
    SCRIPT("field", FIELD),
    SCRIPT("time_cycle", TIME_CYCLE),
    SCRIPT("savestate", SAVESTATE),
    SCRIPT("savestate_save", SAVESTATE_SAVE),
    SCRIPT("savestate_resume", SAVESTATE_RESUME),
    SCRIPT("savestate_battle_save", SAVESTATE_BATTLE_SAVE),
    SCRIPT("savestate_lang_refused", SAVESTATE_LANG_REFUSED),
    SCRIPT("savestate_lang_resume", SAVESTATE_LANG_RESUME),
    SCRIPT("mods", MODS),
    SCRIPT("quickmenu", QUICKMENU),
    SCRIPT("soak", SOAK),
    SCRIPT("savestate_movie", SAVESTATE_MOVIE),
    SCRIPT("movie_quit", MOVIE_QUIT),
    SCRIPT("movie_speed", MOVIE_SPEED),
    SCRIPT("movie_files", MOVIE_FILES),
    SCRIPT("movie_damaged", MOVIE_DAMAGED),
    SCRIPT("worldmap", WORLDMAP),
    SCRIPT("worldmap_return", WORLDMAP_RETURN),
    SCRIPT("worldmap_battle", WORLDMAP_BATTLE),
    SCRIPT("worldmap_battle_res", WORLDMAP_BATTLE_RES),
    SCRIPT("worldmap_clock", WORLDMAP_CLOCK),
    SCRIPT("worldmap_auto", WORLDMAP_AUTO),
    SCRIPT("savestate_mod_refused", SAVESTATE_MOD_REFUSED),
    SCRIPT("worldmap_camera_save", WORLDMAP_CAMERA_SAVE),
    SCRIPT("worldmap_camera_load", WORLDMAP_CAMERA_LOAD),
    SCRIPT("worldmap_camera_off_save", WORLDMAP_CAMERA_OFF_SAVE),
    SCRIPT("worldmap_camera_on", WORLDMAP_CAMERA_ON),
    SCRIPT("worldmap_camera_off_load", WORLDMAP_CAMERA_OFF_LOAD),
    SCRIPT("worldmap_camera_off_refused", WORLDMAP_CAMERA_OFF_REFUSED),
    SCRIPT("getdir", GETDIR_FACINGS),
    SCRIPT("movie_disc", MOVIE_DISC),
    SCRIPT("boosters", BOOSTERS),
    SCRIPT("hotkeys", HOTKEYS),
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

// The position the log is at now (an absolute mark for log_has_since).
size_t log_mark() {
    std::lock_guard<std::mutex> lk(g_log_mu);
    return g_log_drop + g_log.size();
}
// Do FFNx's log lines since `mark` (0 = all that are kept) hold `s`?
bool log_has_since(const char *s, size_t mark) {
    std::lock_guard<std::mutex> lk(g_log_mu);
    return g_log.find(s, mark > g_log_drop ? mark - g_log_drop : 0) != std::string::npos;
}
// FFNx.log holds `s`? Searches the in-memory copy (see the top). The first call also tries to read the file, as this
// fixture did before, and says once whether that works here.
bool log_has(const char *s) {
    static bool probed;
    if (!probed) {
        probed = true;
        std::FILE *f = (std::fopen)("FFNx.log", "rb");
        if (f) { std::fclose(f); std::fprintf(stderr, "[m3-test] FFNx.log is readable here; the in-memory log is used all the same\n"); }
        else std::fprintf(stderr, "[m3-test] FFNx.log unreadable here (errno %d), using the in-memory log\n", errno);
    }
    return log_has_since(s, 0);
}

void next() { g_i++; g_started = false; }

}  // namespace

extern "C" void ff7r_log_line(const char *line, size_t n) {   // FFNx log.cpp (patches/ffnx/nx-0011), any thread
    if (!log_kept()) return;
    std::lock_guard<std::mutex> lk(g_log_mu);
    g_log.append(line, n);
    if (g_log.size() > LOG_KEEP) { g_log.erase(0, LOG_KEEP / 2); g_log_drop += LOG_KEEP / 2; }
}
// All that FFNx has logged in this run, in bytes (0: not a test run).
extern "C" size_t ff7r_log_bytes(void) { return log_mark(); }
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
        if (!std::strcmp(e, "time_cycle")) time_cycle_prime();   // before the clock's first frame in the field
        const bool camera = !std::strncmp(e, "worldmap_camera", 15);
        if (camera || !std::strncmp(e, "savestate", 9) || !std::strcmp(e, "hotkeys")) ff7_savestate_register(&g_ss_hook);   // before any state is saved or loaded
        if (camera) ff7_savestate_register(&g_cam_hook);
    }
    if (!g_script) return;
    if (g_script->steps == WORLDMAP_AUTO) au_party_lives();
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
    static const long long slower = [] { const char *e = std::getenv("FF7_TEST_M3_SLOWER"); const int n = e ? std::atoi(e) : 1; return n > 1 ? n : 1; }();
    const long long in_step = s.op == Op::press ? t - g_step_t : (t - g_step_t) / slower;   // the limits, for a machine that is slow today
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
