/* nx_platform.c - the Switch's ff7_platform_* (src/host/ff7_boot.h): the window, display size, focus park, pad,
 * keyboard and rumble, for Switch 2 (libounce) and Switch 1 (libnx; the differences behind __SWITCH2__). Pure steps
 * are in nx_pad_map.c, nx_display.c and nx_display_target.c (tested on the Mac); this file is the console side. In
 * nx_game_platform: the game NRO gets ff7_pad_finish from ff7_core, the bring-up NRO from its nx_bringup_rt
 * (src/nx/CMakeLists.txt). */
#include "ff7_boot.h"
#include "ff7_pad_common.h"
#include "nx_display.h"
#include "nx_display_target.h"
#include "nx_exit.h"

int nx_exit_thread_count(void) __attribute__((weak));   /* the game NRO's nx_exit.c; see ff7_platform_stats */
#include "nx_frames.h"
#include "nx_guest_window.h"
#include "nx_heap.h"
#include "nx_log.h"
#include "nx_pad_map.h"
#include "nx_rumble.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

/* The game's audio while parked (src/hle/ff7_dsound.c, FFNx's audio.cpp), as the Android layer uses them. */
extern void ff7_dsound_suspend(int on) __attribute__((weak));
extern void ff7r_ffnx_audio_suspend(int on) __attribute__((weak));
/* The game's driver mode (src/ffnx_port/test_title.cpp); absent in the bring-up NRO (no FFNx there): mode -1. */
extern int ff7_current_mode(void) __attribute__((weak));
/* 1 while the quick menu holds the game with its sound paused (src/ffnx_port/quickmenu.cpp, FF7_QUICKMENU_PAUSE); absent
 * in the bring-up NRO. A park that ends while it holds leaves the sound paused: the menu's resume turns it on. */
extern int ff7_quickmenu_paused(void) __attribute__((weak));
/* Applet messages (focus, operation mode, exit request) are pumped by nx_main.c's main thread, the only caller of
 * appletMainLoop: the park below and a display-size change both depend on that pump to refresh what
 * appletGetFocusState and nwindowGetDimensions read. The game thread only reads. */
static NWindow *g_nw;
static nx_display g_disp;
static int g_parked;
static int g_hooks_logged;
static PadState g_pad;
static Mutex g_pad_lock;   /* the rumble state below has its own lock, g_rum_lock */
static uint64_t g_phys_buttons;   /* the player's buttons as XInput bits, before ff7_pad_finish (M2-R20) */
static int g_layout;              /* 0 Nintendo, 1 Xbox positions: FF7NX_PAD_LAYOUT=xbox in env.txt */
static int g_inited;
static uint8_t g_map[NX_BUTTON_MAP_N] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 };   /* config/buttons.txt (M4b-R12); identity if none */
static int g_allow_120 = 1;       /* FF7NX_120HZ=0 in env.txt turns the 120 Hz request off (M4b-R13) */
static int g_120_logged_off;
static int g_fr_max = 60;         /* the ceiling nwindowSetFrameRates last accepted */
static int g_fr_tried = 60;       /* the ceiling it was last asked for, accepted or not: a failure is not retried every frame */
#ifndef __SWITCH2__
static int g_120_logged_s1;       /* Switch 1 (libnx: no nwindowSetFrameRates): the skipped 120 request, logged once */
static int g_win_mode = -1;       /* Switch 1: the operation mode the window's size was last asked for */
static nx_dims g_win;             /* Switch 1: that size (nx_display_target), the one ff7_platform_window reports */
#endif

/* FFNx's ff7_fps_limiter once its config is read, else -1 (src/ffnx_port/ffnx_boot.cpp); absent in the bring-up NRO. */
extern long ff7_ffnx_fps_limiter(void) __attribute__((weak));

/* config/buttons.txt, read once: one line "map=i0,...,i9". No file is the identity (M4a behaviour); a file that is not a
 * valid permutation is logged and ignored. */
static void read_button_map(void)
{
    char buf[128];
    size_t n = 0;
    FILE *f = fopen(NX_DIR "/config/buttons.txt", "rb");
    if (f) { n = fread(buf, 1, sizeof buf - 1, f); fclose(f); }
    buf[n] = 0;
    if (!f) { nx_logf("nx: button map identity (config/buttons.txt)"); return; }
    if (!nx_button_map_parse(buf, g_map)) { nx_logf("nx: button map invalid (config/buttons.txt): identity"); return; }
    char csv[48];
    int o = 0;
    for (int i = 0; i < NX_BUTTON_MAP_N; i++) o += snprintf(csv + o, sizeof csv - (size_t)o, "%s%d", i ? "," : "", g_map[i]);
    nx_logf("nx: button map %s (config/buttons.txt)", csv);
}

/* ff7r_display_hz (defined below) feeds boosters.cpp's catch-up. Written and read on the game thread only; the exit-time
 * write in nx_display_withdraw_120hz runs after that thread has ended, as g_fr_max's does. Logged once per change.
 * Re-checked every frame step: appletGetOperationMode is a cached read (updated by appletMainLoop when the mode-change
 * message arrives, as window_size_step relies on), and a dock or undock at 120 FPS changes what the screen shows. */
extern float ff7r_display_hz;
static void set_display_hz(int handheld)
{
    const float hz = nx_catch_up_hz(g_fr_max, handheld);
    if (ff7r_display_hz == hz) return;
    ff7r_display_hz = hz;
    nx_logf("nx: display rate %d Hz for catch-up", (int)hz);
}

/* The frame rate request (M4b-R13; passed on the console, Q-M4b-4 run 1: rc 0x0 at limiter 4, the counter near 120,
 * then the withdrawal): 120 when FFNx's limiter is in 120 mode, 60 otherwise, asked again only when the value changes.
 * Needs FFNx's config read, so it runs from the frame step. */
static void frame_rate_step(void)
{
    set_display_hz(appletGetOperationMode() == AppletOperationMode_Handheld);   /* Switch 1: g_fr_max stays 60 */
    if (!ff7_ffnx_fps_limiter) return;
    const long lim = ff7_ffnx_fps_limiter();
    if (lim < 0) return;
    if (!g_allow_120 && !g_120_logged_off) {
        g_120_logged_off = 1;
        nx_logf("nx: 120 Hz off (FF7NX_120HZ=0)");
    }
    const int want = nx_frame_rate_max(lim, g_allow_120);
    if (!nx_frame_rate_should_apply(want, g_fr_tried)) return;
    g_fr_tried = want;
#ifdef __SWITCH2__
    const Result rc = nwindowSetFrameRates(g_nw, (u32)want, 60, true);
    nx_logf("nx: nwindowSetFrameRates(%d,60,vrr) rc 0x%x (fps limiter %ld)", want, (unsigned)rc, lim);
    if (R_SUCCEEDED(rc)) g_fr_max = want;
#else
    /* Switch 1: the display runs at 60 Hz and libnx has no nwindowSetFrameRates; g_fr_max stays 60 */
    if (want > 60 && !g_120_logged_s1) {
        g_120_logged_s1 = 1;
        nx_logf("nx: 120 Hz request skipped (Switch 1: 60 Hz only)");
    }
#endif
}

/* Before exit() on the main thread (nx_main.c): the 120 request is withdrawn with the window still open, since display
 * state left set is one theory for the launcher's Play crash. Not run from an atexit handler or a wrap. */
void nx_display_withdraw_120hz(void)
{
    /* g_fr_max is read without a lock: the game thread, the only writer, has finished or is parked in nx_exit.c's park */
    if (g_fr_max == 60 || !g_nw) return;   /* always on Switch 1, where g_fr_max stays 60 */
#ifdef __SWITCH2__
    const Result rc = nwindowSetFrameRates(g_nw, 60, 60, true);
    nx_logf("nx: 120 Hz request withdrawn at exit rc 0x%x", (unsigned)rc);
#endif
    g_fr_max = 60;
    set_display_hz(0);
}

#ifndef __SWITCH2__
/* Switch 1: libnx's default window is 1280x720, so the operation mode's size (nx_display_target: docked 1920x1080,
 * handheld 1280x720) is asked for at start and again when the mode changes. The change arrives as
 * AppletMessage_OperationModeChanged, which the main thread's appletMainLoop handles by refreshing what
 * appletGetOperationMode returns; this step, on the thread that calls ff7_platform_window, acts on it. Before the
 * renderer's surface exists nwindowSetDimensions takes the size at once; while switch-mesa's surface holds the window's
 * buffers it refuses, and the renderer's reset (the size reported below has changed) makes a new surface and sets the
 * window's size between the two (patches/bgfx/nx-0003). */
static void window_size_step(void)
{
    const int mode = (int)appletGetOperationMode();
    if (mode == g_win_mode) return;
    g_win_mode = mode;
    const int docked = mode == AppletOperationMode_Console;
    g_win = nx_display_target(0, docked);
    const Result rc = nwindowSetDimensions(g_nw, g_win.w, g_win.h);
    nx_logf("nx: window %ux%u (%s): nwindowSetDimensions rc 0x%x%s", (unsigned)g_win.w, (unsigned)g_win.h,
            docked ? "docked" : "handheld", (unsigned)rc,
            R_FAILED(rc) ? " (the renderer's surface holds the window: its reset sets the size)" : "");
}
#endif

static void platform_init(void)
{
    if (g_inited) return;
    g_inited = 1;
    /* FF7NX_G_FOCUSMODE=notify|default (env.txt; M4b Task 2 round 8, Q-M4b-3): the game's mode. Unset or notify: today's
     * SuspendHomeSleepNotify. The game depends on it: only Notify delivers the Background focus state that
     * ff7_platform_frame_window's park (audio suspend, rumble neutral, "game paused") reacts to; under SuspendHomeSleep
     * the process is suspended by the system on HOME and that code never runs. So notify stays the default; default
     * (libnx's SuspendHomeSleep, the launcher's clean mode) is the switch for the console's Quit-from-game arm. */
    const char *fm = getenv("FF7NX_G_FOCUSMODE");
    const int plain = fm && !strcmp(fm, "default");
    if (fm && !plain && strcmp(fm, "notify"))
        nx_logf("nx: FF7NX_G_FOCUSMODE='%s' not known (default or notify): notify", fm);
    Result rc = appletSetFocusHandlingMode(plain ? AppletFocusHandlingMode_SuspendHomeSleep
                                                 : AppletFocusHandlingMode_SuspendHomeSleepNotify);
    nx_logf("nx: appletSetFocusHandlingMode(%s) rc 0x%x", plain ? "SuspendHomeSleep" : "SuspendHomeSleepNotify",
            (unsigned)rc);
    g_nw = nwindowGetDefault();
#ifdef __SWITCH2__
    /* 0x0: the console's default resolution for handheld and docked (1920x1080, up to the TV setting) */
    rc = nwindowSetModeDimensions(g_nw, 0, 0, 0, 0);
    nx_logf("nx: nwindowSetModeDimensions(0,0,0,0) rc 0x%x", (unsigned)rc);
    rc = nwindowSetFrameRates(g_nw, 60, 60, true);
    nx_logf("nx: nwindowSetFrameRates(60,60,vrr) rc 0x%x", (unsigned)rc);
#else
    /* libnx has neither call: the window's size per operation mode (window_size_step), at 60 Hz */
    window_size_step();
#endif
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeAny(&g_pad);
    hidInitializeKeyboard();
    const char *lay = getenv("FF7NX_PAD_LAYOUT");
    g_layout = lay && (!strcmp(lay, "xbox") || !strcmp(lay, "1"));
    nx_logf("nx: pad layout %s", g_layout ? "xbox" : "nintendo");
    read_button_map();
    const char *hz = getenv("FF7NX_120HZ");
    g_allow_120 = !(hz && !strcmp(hz, "0"));
}

void *ff7_platform_window(int *width, int *height)
{
    nx_frames_bgfx_done();   /* S1c Task 14: right after bgfx::frame (FFNx ff7rFrame's surface check), for the battle clock */
    platform_init();
    u32 w = 0, h = 0;
#ifdef __SWITCH2__
    const Result rc = nwindowGetDimensions(g_nw, &w, &h);
    if (R_FAILED(rc)) nx_logf("nx: nwindowGetDimensions failed, rc 0x%x", (unsigned)rc);
#else
    /* the size asked for the operation mode, which the window has once the renderer's reset has run */
    window_size_step();
    w = g_win.w, h = g_win.h;
#endif
    if (nx_display_poll(&g_disp, w, h)) nx_logf("nx: display %ux%u", (unsigned)w, (unsigned)h);
    /* FFNx's renderer compares this size with its own after each frame and calls Renderer::reset() (bgfx::reset)
     * itself on a change (renderer.cpp, "FF7Recomp (#66)"), so returning the new size is the whole reset. */
    if (width) *width = (int)w;
    if (height) *height = (int)h;
    return g_nw;
}

void *ff7_platform_frame_window(void)
{
    platform_init();
    frame_rate_step();
    nx_frames_tick(ff7_current_mode ? ff7_current_mode() : -1);
    nx_rumble_tick();
    nx_focus_action a = nx_focus_step(&g_parked, (int)appletGetFocusState());
    if (a == NX_PARK) {
        nx_logf("nx: in the background (HOME menu or sleep): game paused");
        nx_rumble_neutral("focus park");
        if (!g_hooks_logged && (!ff7_dsound_suspend || !ff7r_ffnx_audio_suspend)) {
            g_hooks_logged = 1;
            nx_logf("nx: WARNING: audio suspend hook(s) not linked (ff7_dsound_suspend %s, ff7r_ffnx_audio_suspend %s): "
                    "that audio keeps playing while parked",
                    ff7_dsound_suspend ? "linked" : "MISSING", ff7r_ffnx_audio_suspend ? "linked" : "MISSING");
        }
        if (ff7_dsound_suspend) ff7_dsound_suspend(1);
        if (ff7r_ffnx_audio_suspend) ff7r_ffnx_audio_suspend(1);
        while (nx_focus_step(&g_parked, (int)appletGetFocusState()) != NX_RESUME)
            svcSleepThread(50ll * 1000 * 1000);   /* nx_main's pump updates the focus state */
        a = NX_RESUME;
    }
    if (a == NX_RESUME) {
        ff7_pad_hotkeys_rest();   /* a stick held down through the sleep or HOME is no hotkey's click */
        if (ff7_quickmenu_paused && ff7_quickmenu_paused()) {
            nx_logf("nx: back in focus: the quick menu still holds the game; its sound stays paused until the menu closes");
        } else {
            if (ff7r_ffnx_audio_suspend) ff7r_ffnx_audio_suspend(0);
            if (ff7_dsound_suspend) ff7_dsound_suspend(0);
            nx_logf("nx: back in focus: game resumed");
        }
    }
    return g_nw;
}

void ff7_platform_frame_waited(uint64_t ticks) { nx_frames_waited(ticks); }

void ff7_platform_stats(int *heap_free_mb, int *heap_used_mb, int *threads)
{
    uint64_t total, free_b;
    nx_heap_stats(&total, &free_b);   /* the lines "nx: heap total N MB, free M MB" are these */
    *heap_free_mb = (int)(free_b >> 20);
    *heap_used_mb = (int)((total - free_b) >> 20);
    /* nx_exit_thread_count lives in nx_exit.c (the game NRO's nx_game_main, with the registry it reads); the bring-up NRO
     * links this file without it, so the reference is weak: -1 there, logged once. */
    if (nx_exit_thread_count) *threads = nx_exit_thread_count();
    else {
        static int said;
        *threads = -1;
        if (!said) { said = 1; nx_logf("nx: stats: no thread registry in this NRO (threads reported as -1)"); }
    }
}

int64_t ff7_platform_mem_free(int64_t enough)
{
    return (int64_t)nx_heap_free_at_least(enough > 0 ? (uint64_t)enough : 0);
}

/* nx_exit_request_next lives in nx_exit.c (the game NRO's nx_game_main); the bring-up NRO links this file without it,
 * so the reference is weak, as nx_launch.c reaches nx_exit_hold_watchdog. */
extern void nx_exit_request_next(nx_next next) __attribute__((weak));

/* The quick menu's Quit to launcher / Quit to hbmenu (M4a-R2): the target for nx_exit.c's way out. Q-M4a-1
 * (2026-12-03) confirmed that the Switch 2's loader honours the next load it leads to. */
void ff7_platform_exit_to(int target)
{
    if (target != FF7_EXIT_TO_LAUNCHER && target != FF7_EXIT_TO_HBMENU) {
        nx_logf("nx: exit to an unknown target %d: ignored (the exit's own target stands)", target);
        return;
    }
    if (!nx_exit_request_next) {
        nx_logf("nx: no exit routing in this NRO");
        return;
    }
    nx_exit_request_next(target == FF7_EXIT_TO_LAUNCHER ? NX_NEXT_LAUNCHER : NX_NEXT_HBMENU);
}

void ff7_platform_guest_window_ready(void)
{
    nx_guest_window_log_blocks("at boot");
    nx_guest_window_install_release();   /* nx_startup already did: nothing happens here then */
}

void *ff7_platform_companion_window(int *width, int *height)
{
    if (width) *width = 0;
    if (height) *height = 0;
    return NULL;
}

int ff7_platform_keyboard_state(unsigned char keys[256])
{
    platform_init();
    memset(keys, 0, 256);
    HidKeyboardState st;
    if (hidGetKeyboardStates(&st, 1) < 1) return 0;
    for (unsigned k = 0; k < 256; k++) {
        if (!(st.keys[k >> 6] & (1ull << (k & 63)))) continue;
        const uint8_t dik = nx_hid_key_to_dik(k);
        if (dik) keys[dik] = 0x80;
    }
    return 0;
}

int ff7_platform_pad_state(unsigned index, ff7_pad_state *out)
{
    if (index != 0) return 0;   /* every controller, handheld included, merges into pad 0 */
    platform_init();
    mutexLock(&g_pad_lock);
    padUpdate(&g_pad);
    const u64 hid = padGetButtons(&g_pad);
    const HidAnalogStickState l = padGetStickPos(&g_pad, 0), r = padGetStickPos(&g_pad, 1);
    const uint64_t m = nx_pad_remap(hid, g_map);   /* the button map (M4b-R12): before the layout swap and the triggers */
    out->buttons = nx_pad_to_xinput(m, g_layout);
    out->left_trigger = nx_trigger_to_xinput(m, 0);
    out->right_trigger = nx_trigger_to_xinput(m, 1);
    nx_stick_to_xinput(l.x, l.y, &out->lx, &out->ly);
    nx_stick_to_xinput(r.x, r.y, &out->rx, &out->ry);
    /* the quick-menu and booster combos read the player's own buttons, unmapped, so a map can never lock the player out
     * of the quick menu (M4b-R12; Android maps before everything, this is a stated departure) */
    g_phys_buttons = nx_pad_to_xinput(hid, g_layout);
    /* the game's button mapping, save-state combos, autofire, injected presses and Customize's waits */
    ff7_pad_finish(out, 0);
    mutexUnlock(&g_pad_lock);
    return 1;
}

/* The player's own buttons (the save-state shortcuts Minus+L/R/Left/Right, src/host/ff7_savestate.c, and quickboot's
 * "stopped by a button press"): none while the quick menu holds the pad (src/ffnx_port/quickmenu.cpp; open, or closed
 * and waiting for every button to be let go), so a press made in the menu is never also a shortcut. The open combo
 * itself (default hold Minus, then press Plus: Minus is nx_pad_map.c's 0x20, Plus 0x10; FF7_QUICKMENU_COMBO) is
 * detected in ff7_pad_finish (src/host/ff7_pad_capture.h), on the same buttons the game reads, so the headless runner's
 * injected presses exercise it too. PROVISIONAL until console check Q-M3-9. */
int ff7_platform_pad_buttons(void)
{
    mutexLock(&g_pad_lock);
    const int b = ff7_pad_captured() ? 0 : (int)g_phys_buttons;
    mutexUnlock(&g_pad_lock);
    return b;
}

void ff7_platform_pad_inject(unsigned short buttons) { ff7_pad_set_inject(buttons); }
void ff7_platform_pad_autofire(int on) { ff7_pad_set_autofire(on); }
/* The screen's refresh rate for boosters.cpp's catch-up (upstream 2.0.22, #123; src/android sets it from
 * Display.getRefreshRate). Set by set_display_hz every frame step: 120 while Switch 2's 120 request holds and the console is handheld, else 60.
 * 0 = unknown (before the first frame step): boosters.cpp then takes 60 Hz, as the Mac headless main does. */
float ff7r_display_hz = 0.0f;

/* ---- HD rumble (M3 Task 10). PROVISIONAL: this is Horizon-only HID code, not run on the console until Q-M3-8.
 * The game thread calls ff7_platform_rumble / _pad_rumble; nx_rumble_tick runs on it every frame and on the main
 * thread's pump. Every HID vibration call is made under g_rum_lock, so two threads never talk to HID at once.
 * g_pad_lock is taken only before g_rum_lock is, never inside it (ff7_pad_finish runs under g_pad_lock). FF7_RUMBLE=0
 * (env.txt) turns the back end off: it logs once and does nothing. */
#define RUM_MAX_HANDLES 2
#define RUM_LOG_FIRST 5      /* a failing vibration call logs its first few rc, then every RUM_LOG_EVERY-th */
#define RUM_LOG_EVERY 100
static Mutex g_rum_lock;
static int g_rum_state;                          /* 0 not started, 1 on, -1 off (FF7_RUMBLE=0) */
static int g_rum_have_key;                       /* handles were initialised for g_rum_id/g_rum_style */
static HidNpadIdType g_rum_id;
static u32 g_rum_style;
static HidVibrationDeviceHandle g_rum_h[RUM_MAX_HANDLES];
static int g_rum_n;
static nx_rumble_state g_rum;                    /* the value last sent, whether it is non-neutral, its deadline */
static unsigned g_rum_fail;

static uint64_t rum_now_us(void) { return armTicksToNs(armGetSystemTick()) / 1000; }

/* The active id and a single style tag from the pad: handheld, else No1 with FullKey > JoyDual > JoyLeft > JoyRight. */
static void rum_pad_key(HidNpadIdType *id, u32 *style)
{
    mutexLock(&g_pad_lock);
    const u32 set = padGetStyleSet(&g_pad);
    const int handheld = padIsNpadActive(&g_pad, HidNpadIdType_Handheld);
    mutexUnlock(&g_pad_lock);
    *id = handheld ? HidNpadIdType_Handheld : HidNpadIdType_No1;
    *style = handheld && (set & HidNpadStyleTag_NpadHandheld) ? HidNpadStyleTag_NpadHandheld
           : (set & HidNpadStyleTag_NpadFullKey) ? HidNpadStyleTag_NpadFullKey
           : (set & HidNpadStyleTag_NpadJoyDual) ? HidNpadStyleTag_NpadJoyDual
           : (set & HidNpadStyleTag_NpadJoyLeft) ? HidNpadStyleTag_NpadJoyLeft
           : (set & HidNpadStyleTag_NpadJoyRight) ? HidNpadStyleTag_NpadJoyRight : 0;
}

static int rum_handles_for(u32 style)
{
    if (style == HidNpadStyleTag_NpadFullKey || style == HidNpadStyleTag_NpadHandheld || style == HidNpadStyleTag_NpadJoyDual) return 2;
    if (style == HidNpadStyleTag_NpadJoyLeft || style == HidNpadStyleTag_NpadJoyRight) return 1;
    return 0;
}

static void rum_send_locked(const HidVibrationValue *v)
{
    for (int i = 0; i < g_rum_n; i++) {
        bool mounted = false;
        Result rc = hidIsVibrationDeviceMounted(g_rum_h[i], &mounted);
        if (R_SUCCEEDED(rc) && !mounted) continue;
        if (R_SUCCEEDED(rc)) rc = hidSendVibrationValue(g_rum_h[i], v);
        if (R_FAILED(rc) && (g_rum_fail++ < RUM_LOG_FIRST || g_rum_fail % RUM_LOG_EVERY == 0))
            nx_logf("nx: rumble: vibration call on device %d failed, rc 0x%x (failure #%u)", i, (unsigned)rc, g_rum_fail);
    }
}

static void rum_neutral_locked(void)
{
    if (g_rum.active) {
        HidVibrationValue z;
        nx_rumble_map(0, &z);
        rum_send_locked(&z);
    }
    nx_rumble_state_neutral(&g_rum);
}

/* g_rum_lock held. Starts the back end on the first call, and re-initialises the handles when the pad's id or style
 * changed (undock, controller swap): the device count and each device's type and position are logged then, once. */
static int rum_refresh_locked(HidNpadIdType id, u32 style)
{
    if (g_rum_state == 0) {
        const char *e = getenv("FF7_RUMBLE");
        if (e && !strcmp(e, "0")) {
            g_rum_state = -1;
            nx_logf("nx: rumble: FF7_RUMBLE=0: the HD rumble back end is off (every rumble request is ignored)");
        } else {
            g_rum_state = 1;
            const Result rc = hidPermitVibration(true);
            nx_logf("nx: rumble: HD rumble on (PROVISIONAL until console check Q-M3-8); hidPermitVibration(true) rc 0x%x", (unsigned)rc);
        }
    }
    if (g_rum_state < 0) return 0;
    if (g_rum_have_key && id == g_rum_id && style == g_rum_style) return 1;
    const nx_rumble_state keep = g_rum;   /* value, active and deadline: a timed rumble must still end after the swap */
    rum_neutral_locked();   /* the old handles go quiet before they are replaced */
    g_rum_have_key = 1;     /* set even on failure: a failing style is not retried every frame, only when it changes */
    g_rum_id = id;
    g_rum_style = style;
    g_rum_n = 0;
    const int want = rum_handles_for(style);
    if (!want) {
        nx_logf("nx: rumble: pad id 0x%x style 0x%x has no vibration devices (0 devices): no rumble until the pad changes",
                (unsigned)id, (unsigned)style);
        return 1;
    }
    const Result rc = hidInitializeVibrationDevices(g_rum_h, want, id, (HidNpadStyleTag)style);
    if (R_FAILED(rc)) {
        nx_logf("nx: rumble: hidInitializeVibrationDevices(id 0x%x, style 0x%x, %d) failed, rc 0x%x: no rumble until the pad changes",
                (unsigned)id, (unsigned)style, want, (unsigned)rc);
        return 1;
    }
    g_rum_n = want;
    nx_logf("nx: rumble: %d vibration device(s) for pad id 0x%x style 0x%x", want, (unsigned)id, (unsigned)style);
    for (int i = 0; i < want; i++) {
        HidVibrationDeviceInfo info = { 0, 0 };
        bool mounted = false;
        const Result r1 = hidGetVibrationDeviceInfo(g_rum_h[i], &info);
        const Result r2 = hidIsVibrationDeviceMounted(g_rum_h[i], &mounted);
        nx_logf("nx: rumble: device %d: type %u position %u mounted %d (info rc 0x%x, mounted rc 0x%x)", i, (unsigned)info.type,
                (unsigned)info.position, (int)mounted, (unsigned)r1, (unsigned)r2);
    }
    if (nx_rumble_state_carry(&g_rum, &keep)) rum_send_locked(&g_rum.cur);   /* the rumble in progress continues on the new handles */
    return 1;
}

static void rum_apply(const HidVibrationValue *v, uint64_t deadline_us)
{
    HidNpadIdType id;
    u32 style;
    rum_pad_key(&id, &style);
    mutexLock(&g_rum_lock);
    if (rum_refresh_locked(id, style)) {
        if (v->amp_low <= 0.0f && v->amp_high <= 0.0f) {
            rum_neutral_locked();
        } else {
            if (!g_rum.active || memcmp(&g_rum.cur, v, sizeof *v) != 0) rum_send_locked(v);
            g_rum.cur = *v;
            g_rum.active = 1;
            g_rum.deadline_us = deadline_us;
        }
    }
    mutexUnlock(&g_rum_lock);
}

void nx_rumble_tick(void)
{
    HidNpadIdType id;
    u32 style;
    rum_pad_key(&id, &style);
    mutexLock(&g_rum_lock);
    if (g_rum_state > 0) {   /* not started (no rumble asked for yet) or off: nothing to refresh or stop */
        rum_refresh_locked(id, style);
        if (g_rum.active && nx_rumble_due(rum_now_us(), g_rum.deadline_us)) rum_neutral_locked();
    }
    mutexUnlock(&g_rum_lock);
}

void nx_rumble_neutral(const char *why)
{
    mutexLock(&g_rum_lock);
    if (g_rum.active) {
        rum_neutral_locked();
        nx_logf("nx: rumble: neutral (%s)", why);
    }
    mutexUnlock(&g_rum_lock);
}

void ff7_platform_pad_rumble(unsigned index, unsigned short left, unsigned short right)
{
    if (index != 0) return;   /* every controller merges into pad 0, as the state */
    HidVibrationValue v;
    nx_rumble_map_pad(left, right, &v);
    rum_apply(&v, 0);         /* held until the next call */
}

void ff7_platform_rumble(int amplitude, int ms)
{
    HidVibrationValue v;
    nx_rumble_map(amplitude, &v);
    rum_apply(&v, nx_rumble_deadline(rum_now_us(), ms));
}
