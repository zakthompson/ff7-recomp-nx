/* nx_launcher_brls.cpp - the borealis launcher (nx_launcher.h; M4b, -DFF7NX_LAUNCHER=brls). nx_launcher_run keeps
 * M4a's contract: on the main thread, the only applet pump (borealis' main loop calls appletMainLoop), it returns
 * NX_NEXT_PLAY or NX_NEXT_NONE and nx_main does the exit. The services it needs are opened here, in launcher mode only
 * (nx_services.h, M4b-R4).
 *
 * The pages are the launcher's UI (M4b Task 14: src/launcher/ui, the ff7_launcher_ui library; ui/app.hpp describes a
 * start). This file is the Switch's ff7l_ui_run: the services, http::global_init, borealis' init and its one window,
 * the menu sounds, ui::start (the start-up steps, the core objects, the TabFrame), the main loop, and every way out
 * through finish(). It keeps Task 2's machinery (Q-M4b-3): the exit lock, the convergence and the fail-safe, the
 * focus timeline and the hook census, the Play gate, the drain and nextload note, the FF7NX_L_* switches. The pages
 * reach it through ui/launcher_host.hpp (ff7l::host, defined below). */
#include "nx_launcher.h"
#include "nx_files.h"
#include "nx_exit.h"
#include "nx_gpu_teardown.h"
#include "nx_heap.h"
#include "nx_log.h"
#include "nx_services.h"
#include "core/b_samples.hpp"
#include "core/b_trace.hpp"
#include "core/cancel.hpp"
#include "core/http.hpp"
#include "core/log.hpp"
#include "core/paths.hpp"
#include "core/settings.hpp"
#include "core/sfx.hpp"
#include "ui/app.hpp"
#include "ui/launcher_host.hpp"
#include "ui/nx_audio_player.hpp"
#include "ui/nx_text_keyboard.hpp"

#include <borealis.hpp>
#include <borealis/core/thread_pool.hpp>
#include <borealis/platforms/switch/switch_platform.hpp>

#ifdef __SWITCH2__
#include <SDL3/SDL.h>   // Switch 2: borealis' window and input are SDL3's; Switch 1's borealis is deko3d and libnx alone
#endif
#include <switch.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <functional>
#include <string>
#include <unistd.h>

namespace {

// The launcher's A/B switches (Q-M4b-3: launcher -> Play died, intermittently, before the --play load's main). Read
// from env.txt (nx_startup_ex loads it) in launcher mode only, and logged at the start. Fix round 5 made the
// convergence before exit the default (converge_before_exit, nx_launcher_heap_leases); FF7NX_L_CONVERGE=0 is the
// control that leaves try 3's exit as it was. Fix round 6 added the Play fail-safe (play_is_safe, finish);
// FF7NX_L_FAILSAFE=0 is its control. Nothing here runs after exit()'s atexit handlers.
// FF7NX_L_SETTLE_MS's default: 0, no wait (round 8). Round 7 had Play wait 3 s after a focus change (a library applet's
// return, HOME and back); console arm K measured it useless: the crashes came 3-8 s after the keyboard had returned.
// FF7NX_L_SETTLE_MS=<ms> brings the wait back.
constexpr unsigned SETTLE_MS_DEFAULT = 0;

struct LauncherAB {
    bool stub = false;       // FF7NX_LAUNCHER_UI=stub: M4a's console page, no borealis, no services (the control)
    bool exit_lock = true;   // FF7NX_L_EXITLOCK=0: no appletLockExit
    bool converge = true;    // FF7NX_L_CONVERGE=0: try 3's exit (SDL, the applet modes and the 120 Hz request left
                             // as borealis set them; heap leases only logged, never waited for unless the fail-safe is on)
    bool failsafe = true;    // FF7NX_L_FAILSAFE=0: round 5's Play (no close and check at Play; a lease still held after
                             // the teardown is logged, and the next load is set all the same)
    // M4b Task 2 round 7 (Q-M4b-3, q-m4b-3-focus-investigation.md section 2). Read in both ways (single switches and
    // FF7NX_L_ROTATE), since the console round sets them per arm:
    bool kbd_system = false;   // FF7NX_L_KBD=system: the Type row opens the system keyboard (a library applet: the
                               // console's control arm); the default (FF7NX_L_KBD=onscreen) is the in-app keyboard
                               // (round 9, M4b-R32: Q-M4b-3 Fix A, replacing round 7's D-pad picker)
    unsigned settle_ms = SETTLE_MS_DEFAULT;   // FF7NX_L_SETTLE_MS=<ms>: Play waits until focus has been InFocus this
                                              // long (and no library applet is open), Fix B; 0 is the control
    bool drain = true;         // FF7NX_L_DRAIN=0: finish() does not pump the applet messages before exit() (Fix B's
                               // second half); its focus line and the nextload.txt numbers are written all the same
    // M4b Task 2 round 8 (Q-M4b-3 try 7, q-m4b-3-sdl-borealis-investigation.md Fix 1a): SDL3's SWITCH_VideoInit sets the
    // application focus handling mode SuspendHomeSleepNotify, and a focus loss in that mode can kill the NEXT NRO loaded
    // into the process before its main. FF7NX_L_FOCUSMODE=default (the default): the launcher sets SuspendHomeSleep (the
    // stub launcher's clean mode) right after borealis' createWindow; sdl: it leaves the mode as SDL set it (the control;
    // Switch 2 only: Switch 1's launcher has no SDL3, and its sdl is logged and read as default)
    bool focus_sdl = false;
};

bool env_is(const char* name, const char* value)
{
    const char* v = std::getenv(name);
    return v && !std::strcmp(v, value);
}

// FF7NX_L_ROTATE=<variant>,<variant>,...: each launcher start takes the next variant of the list, in turn (the count is
// kept in logs/ab_rotate.txt), so one batched console pass interleaves them with no env.txt edits between. It replaces
// the single switches. Variants: base (the default), legacy (try 3's exit: FF7NX_L_CONVERGE=0 and FF7NX_L_FAILSAFE=0),
// nofailsafe (FF7NX_L_FAILSAFE=0), stub, exitlock0.
bool rotate_ab(LauncherAB& ab)
{
    const char* list = std::getenv("FF7NX_L_ROTATE");
    if (!list || !*list) return false;
    char names[256];
    std::snprintf(names, sizeof names, "%s", list);
    char* v[16];
    int n = 0;
    for (char* tok = std::strtok(names, ", "); tok && n < 16; tok = std::strtok(nullptr, ", ")) v[n++] = tok;
    if (!n) return false;
    unsigned long count = 0;
    if (FILE* f = std::fopen(NX_LOG_DIR "/ab_rotate.txt", "r")) {
        if (std::fscanf(f, "%lu", &count) != 1) count = 0;
        std::fclose(f);
    }
    if (FILE* f = std::fopen(NX_LOG_DIR "/ab_rotate.txt", "w")) {
        std::fprintf(f, "%lu\n", count + 1);
        std::fflush(f);
        fsync(fileno(f));
        std::fclose(f);
    }
    const char* pick = v[count % (unsigned long)n];
    bool known = true;
    if (!std::strcmp(pick, "base")) {
    } else if (!std::strcmp(pick, "legacy")) {
        ab.converge = false;
        ab.failsafe = false;
    } else if (!std::strcmp(pick, "nofailsafe")) {
        ab.failsafe = false;
    } else if (!std::strcmp(pick, "stub")) {
        ab.stub = true;
    } else if (!std::strcmp(pick, "exitlock0")) {
        ab.exit_lock = false;
    } else {
        known = false;
    }
    nx_logf("nx: launcher A/B: rotation start %lu of '%s' (%d variants): variant '%s'%s", count + 1, list, n, pick,
            known ? "" : " NOT KNOWN: run as base");
    return true;
}

// Round 7's switches (LauncherAB): FF7NX_L_KBD, FF7NX_L_SETTLE_MS, FF7NX_L_DRAIN; round 8's: FF7NX_L_FOCUSMODE. An
// unknown value is logged and the default kept.
void read_round7(LauncherAB& ab)
{
    if (const char* k = std::getenv("FF7NX_L_KBD")) {
        if (!std::strcmp(k, "system")) ab.kbd_system = true;
        else if (std::strcmp(k, "onscreen"))
            nx_logf("nx: launcher A/B: FF7NX_L_KBD='%s' not known (onscreen or system): onscreen", k);
    }
    if (const char* v = std::getenv("FF7NX_L_SETTLE_MS")) {
        char* end = nullptr;
        const unsigned long ms = std::strtoul(v, &end, 10);
        if (end != v && !*end && ms <= 60000) ab.settle_ms = (unsigned)ms;
        else nx_logf("nx: launcher A/B: FF7NX_L_SETTLE_MS='%s' not understood (0 to 60000): %u", v, ab.settle_ms);
    }
    ab.drain = !env_is("FF7NX_L_DRAIN", "0");
    if (const char* f = std::getenv("FF7NX_L_FOCUSMODE")) {
#ifdef __SWITCH2__
        if (!std::strcmp(f, "sdl")) ab.focus_sdl = true;
#else
        // S1b (D1): no SDL3 in Switch 1's launcher, so there is no SDL mode to leave in place
        if (!std::strcmp(f, "sdl")) nx_logf("nx: launcher: FF7NX_L_FOCUSMODE=sdl has no SDL on Switch 1: default");
#endif
        else if (std::strcmp(f, "default"))
            nx_logf("nx: launcher A/B: FF7NX_L_FOCUSMODE='%s' not known (default or sdl): default", f);
    }
}

// FF7NX_L_SYSBTN_CLEAR (borealis' nx-0003, Fix C): read inside borealis; the launcher reads it only to show it in
// log_ab's line. Round 8: off unless it is "1" (on the console the clear swallowed HOME).
bool sysbtn_clear_on() { return env_is("FF7NX_L_SYSBTN_CLEAR", "1"); }

LauncherAB read_ab()
{
    LauncherAB ab;
    if (!rotate_ab(ab)) {
        ab.stub = env_is("FF7NX_LAUNCHER_UI", "stub");
        ab.exit_lock = !env_is("FF7NX_L_EXITLOCK", "0");
        ab.converge = !env_is("FF7NX_L_CONVERGE", "0");
        ab.failsafe = !env_is("FF7NX_L_FAILSAFE", "0");
    }
    read_round7(ab);
    return ab;
}

void log_ab(const LauncherAB& ab)
{
    const bool def = !ab.stub && ab.exit_lock && ab.converge && ab.failsafe && !ab.kbd_system &&
                     ab.settle_ms == SETTLE_MS_DEFAULT && ab.drain && !ab.focus_sdl && !sysbtn_clear_on();
    nx_logf("nx: launcher A/B (env.txt): FF7NX_LAUNCHER_UI=%s FF7NX_L_EXITLOCK=%d FF7NX_L_CONVERGE=%d "
            "FF7NX_L_FAILSAFE=%d FF7NX_L_KBD=%s FF7NX_L_SETTLE_MS=%u FF7NX_L_DRAIN=%d "
            "FF7NX_L_FOCUSMODE=%s FF7NX_L_SYSBTN_CLEAR=%d%s", ab.stub ? "stub" : "brls",
            ab.exit_lock ? 1 : 0, ab.converge ? 1 : 0, ab.failsafe ? 1 : 0, ab.kbd_system ? "system" : "onscreen",
            ab.settle_ms, ab.drain ? 1 : 0, ab.focus_sdl ? "sdl" : "default", sysbtn_clear_on() ? 1 : 0,
            def ? ": the default" : "");
}

// borealis', SDL's and Mesa's own output (stdout/stderr) in launcher mode: logs/launcher.log, made new at each launcher
// start (the game mode sends them to ff7.log). The previous one is kept as launcher.prev.log (S1b P4: a return from the
// game starts a new launcher.log, and the first start's lines are still wanted), as nx_log.c keeps ff7.prev.log.
void redirect_stdio()
{
    unlink(NX_LOG_DIR "/launcher.prev.log");
    std::rename(NX_LOG_DIR "/launcher.log", NX_LOG_DIR "/launcher.prev.log");
    if (!std::freopen(NX_LOG_DIR "/launcher.log", "w", stdout)) {
        nx_logf("nx: launcher: launcher.log could not be opened (errno %d): stdout/stderr stay where they were", errno);
        return;
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    const int rc = dup2(fileno(stdout), STDERR_FILENO);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    nx_logf("nx: launcher: stdout/stderr -> launcher.log (stderr dup2 %s)", rc >= 0 ? "ok" : "FAILED");
}

// M4b fix round 5: the hbloader process outlives this NRO, and the next load (the --play load) inherits what the
// launcher changed in it. Once borealis has gone (its platform deleted: the renderer, the window, input), and before
// nx_main's exit, the launcher undoes what borealis and SDL set, so it leaves the process as the stub launcher and
// hbmenu leave it:
//   SDL_Quit (Switch 2 only: Switch 1's launcher has no SDL3, S1b D1): SDL video was started by SDL_CreateWindow
//     (borealis' video context) and never quit: its applet hook, psm, hid touch/keyboard/mouse and the inline keyboard
//     if it was opened; it sets the focus handling mode back to SuspendHomeSleep (SDL_switchvideo.c, SWITCH_VideoQuit)
//   the focus handling mode SuspendHomeSleep (libnx's default; borealis' SwitchPlatform set NoSuspend, then on Switch 2
//     SDL SuspendHomeSleepNotify) and the wireless priority Default (SwitchPlatform set OptimizedForWlan)
//   the default window's swap interval 1 (60 Hz): on Switch 2 it withdraws borealis' 120 Hz request
//     (nwindowSetFrameRates(120, 60)) while the launcher still runs, instead of in libnx's __nx_win_exit after the atexit
//     handlers; on Switch 1 (deko3d's swapchain, 60 Hz) it sets the value libnx's own default has
// Every call is a public libnx/SDL call borealis or SDL made itself; none runs after exit().
void converge_before_exit()
{
#ifdef __SWITCH2__
    SDL_Quit();
#endif
    const Result f = appletSetFocusHandlingMode(AppletFocusHandlingMode_SuspendHomeSleep);
    const Result w = appletSetWirelessPriorityMode(AppletWirelessPriorityMode_Default);
    const Result r = nwindowSetSwapInterval(nwindowGetDefault(), 1);
#ifdef __SWITCH2__
    nx_logf("nx: launcher exit: SDL_Quit done; focus handling mode SuspendHomeSleep (rc 0x%x), wireless priority "
            "Default (rc 0x%x), swap interval 1, the 120 Hz request withdrawn (rc 0x%x)", (unsigned)f, (unsigned)w,
            (unsigned)r);
#else
    nx_logf("nx: launcher exit: focus handling mode SuspendHomeSleep (rc 0x%x), wireless priority Default (rc 0x%x), "
            "swap interval 1 (rc 0x%x)", (unsigned)f, (unsigned)w, (unsigned)r);
#endif
}

// How long the launcher waits for heap still lent to a service before it returns (nx_launcher_heap_leases). Round 5's
// 1.5 s only logged; round 6 lets the result stop the next load, so a slow but healthy service gets 3 s before it
// counts as stuck. It is spent only while something is still held: a clean exit does not wait at all.
constexpr unsigned LEASE_WAIT_MS = 3000;
// How long Play waits for the watched leases (the sockets', audren's, a keyboard's) after closing the sockets and the
// menu sounds, borealis still up (play_is_safe). Each service lets go when its session closes, normally within a few
// ms; 3 s bounds the frozen page in the bad case (borealis draws nothing meanwhile), stays well inside the exit
// lock's 15 s (a HOME -> Close during it is handled right after), and beyond it a lease is stuck, not slow, so the
// dialog is the right answer.
constexpr unsigned PLAY_LEASE_WAIT_MS = 3000;
// The fail-safe's text at Play (and again at each later Play)
constexpr const char* UNSAFE_TEXT =
    "The game can't be started safely right now. Press HOME and close the software, then start it again.";

// How far borealis got, for the failure path's teardown (nx_launcher_run's catch)
enum class Stage {
    None,      // Application::init has not returned true: no worker thread, nothing to undo
    Inited,    // init ran (Threading::start), createWindow did not return: the platform's video context and input
               // manager may be unset (SwitchPlatform leaves them uninitialised), so Application::exit cannot run
    Window,    // createWindow returned: Application::exit can run (quit + one mainLoop pass)
    Exiting,   // Application::exit has started (exitEvent): never run it again
};
Stage g_stage = Stage::None;
bool g_failed_in_exit = false;   // an exception inside borealis' Application::exit (the catch below)
bool g_http_inited = false;      // http::global_init ran (run_borealis); finish() cleans it up before the services close

LauncherAB g_ab;              // this start's switches (nx_launcher_run): Play's click reads failsafe
bool g_play_refused = false;  // the fail-safe stopped a Play: Play stays disabled for this launcher start
bool g_swkbd_open = false;    // the system keyboard is up (openForText blocks the main thread until it closes)
struct SwkbdOpen               // sets g_swkbd_open for a scope
{
    SwkbdOpen() { g_swkbd_open = true; }
    ~SwkbdOpen() { g_swkbd_open = false; }
    SwkbdOpen(const SwkbdOpen&) = delete;
    SwkbdOpen& operator=(const SwkbdOpen&) = delete;
};

bool play_is_safe();   // below, with the menu sounds it closes

// M4b round 6 fix: the system's exit request (HOME -> Close) as the launcher's applet loops saw it. appletMainLoop
// is false for it once only (libnx/libounce appletProcessMessage: AppletMessage_ExitRequested calls the
// OnExitRequest hooks and returns false), and borealis' loop is the one that takes it when it lands after a click
// (Play's 3 s wait included): finish() must then not stay in the applet loop for a request that has gone (the exit
// lock's 15 s would end the process instead of exit()). A cookie of the launcher's own in libnx's hook list (memory
// only, no IPC), hooked before borealis starts and unhooked at the end of finish().
std::atomic<bool> g_exit_requested{false};
AppletHookCookie g_exit_hook;
bool g_exit_hooked = false;
void on_exit_hook(AppletHookType hook, void*)
{
    if (hook == AppletHookType_OnExitRequest) g_exit_requested.store(true);
}

// M4b Task 2 round 7 (Q-M4b-3 Fix B, q-m4b-3-focus-investigation.md 2.2): the focus timeline. A second cookie of the
// launcher's own in libnx's hook list (memory only, no IPC; hooked next to the exit hook, unhooked with it): each
// AppletHookType_OnFocusState is recorded with its tick. OutOfFocus is a library applet on top (the system keyboard),
// Background the HOME menu (or sleep): nx.log had no HOME before, so swkbd and HOME could not be told apart (run A).
// All of it runs on the main thread: the hook is called by appletMainLoop (borealis' loop, libnx's wait inside a
// library applet, finish()'s drain), and the log is written from the main loop (flush_focus_log), not from the hook.
constexpr unsigned FOCUS_RING = 32;
struct FocusEvent { u64 tick; int state; };
FocusEvent g_focus_ring[FOCUS_RING];
unsigned g_focus_recorded = 0;     // events recorded (the ring keeps the last FOCUS_RING)
unsigned g_focus_logged = 0;       // events written to nx.log
int g_focus_state = 0;             // the state last seen (appletGetFocusState at the hook's install, then the hook's)
unsigned g_focus_changes = 0;      // events whose state differed from the one before
u64 g_focus_change_tick = 0;       // the last change's tick (0: none since the start)
unsigned g_outoffocus_seen = 0;    // changes to OutOfFocus
unsigned g_background_seen = 0;    // changes to Background (HOME, sleep)
// Round 8: every applet hook type the focus hook is called with (the census), shown in the focus timeline line. The hook
// runs on the main thread only (appletMainLoop's, libnx's wait in a library applet, finish()'s drain), so plain counters
unsigned g_hook_focus = 0, g_hook_resume = 0, g_hook_opmode = 0, g_hook_perfmode = 0, g_hook_other = 0;
bool g_borealis_exited = false;    // mainLoop returned false: borealis' own exit ran (finish's drain needs it, round 8)
unsigned g_la_shown = 0;           // library applets the launcher showed (the system keyboard, FF7NX_L_KBD=system)
u64 g_la_return_tick = 0;          // when the last one returned (libnx's wait may coalesce its focus messages: P16)
u64 g_start_tick = 0;              // the launcher's start (the hooks' install)
AppletHookCookie g_focus_hook;
bool g_focus_hooked = false;

u64 ticks_ms(u64 ticks) { return armTicksToNs(ticks) / 1000000ull; }

const char* focus_name(int st)
{
    switch (st) {
    case AppletFocusState_InFocus: return "InFocus";
    case AppletFocusState_OutOfFocus: return "OutOfFocus";
    case AppletFocusState_Background: return "Background";
    default: return "unknown";
    }
}

void record_focus(int st)
{
    const u64 now = armGetSystemTick();
    g_focus_ring[g_focus_recorded % FOCUS_RING] = FocusEvent{now, st};
    g_focus_recorded++;
    if (st == g_focus_state) return;   // the same state again (a start's InFocus message): not a change
    g_focus_state = st;
    g_focus_changes++;
    g_focus_change_tick = now;
    if (st == AppletFocusState_OutOfFocus) g_outoffocus_seen++;
    else if (st == AppletFocusState_Background) g_background_seen++;
}

void on_focus_hook(AppletHookType hook, void*)
{
    switch (hook) {
    case AppletHookType_OnFocusState:
        g_hook_focus++;
        record_focus((int)appletGetFocusState());
        break;
    case AppletHookType_OnResume:
        // round 8 (review minor 7): a suspend may coalesce the focus messages so that HOME leaves no change; a resume
        // is a change for the gate and the timeline all the same
        g_hook_resume++;
        g_focus_change_tick = armGetSystemTick();
        break;
    case AppletHookType_OnOperationMode: g_hook_opmode++; break;
    case AppletHookType_OnPerformanceMode: g_hook_perfmode++; break;
    default: g_hook_other++; break;   // exit request, capture button, album messages
    }
}

// Every focus message recorded since the last call, one nx.log line each (main thread).
void flush_focus_log()
{
    if (g_focus_logged + FOCUS_RING < g_focus_recorded) {
        nx_logf("nx: launcher: focus: %u message(s) not logged (more than %u between two looks)",
                g_focus_recorded - FOCUS_RING - g_focus_logged, FOCUS_RING);
        g_focus_logged = g_focus_recorded - FOCUS_RING;
    }
    for (; g_focus_logged < g_focus_recorded; g_focus_logged++) {
        const FocusEvent& e = g_focus_ring[g_focus_logged % FOCUS_RING];
        nx_logf("nx: launcher: focus: %s at %llu ms after the launcher start%s", focus_name(e.state),
                (unsigned long long)ticks_ms(e.tick - g_start_tick),
                e.state == AppletFocusState_Background ? " (HOME menu or sleep)"
                : e.state == AppletFocusState_OutOfFocus ? " (a library applet on top)" : "");
    }
}

// The later of the last focus change and the last library applet's return (0: neither)
u64 last_focus_event_tick() { return g_la_return_tick > g_focus_change_tick ? g_la_return_tick : g_focus_change_tick; }

// Fix B's Play gate (round 7): Play's click asks nx_play_settle (nx_pure.c). WAIT refuses the click with a toast and
// marks the Play row until the gate would let it through (poll_play_gate, from the main loop); REFUSE is a library
// applet still open. Each click logs the focus timeline and the gate's answer, before finish() and so before exit().
bool g_play_waiting = false;   // a click was told to wait: the Play row shows it (show_play_row) until the gate goes
u64 g_gate_first_wait = 0;     // the first refused click's tick since the last go (0: none)

void log_focus_timeline(u64 now)
{
    flush_focus_log();
    char last[96], la[96];
    if (g_focus_change_tick)
        std::snprintf(last, sizeof last, "last %s %llu ms before Play", focus_name(g_focus_state),
                      (unsigned long long)ticks_ms(now - g_focus_change_tick));
    else
        std::snprintf(last, sizeof last, "no change since the start (%s)", focus_name((int)appletGetFocusState()));
    if (g_la_return_tick)
        std::snprintf(la, sizeof la, "library applets shown %u (last returned %llu ms before Play)", g_la_shown,
                      (unsigned long long)ticks_ms(now - g_la_return_tick));
    else
        std::snprintf(la, sizeof la, "library applets shown %u", g_la_shown);
    nx_logf("nx: launcher: focus timeline: %u change(s); %s; %s; OutOfFocus seen %u; Background (HOME) seen %u; hooks: "
            "focus %u, resume %u, operation-mode %u, performance-mode %u, other %u", g_focus_changes, last, la,
            g_outoffocus_seen, g_background_seen, g_hook_focus, g_hook_resume, g_hook_opmode, g_hook_perfmode,
            g_hook_other);
}

nx_settle play_settle_now(unsigned* left)
{
    const u64 last = last_focus_event_tick();
    return nx_play_settle(ticks_ms(armGetSystemTick()), last ? ticks_ms(last) : 0, (int)appletGetFocusState(),
                          g_swkbd_open ? 1 : 0, g_ab.settle_ms, left);
}

bool play_gate_go()
{
    const u64 now = armGetSystemTick();
    log_focus_timeline(now);
    unsigned left = 0;
    const nx_settle s = play_settle_now(&left);
    if (s == NX_SETTLE_GO) {
        if (g_gate_first_wait)
            nx_logf("nx: launcher: Play gate (settle %u ms): waited %llu ms", g_ab.settle_ms,
                    (unsigned long long)ticks_ms(now - g_gate_first_wait));
        else
            nx_logf("nx: launcher: Play gate (settle %u ms): go", g_ab.settle_ms);
        g_gate_first_wait = 0;
        g_play_waiting = false;
        ff7l::ui::show_play_row();
        return true;
    }
    if (s == NX_SETTLE_REFUSE) {
        nx_logf("nx: launcher: Play gate (settle %u ms): refused: library applet open", g_ab.settle_ms);
        return false;
    }
    if (!g_gate_first_wait) g_gate_first_wait = now;
    const int focus = (int)appletGetFocusState();
    nx_logf("nx: launcher: Play gate (settle %u ms): wait %u ms more (focus %s): not yet (FF7NX_L_SETTLE_MS=0 turns "
            "the wait off)", g_ab.settle_ms, left, focus_name(focus));
    char note[80];
    if (focus != AppletFocusState_InFocus) std::snprintf(note, sizeof note, "One moment: Play is ready once back in focus");
    else std::snprintf(note, sizeof note, "One moment: Play is ready in %u.%u s", left / 1000, (left % 1000) / 100);
    brls::Application::notify(note);
    g_play_waiting = true;
    ff7l::ui::show_play_row();   // "One moment…", the sounds' wait's mark too (review Minor 3)
    return false;
}

// Main loop, each frame: the Play row's mark goes once the gate would let Play through
void poll_play_gate()
{
    if (!g_play_waiting || play_settle_now(nullptr) != NX_SETTLE_GO) return;
    g_play_waiting = false;
    ff7l::ui::show_play_row();   // cleared, unless Play still waits for the menu sounds (review Minor 3)
}

// Fix A (round 9, M4b-R32): every launcher text entry's default, the in-app keyboard (ui/nx_text_keyboard.hpp): no
// library applet
void text_with_keyboard(const std::string& title, const std::string& initial, size_t max_len,
                        std::function<void(const std::string&)> on_ok)
{
    nx_logf("nx: launcher: keyboard opened (%s, onscreen, max %zu): no library applet", title.c_str(), max_len);
    ff7l::open_text_keyboard(title, initial, max_len, [on_ok](const std::string& text) {
        nx_logf("nx: launcher: keyboard done (%zu chars, onscreen)", text.size());
        if (on_ok) on_ok(text);
    });   // B on empty text closes the page without this callback: nothing to log then
}

// FF7NX_L_KBD=system only (host::text_input's control branch, the console's control arm): the one launcher function that
// names borealis' IME manager, whose openForText shows the system keyboard (swkbdShow: a library applet).
// tests/nx/test_launcher_no_libapplet.py allows that call here and nowhere else in the launcher's objects. It counts
// the library applet (the focus timeline's "library applets shown").
__attribute__((noinline)) brls::ImeManager* system_keyboard()
{
    g_la_shown++;
    nx_logf("nx: launcher: library applet: the system keyboard (FF7NX_L_KBD=system), %u in this start", g_la_shown);
    return brls::Application::getImeManager();
}

// After the system keyboard has returned: its return counts as a focus change for the gate (libnx's wait inside the
// library applet may take its focus messages: in run A's P16 only one InFocus was logged)
void system_keyboard_returned()
{
    g_la_return_tick = armGetSystemTick();
    flush_focus_log();
    nx_logf("nx: launcher: library applet returned (the system keyboard); focus now %s",
            focus_name((int)appletGetFocusState()));
}

// What the player chose: Play or Quit to hbmenu ends the main loop; the exit itself is nx_main's
nx_next g_choice = NX_NEXT_NONE;
bool g_chosen = false;   // Play or Quit to hbmenu was chosen (false at the loop's end: the system asked to exit)

void choose(nx_next next)
{
    g_choice = next;
    g_chosen = true;
    brls::Application::quit();
}

// The menu sounds (M4b Task 10): FF7's own, or the mods', decoded on borealis' pool; the player is borealis' AudioPlayer
// (SwitchPlatform::setAudioPlayer, patches/borealis/nx-0002) over audren, opened on the first sound. The launcher owns
// both: the platform does not delete the player, so finish() can close audren after borealis has gone and before the
// heap-lease wait. menu_sounds (config/launcher.json) sets set_enabled; Settings calls host::set_menu_sounds for a change.
// The bank is loaded by the UI (host::menu_sounds_bank; ui/app.cpp's follow_menu_sounds, Task 16): first after ui::start's
// file steps (a .old placement recovered, the mod cache cleared at start), then whenever profile.xml has changed.
Sfx::Bank* g_sfx_bank = nullptr;
NxAudioPlayer* g_audio = nullptr;

void install_menu_sounds()
{
    const ff7l::Paths paths = ff7l::Paths::sd();
    ff7l::LauncherSettings settings(paths.config("launcher.json"));
    std::string why;
    settings.load(&why);
    g_sfx_bank = new Sfx::Bank();
    g_audio = new NxAudioPlayer(*g_sfx_bank);
    g_audio->set_enabled(settings.get_bool("menu_sounds"));
    // No toggle: a fix (Task 14). One D-pad press is two of borealis' buttons, the raw direction (no action: the error
    // sound) and its NAV twin (the move: the focus chime); the player drops the error when both are held (Sfx::dpad_echo)
    g_audio->set_dpad_probe([](unsigned* raw, unsigned* nav) {
        const brls::ControllerState& st = brls::Application::getControllerState();
        *raw = (st.buttons[brls::BUTTON_UP] ? Sfx::DIR_UP : 0u) | (st.buttons[brls::BUTTON_RIGHT] ? Sfx::DIR_RIGHT : 0u) |
               (st.buttons[brls::BUTTON_DOWN] ? Sfx::DIR_DOWN : 0u) | (st.buttons[brls::BUTTON_LEFT] ? Sfx::DIR_LEFT : 0u);
        *nav = (st.buttons[brls::BUTTON_NAV_UP] ? Sfx::DIR_UP : 0u) | (st.buttons[brls::BUTTON_NAV_RIGHT] ? Sfx::DIR_RIGHT : 0u) |
               (st.buttons[brls::BUTTON_NAV_DOWN] ? Sfx::DIR_DOWN : 0u) | (st.buttons[brls::BUTTON_NAV_LEFT] ? Sfx::DIR_LEFT : 0u);
    });
    // No toggle: a fix (Q-M4b-4 F1). A touch tap is the focus sound at the press and the click at the release, both the
    // cursor: the player drops the focus sound while the input is touch (Sfx::touch_echo)
    g_audio->set_touch_probe([]() { return brls::Application::getInputType() == brls::InputType::TOUCH; });
    static_cast<brls::SwitchPlatform*>(brls::Application::getPlatform())->setAudioPlayer(g_audio);
}

// Closes audren (the voices, the mempool detached and removed, audrvClose, audrenExit, then the memory freed), on this, the
// main thread. Not from a destructor or an atexit handler: nothing here may be left lent to a service at process exit.
// Borealis' thread pool, which runs the bank's load, is gone by now (Application::exit), so nothing reads the bank.
//
// g_failed_in_exit (set in run_borealis' catch when the failure was inside borealis' own exit): borealis' pool may still
// be running the bank's load. Audren is closed all the same, but the player and the bank are left alive (leaked, on purpose): the
// load and a late play must not find them freed.
void close_menu_sounds()
{
    if (g_audio) g_audio->close();
    if (g_failed_in_exit) return;
    delete g_audio;
    g_audio = nullptr;
    delete g_sfx_bank;
    g_sfx_bank = nullptr;
}

void show_unsafe_dialog()
{
    auto* dialog = new brls::Dialog(UNSAFE_TEXT);
    dialog->addButton("OK", []() {});
    dialog->open();
}

// M4b fix round 6: Play's fail-safe, on the main thread (host::play_commit), borealis still up. Everything that lent heap
// to a service and can go now goes: the downloads (the UI has already stopped them: DownloadQueue::shutdown before the
// engine files, request_shutdown after; ui/app.cpp), the keyboard (openForText blocks this thread, so it is closed by now; g_swkbd_open
// says so), the menu sounds' audren (the player stays, silent: finish() deletes it), the sockets (nifm stays: it lends
// nothing). Then the watched leases get PLAY_LEASE_WAIT_MS to be given back. True: Play goes ahead. False: no
// teardown, no next load; the dialog says what to do and Play stays disabled for this launcher start (the rest of the
// page still works, offline and silent). FF7NX_L_FAILSAFE=0: true at once, round 5's Play.
bool play_is_safe()
{
    if (!g_ab.failsafe) return true;
    if (g_play_refused) {
        nx_logf("nx: launcher: Play refused: the fail-safe stopped a Play earlier in this launcher start");
        show_unsafe_dialog();
        return false;
    }
    if (g_swkbd_open) {   // cannot happen (the keyboard blocks this thread); refused rather than closed under it
        nx_logf("nx: launcher: Play refused: the system keyboard is still open");
        return false;
    }
    if (g_audio) g_audio->close();
    nx_launcher_services_close_sockets();
    unsigned still = 0;
    unsigned long long bytes = 0;
    const int checked = nx_launcher_play_leases(PLAY_LEASE_WAIT_MS, &still, &bytes);
    const nx_fs_action a = nx_failsafe_action(NX_FS_AT_PLAY, checked, still, NX_NEXT_PLAY, 1, 0);
    if (a == NX_FS_PROCEED) return true;
    g_play_refused = true;
    nx_logf("nx: launcher: FAIL-SAFE at Play (%s): %u lease(s), %llu KB still held after %u ms: no teardown and no next "
            "load; the dialog asks for HOME -> Close, and Play stays disabled (FF7NX_L_FAILSAFE=0 turns this off)",
            nx_failsafe_action_name(a), still, bytes >> 10, PLAY_LEASE_WAIT_MS);
    show_unsafe_dialog();
    return false;
}

// M4b fix round 6: the fail-safe after the teardown. Heap is still lent and the exit would load this NRO again, whose
// heap starts where the launcher's did (Play); hbloader would read hbmenu into the same heap too (nx-hbloader main.c
// loadNro: nrobuf = g_heapAddr), so the process neither sets a next load nor returns to hbmenu. It stays alive with nothing on screen (borealis has gone; no new service is opened for a message) and pumps
// the applet loop until the system asks it to exit (HOME -> Close: appletMainLoop false, through the exit lock). Then
// it returns and nx_main's normal exit() runs with no next load; userAppExit releases the lock and the system ends the
// process (applet.h: the exit is delayed until appletUnlockExit). Without the exit lock (FF7NX_L_EXITLOCK=0) the
// system ends the process at HOME -> Close directly. The arena is looked at again each second, quietly; a change is
// logged (a lease given back late does not restart Play: only HOME -> Close ends this).
void stay_until_exit_request(unsigned still)
{
    nx_logf("nx: launcher exit: FAIL-SAFE after the teardown: %u block(s) still lent: no next load and no return to "
            "hbmenu (hbloader loads either into this heap). The screen stays black until HOME -> Close", still);
    std::fflush(stdout);
    const u64 freq = armGetSystemTickFreq(), t0 = armGetSystemTick();
    u64 last = t0;
    unsigned seen = still;
    while (appletMainLoop()) {
        svcSleepThread(50 * 1000000ull);
        const u64 now = armGetSystemTick();
        if (now - last < freq) continue;
        last = now;
        const unsigned n = nx_launcher_heap_leases_now();
        if (n != seen)
            nx_logf("nx: launcher exit: FAIL-SAFE: %u block(s) still lent after %llu s (was %u); still waiting for "
                    "HOME -> Close", n, (unsigned long long)((now - t0) / freq), seen);
        seen = n;
    }
    nx_logf("nx: launcher exit: FAIL-SAFE: the system asked the program to exit after %llu s (%u block(s) still lent): "
            "exit() with no next load", (unsigned long long)((armGetSystemTick() - t0) / freq), seen);
}

// The launcher's applet hooks out of libnx's list (the exit hook, and round 7's focus hook with it), before each of
// finish()'s returns
void unhook_exit_request()
{
    if (g_exit_hooked) appletUnhook(&g_exit_hook);
    g_exit_hooked = false;
    if (g_focus_hooked) appletUnhook(&g_focus_hook);
    g_focus_hooked = false;
}

// Fix B's second half (round 7, q-m4b-3-focus-investigation.md 2.2 step 3), in finish() before its decision, so
// before nx_main's exit(): the applet messages still queued are taken, each named, for at most DRAIN_MS, stopping
// early once focus has been InFocus for DRAIN_FOCUS_HELD_MS. It is appletMainLoop's own two steps (appletGetMessage,
// appletProcessMessage), so each message can be named; the launcher's hooks see them as before. An exit request taken
// here sets g_exit_requested (the exit hook does too), so the fail-safe's decision gives NX_FS_NO_NEXT_LOAD_EXIT: no
// next load. Logs the focus state before exit() and leaves the focus numbers for nextload.txt
// (nx_exit_set_nextload_note: memory only; nx_exit.c's existing write takes them). FF7NX_L_DRAIN=0: no pump, the line
// and the numbers all the same. It opens nothing and holds nothing: the applet proxy is libnx's own.
constexpr unsigned DRAIN_MS = 500;
constexpr unsigned DRAIN_FOCUS_HELD_MS = 200;

const char* applet_message_name(u32 m)
{
    switch (m) {
    case AppletMessage_ExitRequest: return "ExitRequest";
    case AppletMessage_FocusStateChanged: return "FocusStateChanged";
    case AppletMessage_Resume: return "Resume";
    case AppletMessage_OperationModeChanged: return "OperationModeChanged";
    case AppletMessage_PerformanceModeChanged: return "PerformanceModeChanged";
    case AppletMessage_RequestToDisplay: return "RequestToDisplay";
    case AppletMessage_CaptureButtonShortPressed: return "CaptureButtonShortPressed";
    case AppletMessage_AlbumScreenShotTaken: return "AlbumScreenShotTaken";
    case AppletMessage_AlbumRecordingSaved: return "AlbumRecordingSaved";
    default: return nullptr;
    }
}

void settle_before_exit(const LauncherAB& ab)
{
    const u64 t0 = armGetSystemTick();
    unsigned msgs = 0;
    bool exit_req = false;
    char types[192] = "";
    size_t at = 0;
    // Round 8 (review minor 4): pump only after borealis' own exit has run. On its failure paths SwitchPlatform may
    // still be alive, with its hook in libnx's list; a drained message would then reach a half torn-down borealis.
    const bool pump = ab.drain && g_borealis_exited;
    if (pump) {
        for (;;) {
            u32 m = 0;
            while (!exit_req && R_SUCCEEDED(appletGetMessage(&m))) {
                msgs++;
                const char* name = applet_message_name(m);
                if (at < sizeof types) {
                    const int n = name ? std::snprintf(types + at, sizeof types - at, "%s%s", at ? " " : "", name)
                                       : std::snprintf(types + at, sizeof types - at, "%s%u", at ? " " : "", (unsigned)m);
                    if (n > 0) at += (size_t)n;
                }
                if (!appletProcessMessage(m)) exit_req = true;   // ExitRequest: the hooks ran, appletMainLoop's false
            }
            if (exit_req) break;
            const u64 now = armGetSystemTick(), last = last_focus_event_tick();
            if (appletGetFocusState() == AppletFocusState_InFocus &&
                (!last || ticks_ms(now - last) >= DRAIN_FOCUS_HELD_MS))
                break;
            if (ticks_ms(now - t0) >= DRAIN_MS) break;
            svcSleepThread(10 * 1000000ull);
        }
    }
    if (exit_req) g_exit_requested.store(true);
    flush_focus_log();
    const u64 now = armGetSystemTick(), last = last_focus_event_tick();
    const unsigned long long held = ticks_ms(now - (last ? last : g_start_tick));
    const int focus = (int)appletGetFocusState();
    nx_logf("nx: launcher exit: before exit(): focus %s held %llu ms, %u applet message(s) drained (%s), operation mode "
            "%d, exit request %d (%s, %llu ms)", focus_name(focus), held, msgs, msgs ? types : "none",
            (int)appletGetOperationMode(), g_exit_requested.load() ? 1 : 0,
            !ab.drain ? "FF7NX_L_DRAIN=0: not drained" : pump ? "drained" : "not drained: borealis did not exit normally",
            (unsigned long long)ticks_ms(now - t0));
    nx_exit_set_nextload_note(g_la_shown, focus == AppletFocusState_InFocus ? held : 0, msgs,
                              ab.focus_sdl ? "sdl" : "default");   // memory only: the arm named in a FAILED RELAUNCH line
}

// The end of every borealis path, before nx_main's exit: the convergence, the services closed, what the GPU driver left
// open, then the wait for heap still lent to a service (the socket service's transfer memory is handed back to malloc by
// socketExit before bsd has let go of it), then the fail-safe's decision (round 6). Returns where the exit goes.
nx_next finish(const LauncherAB& ab, nx_next next)
{
    close_menu_sounds();   // first: the audio service lets go of the mempool before anything else is wound down
    if (ab.converge) converge_before_exit();
    if (g_http_inited) ff7l::http::global_cleanup();   // M4b-R5: after the queue's shutdown and borealis' exit
    g_http_inited = false;
    nx_launcher_services_exit();
    // S1b P1: on Switch 1 borealis draws through deko3d, whose device holds libnx's nv service (and its 8 MB transfer
    // memory, heap pages lent away) until borealis' exit deletes it. hbloader loads the next NRO (hbmenu, or this one
    // with --play) into this heap, so a device a failed exit left alive would crash it, as switch-mesa's did (Q-S1-2
    // run 2). Logged on every way out (nv open or closed, the heap walk), and closed here if still open: before the
    // lease wait, so an open nv never counts as a stuck lease. Switch 2: one line (OunceVK's teardown is its own).
    nx_gpu_teardown("launcher");
    int checked = 0;
    const unsigned still = nx_launcher_heap_leases((ab.converge || ab.failsafe) ? LEASE_WAIT_MS : 0, &checked);
    std::fflush(stdout);
    settle_before_exit(ab);   // round 7, Fix B: the queued applet messages and the focus, logged before exit()
    const bool exit_requested = g_exit_requested.load();
    const nx_fs_action a =
        nx_failsafe_action(NX_FS_AFTER_TEARDOWN, checked, still, next, ab.failsafe, exit_requested ? 1 : 0);
    if (a == NX_FS_NO_NEXT_LOAD_EXIT) {
        nx_logf("nx: launcher exit: FAIL-SAFE: the system asked the program to exit after %s was chosen (%u block(s) "
                "still lent): exit() with no next load", nx_next_name(next), still);
        unhook_exit_request();
        return NX_NEXT_NONE;
    }
    if (a == NX_FS_NO_NEXT_LOAD_WAIT) {
        stay_until_exit_request(still);
        unhook_exit_request();
        return NX_NEXT_NONE;
    }
    unhook_exit_request();
    if (exit_requested && next != NX_NEXT_NONE)
        nx_logf("nx: launcher exit: the system asked the program to exit after %s was chosen; the exit goes ahead (%s)",
                nx_next_name(next), ab.failsafe ? "not a Play or Launcher load" : "FF7NX_L_FAILSAFE=0");
    if (still)
        nx_logf("nx: launcher exit: %u block(s) still lent; exit to %s goes ahead (%s)", still, nx_next_name(next),
                ab.failsafe ? "the fail-safe holds back only a Play or Launcher load" : "FF7NX_L_FAILSAFE=0");
    return next;
}

// S1b P4: the launcher's window size in nx.log, at the start and at each change (a dock or an undock: on Switch 1
// deko3d's resetFramebuffer, which borealis logs only to launcher.log). From the main loop: borealis' two statics and
// libnx's cached operation mode, no IPC.
unsigned g_window_w = 0, g_window_h = 0;

void log_window_size()
{
    const unsigned w = brls::Application::windowWidth, h = brls::Application::windowHeight;
    if (w == g_window_w && h == g_window_h) return;
    const bool start = g_window_w == 0 && g_window_h == 0;
    g_window_w = w;
    g_window_h = h;
    nx_logf("nx: launcher: window %ux%u (%s)%s", w, h,
            appletGetOperationMode() == AppletOperationMode_Console ? "docked" : "handheld", start ? " at the start" : "");
}

nx_next run_borealis(const LauncherAB& ab);

}  // namespace

// What the launcher's pages ask of this file (ui/launcher_host.hpp), on the main thread
namespace ff7l::host {

// Q-M4b-3 Fix B: the focus-settle gate (logs the focus timeline; a wait is shown on Home's Play row)
bool play_gate()
{
    return play_gate_go();
}

// The engine files are written (ui/app.cpp). Task 14 fix round 1: the gate is asked again here, at the moment Play is
// really chosen: the download confirm and the write sit between Play's click and this, and a HOME round trip in that
// time must be judged like one before the click (the gate's log line then times the real Play). A wait stops nothing:
// request_shutdown (M4b-R5's first step: every curl transfer aborts) runs only once the gate has let Play through, right
// before the fail-safe closes the sockets. Refused: the fail-safe's dialog shows and Play stays disabled this start; the
// UI withdraws the shutdown request and restores the downloads (L7). The sockets are opened again only when
// nx_reopen_sockets_action allows it (fix round 1: never while the socket's own lease is still held, nor once an exit
// is chosen or requested): Refused, else RefusedOffline (the downloads wait for the next start).
Commit play_commit()
{
    if (!play_gate_go()) return Commit::Wait;
    ff7l::request_shutdown();
    if (play_is_safe()) choose(NX_NEXT_PLAY);
    if (g_chosen && g_choice == NX_NEXT_PLAY) return Commit::Playing;
    const int open = nx_launcher_services_sockets_open();
    const int lease = open ? 0 : nx_launcher_socket_lease_held();
    const nx_reopen_action a = nx_reopen_sockets_action(open, g_chosen ? 1 : 0, g_exit_requested.load() ? 1 : 0, lease);
    nx_logf("nx: launcher: Play refused: sockets %s (socket lease %s)", nx_reopen_sockets_action_name(a),
            lease > 0 ? "held" : lease == 0 ? "not held" : "unknown");
    bool online = nx_reopen_sockets_online(a) != 0;
    if (a == NX_REOPEN_YES) online = nx_launcher_services_reopen_sockets() != 0;   // (a failed open logs and stays offline)
    return online ? Commit::Refused : Commit::RefusedOffline;
}

void quit()
{
    choose(NX_NEXT_NONE);
}

bool exit_chosen()
{
    return g_chosen || g_exit_requested.load();
}

bool play_gate_waiting()
{
    return g_play_waiting;
}

void set_menu_sounds(bool on)
{
    if (g_audio) g_audio->set_enabled(on);
}

Sfx::Bank* menu_sounds_bank()
{
    return g_sfx_bank;
}

void set_play_row(brls::DetailCell* row)
{
    if (!row) g_play_waiting = false;   // the row is ui::show_play_row's (home_tab.cpp); Home gone: nothing to mark
}

// Every launcher text entry (M4b-R32): the in-app keyboard; the system keyboard (a library applet) only past
// FF7NX_L_KBD=system. Task 14's pages have no text field yet (Get mods, Task 15, is the first): ff7l_text_input_root
// (below) keeps this and system_keyboard() in the NRO through --gc-sections, so tests/nx/test_launcher_no_libapplet.py's
// ELF check still sees the one allowed getImeManager call.
void text_input(const std::string& title, const std::string& initial, size_t max_len,
                                              std::function<void(const std::string&)> on_ok)
{
    if (!g_ab.kbd_system) return text_with_keyboard(title, initial, max_len, std::move(on_ok));
    // swkbdShow blocks this (the main) thread until the keyboard closes; a cancel calls no callback. Its work buffer is
    // heap lent to the keyboard applet and freed by swkbdClose without a wait: the lease watch records any of it still
    // lent once the keyboard has gone, and Play waits for it (M4b fix round 6)
    bool done = false;
    {
        SwkbdOpen kb_open;            // g_swkbd_open for the scope, a throw included
        NxLeaseWatch watch("swkbd");  // ends with the scope (before g_swkbd_open is cleared), a throw included
        done = system_keyboard()->openForText(
            [on_ok](std::string text) {
                nx_logf("nx: launcher: swkbd done (%zu chars)", text.size());
                if (on_ok) on_ok(text);
            },
            title, "", (int)max_len, initial);
    }
    system_keyboard_returned();
    if (!done) nx_logf("nx: launcher: swkbd done (0 chars): cancelled, or the keyboard did not open");
}

}  // namespace ff7l::host

// No toggle: a link root, no behaviour. src/nx/CMakeLists.txt links with --require-defined=ff7l_text_input_root, so the
// section holding this pointer, and through it text_input and system_keyboard(), survive --gc-sections while no page
// calls text_input yet (GCC ignores __attribute__((retain)) for this target).
extern "C" {
extern void (*const ff7l_text_input_root)(const std::string&, const std::string&, size_t,
                                          std::function<void(const std::string&)>);
void (*const ff7l_text_input_root)(const std::string&, const std::string&, size_t,
                                   std::function<void(const std::string&)>) = &ff7l::host::text_input;
}

extern "C" nx_next nx_launcher_run(void)
{
    const LauncherAB ab = read_ab();
    g_ab = ab;
    log_ab(ab);
    if (ab.stub) {
        nx_logf("nx: launcher A/B: FF7NX_LAUNCHER_UI=stub: M4a's console page, no borealis and no launcher services");
        return nx_stub_launcher_run();
    }
    redirect_stdio();
    nx_launcher_services_set_exit_lock(ab.exit_lock);
    return run_borealis(ab);
}

namespace {

// #118 Quick Launch: B is read from this process' own pad (shared memory; libnx's existing hid session, no new IPC
// session) from the top of main (nx_launcher_sample_b, on a start with no argument), then in run_borealis and on every
// main-loop pass, up to the decision; B down in any sample is "held". One PadState for the whole window. All
// constant-initialised (zero) file-scope data: nothing is made or run at exit.
PadState g_qpad;
bool g_qpad_ready = false;
bool g_q_decided = false;
ff7l::Play::BSamples g_q_samples;

// #118 diagnostics (evidence only, the decision never reads it): every sample's raw readings, in a fixed array
// (constant-initialised zero, nothing at exit), written to nx.log at the decision.
constinit ff7l::Play::BTrace g_qtrace;   // constinit: no startup initialiser, and BTrace has no destructor to run at exit
u64 g_qtrace_t0 = 0;

// the latest npad state of one id from HID shared memory (libnx's existing mapping), by the style the id reports
ff7l::Play::BSrcReading read_npad(HidNpadIdType id)
{
    ff7l::Play::BSrcReading r;
    if (hidGetSharedmemAddr() == nullptr) return r;
    r.style = hidGetNpadStyleSet(id);
    HidNpadCommonState st = {};
    size_t got = 0;
    // the first style bit set picks the lifo (a style with several bits reads only that one; r.via says which)
    if (r.style & HidNpadStyleTag_NpadHandheld) { r.via = 'H'; got = hidGetNpadStatesHandheld(id, &st, 1); }
    else if (r.style & HidNpadStyleTag_NpadFullKey) { r.via = 'F'; got = hidGetNpadStatesFullKey(id, &st, 1); }
    else if (r.style & HidNpadStyleTag_NpadJoyDual) { r.via = 'D'; got = hidGetNpadStatesJoyDual(id, &st, 1); }
    else if (r.style & HidNpadStyleTag_NpadJoyLeft) { r.via = 'L'; got = hidGetNpadStatesJoyLeft(id, &st, 1); }
    else if (r.style & HidNpadStyleTag_NpadJoyRight) { r.via = 'R'; got = hidGetNpadStatesJoyRight(id, &st, 1); }
    if (got > 0) {
        r.have = true;
        r.sampling = st.sampling_number;
        r.buttons = st.buttons;
        r.attributes = st.attributes;
    }
    return r;
}

void sample_b()
{
    if (g_q_decided) return;
    bool first = false;
    if (!g_qpad_ready) {
        // register the styles and ids first: borealis' own padConfigureInput only runs inside createWindow, so without
        // this the samples before it may read nothing (the same call as nx_launch.c's; idempotent with borealis')
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        padInitializeDefault(&g_qpad);   // player 1 and handheld, one pad for every sample
        g_qpad_ready = true;
        first = true;
    }
    padUpdate(&g_qpad);
    const u64 buttons = padGetButtons(&g_qpad);
    g_q_samples.add((buttons & HidNpadButton_B) != 0);

    ff7l::Play::BTraceSample x;
    const u64 now = armGetSystemTick();
    if (first) g_qtrace_t0 = now;
    x.ms = (unsigned)(armTicksToNs(now - g_qtrace_t0) / 1000000ull);
    x.pad_buttons = buttons;
    x.pad_connected = padIsConnected(&g_qpad);
    x.pad_style = padGetStyleSet(&g_qpad);
    x.pad_attributes = padGetAttributes(&g_qpad);
    x.hh = read_npad(HidNpadIdType_Handheld);
    x.p1 = read_npad(HidNpadIdType_No1);
    g_qtrace.add(x);
    // the ids the pad does not read (No2..No8, Other): totals only
    static const HidNpadIdType kOther[ff7l::Play::BTrace::kOtherIds] = {
        HidNpadIdType_No2, HidNpadIdType_No3, HidNpadIdType_No4, HidNpadIdType_No5,
        HidNpadIdType_No6, HidNpadIdType_No7, HidNpadIdType_No8, HidNpadIdType_Other};
    for (unsigned i = 0; i < ff7l::Play::BTrace::kOtherIds; i++) g_qtrace.add_other(i, read_npad(kOther[i]));
    // the first sample is taken at the top of main, before the log opens: keep the environment, log it with the summary
    if (first) g_qtrace.set_env(hidGetSharedmemAddr() != nullptr, (int)appletGetOperationMode(), (int)appletGetFocusState());
}

void log_b_trace()
{
    ff7l::Play::summarize_b_trace(g_qtrace, [](const char *line) { nx_logf("%s", line); });
}

}  // namespace

extern "C" void nx_launcher_sample_b(void) { sample_b(); }

namespace {

nx_next run_borealis(const LauncherAB& ab)
{
    sample_b();
    nx_launcher_services_init();
    // M4b-R5: curl's global state on the main thread, right after the services (no thread runs yet); finish() undoes it
    g_http_inited = ff7l::http::global_init();
    if (!g_http_inited) nx_logf("nx: launcher: http::global_init failed: downloads will fail this start");
    appletHook(&g_exit_hook, on_exit_hook, nullptr);   // before borealis' and SDL's: the order does not matter
    g_exit_hooked = true;
    g_start_tick = armGetSystemTick();   // round 7: the focus timeline (on_focus_hook), unhooked with the exit hook
    g_focus_state = (int)appletGetFocusState();
    // No toggle: a memory-only list node (no IPC), the focus timeline's and the census's source; the things that depend on
    // it have switches (FF7NX_L_SETTLE_MS=0, FF7NX_L_DRAIN=0)
    appletHook(&g_focus_hook, on_focus_hook, nullptr);
    g_focus_hooked = true;
    nx_logf("nx: launcher: focus at the start: %s; text entry uses %s; Play settles %u ms after a focus change",
            focus_name(g_focus_state), ab.kbd_system ? "the system keyboard (FF7NX_L_KBD=system: a library applet)"
                                                     : "the in-app keyboard (no library applet)", ab.settle_ms);
    try {
        if (!brls::Application::init()) {
            nx_logf("nx: launcher: borealis could not start (Application::init)");
            return finish(ab, NX_NEXT_NONE);
        }
        g_stage = Stage::Inited;
        brls::Application::getExitEvent()->subscribe([]() { g_stage = Stage::Exiting; });
        sample_b();
        brls::Application::createWindow("FF7 Recomp NX");
        g_stage = Stage::Window;
        sample_b();
        // Round 8 (Q-M4b-3 try 7): createWindow has run SDL's SWITCH_VideoInit (SuspendHomeSleepNotify) after borealis'
        // SwitchPlatform (NoSuspend). FF7NX_L_FOCUSMODE=sdl keeps that (Switch 2 only); the default is libnx's own
        // SuspendHomeSleep. On Switch 1 (deko3d, no SDL) the mode to replace is SwitchPlatform's NoSuspend.
        // One public libnx call on the main thread, before any focus can be lost; nothing in the exit path.
        if (ab.focus_sdl) {
            nx_logf("nx: launcher: focus mode left as SDL set it (SuspendHomeSleepNotify)");
        } else {
            const Result rc = appletSetFocusHandlingMode(AppletFocusHandlingMode_SuspendHomeSleep);
            nx_logf("nx: launcher: focus mode SuspendHomeSleep after createWindow rc 0x%x", (unsigned)rc);
        }
        nx_logf("nx: launcher: borealis up (%ux%u)", brls::Application::windowWidth, brls::Application::windowHeight);
        log_window_size();
        nx_heap_log_usage();
        install_menu_sounds();

        ff7l::ui::start(ff7l::Paths::sd(), FF7NX_VERSION);   // the start-up steps, the core objects, the TabFrame
        bool first = true;
        sample_b();
        while (brls::Application::mainLoop()) {
            sample_b();   // #118: every pass until the decision (the first runs just after the first frame was drawn)
            flush_focus_log();   // round 7: each focus change as it came (the hook only records)
            log_window_size();   // S1b P4: a dock change
            poll_play_gate();
            if (first) {   // the idle heap, 3 s after the first frame (borealis' and the UI's cost)
                first = false;
                brls::delay(3000, []() { nx_heap_log_usage(); });
                // #118 Quick Launch: about 1 s after the first frame the decision is made from every B sample taken since
                // the process started (the player holds B through the black screen and may let go as the launcher shows);
                // the UI decides, logs and plays. Runs from the main loop: nothing near the exit path.
                brls::delay(1000, []() {
                    sample_b();
                    g_q_decided = true;
                    log_b_trace();
                    ff7l::ui::quick_launch(nx_launcher_cold_start() != 0, g_q_samples);
                });
            }
        }
    } catch (const std::exception& e) {
        // borealis' fatal() throws (a missing XML file or view, a failed window). Its threads must end before the
        // process exit, or nx_exit.c falls to svcExitProcess: the task loop and thread pool (Threading::start), and
        // once the window is up the platform's (the NVK device thread, ended by vkDestroyInstance in the video
        // context; SwitchInputManager's system button thread, joined by its destructor), which only
        // Application::exit's `delete platform` ends. exit() is private: quit() and one mainLoop pass run it, as a
        // normal quit does.
        nx_logf("nx: launcher: borealis failed: %s", e.what());
        switch (g_stage) {
        case Stage::None:
            break;
        case Stage::Inited:
            // no window: only the workers can be stopped; a half-made video context's threads, if any, remain
            brls::ThreadPool::shutdownGlobal();
            brls::Threading::stop();
            nx_logf("nx: launcher: borealis' worker threads stopped after the failure (no window)");
            break;
        case Stage::Window:
            try {
                brls::Application::quit();
                while (brls::Application::mainLoop()) {
                }
                nx_logf("nx: launcher: borealis shut down after the failure (Application::exit)");
            } catch (const std::exception& e2) {
                nx_logf("nx: launcher: borealis' shutdown after the failure failed too: %s", e2.what());
                g_failed_in_exit = true;   // the second exit threw: the bank and player stay alive (close_menu_sounds)
            }
            break;
        case Stage::Exiting:
            g_failed_in_exit = true;
            nx_logf("nx: launcher: the failure was inside borealis' exit: not run again");
            break;
        }
        return finish(ab, NX_NEXT_NONE);
    }
    // mainLoop returned false: borealis has run Application::exit (its activities, worker threads and platform: the
    // renderer, Vulkan on Switch 2 or deko3d on Switch 1, and the window) before returning
    g_borealis_exited = true;
    if (!g_chosen) nx_logf("nx: launcher: the system asked the program to exit");
    else if (g_choice == NX_NEXT_NONE) nx_logf("nx: launcher: Exit");
    return finish(ab, g_choice);
}

}  // namespace
