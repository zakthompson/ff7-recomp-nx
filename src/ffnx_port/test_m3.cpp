// test_m3.cpp - the M3 headless regression harness (FF7_TEST_M3=<script>; M3 Task 5). Ticked once per frame from
// ffnx_recomp::step_code, after quickboot_frame and test_title_frame. Off unless FF7_TEST_M3 is set.
//
// A script is a row of the table below: a name and a list of steps. Adding a script (the save-state, mods, quick-menu and
// soak tasks do) is one table entry, plus the `call` functions it uses. A step is one of
//   {wait_mode M, timeout_ms}     wait until the game driver mode is M (getmode_cached()->driver_mode); fail on timeout
//   {press buttons, hold_ms}      inject the XInput buttons (ff7_platform_pad_inject) for hold_ms, then release
//   {call fn, timeout_ms}         fn() returns 1 = done, 0 = not yet (called again each tick until the timeout), -1 = fail
//   {expect_log substring}        FFNx.log holds the substring (waits up to LOG_WAIT_MS for it)
//   {exit code}                   finish the run with that exit code (0 = pass)
// Every step logs "[m3-test] step i: ..." when it starts; a script that ends without an exit step fails (exit 6).
// Exit codes: 0 pass, 4 a wait_mode or call timed out, 5 a step failed (call returned -1, expect_log not found),
// 6 script error (unknown script, ran off the end), 2 FF7_TEST_M3 names no script.
// The run's first lines: "[m3-test] FF7_TEST_M3=<name>: <n> steps".
//
// The `field` script rides on quickboot `newgame` (tools/run_headless_mac.sh --m3 sets FF7_QUICKBOOT=newgame): the
// credits, the title and the opening are quickboot's presses; this runner waits for the field and then checks it.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <time.h>
#include "common.h"
#include "globals.h"
#include "log.h"
#include "ff7.h"

extern "C" void ff7_platform_pad_inject(unsigned short buttons);   // the platform layer (src/host, src/android, src/nx)
extern "C" long long ff7_boot_t0;                                 // src/host/ff7_boot.c (CLOCK_MONOTONIC ms)
extern "C" void ff7_teardown(const char *why);

namespace {

enum class Op { wait_mode, press, call, expect_log, exit };
struct Step {
    Op op;
    uint32_t arg;               // wait_mode: the mode; press: the buttons; exit: the code
    long long ms;               // wait_mode/call: timeout; press: hold; expect_log: unused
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

// ---- the script table: one entry per script ----

const Step FIELD[] = {
    {Op::wait_mode, MODE_FIELD, BOOT_TO_FIELD_MS, nullptr, nullptr},
    {Op::call, 0, CALL_MS, field_ready, nullptr},
    {Op::call, 0, CALL_MS, widescreen_on, nullptr},
    {Op::expect_log, 0, 0, nullptr, "quickboot: new game"},
    {Op::exit, 0, 0, nullptr, nullptr},
};

#define SCRIPT(n, a) {n, a, sizeof a / sizeof a[0]}
const Script SCRIPTS[] = {
    SCRIPT("field", FIELD),
    // savestate, mods, quickmenu, soak: added by tasks 6, 7, 11, 12
};
#undef SCRIPT

// ---- the runner ----

const Script *g_script;
bool g_checked;
size_t g_i;                      // the current step
bool g_started;                  // the current step has been announced
long long g_step_t;              // when it started (now_ms)
bool g_released = true;          // a press is not under way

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
        case Op::expect_log: std::fprintf(stderr, "[m3-test] step %zu: expect_log \"%s\"\n", g_i, s.text); break;
        case Op::exit: std::fprintf(stderr, "[m3-test] step %zu: exit %u after %lld ms\n", g_i, s.arg, t - ff7_boot_t0); break;
        }
        if (s.op == Op::press) { ff7_platform_pad_inject((unsigned short)s.arg); g_released = false; }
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
        if (in_step >= s.ms) { ff7_platform_pad_inject(0); g_released = true; next(); }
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
        else if (in_step > LOG_WAIT_MS) fail(5, "expect_log: not in FFNx.log");
        break;
    case Op::exit:
        finish((int)s.arg);
    }
}

}  // namespace ffnx_recomp
