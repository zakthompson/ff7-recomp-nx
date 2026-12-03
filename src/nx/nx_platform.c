/* nx_platform.c - the Switch 2's ff7_platform_* (src/host/ff7_boot.h): the window, display size, focus park, pad,
 * keyboard and rumble. Pure steps are in nx_pad_map.c and nx_display.c (tested on the Mac); this file is the
 * libounce side. In nx_game_platform: the game NRO gets ff7_pad_finish from ff7_core, the bring-up NRO from its
 * nx_bringup_rt (src/nx/CMakeLists.txt). */
#include "ff7_boot.h"
#include "ff7_pad_common.h"
#include "nx_display.h"
#include "nx_frames.h"
#include "nx_guest_window.h"
#include "nx_log.h"
#include "nx_pad_map.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

/* The game's audio while parked (src/hle/ff7_dsound.c, FFNx's audio.cpp), as the Android layer uses them. */
extern void ff7_dsound_suspend(int on) __attribute__((weak));
extern void ff7r_ffnx_audio_suspend(int on) __attribute__((weak));
/* The game's driver mode (src/ffnx_port/test_title.cpp); absent in the bring-up NRO (no FFNx there): mode -1. */
extern int ff7_current_mode(void) __attribute__((weak));
/* Applet messages (focus, operation mode, exit request) are pumped by nx_main.c's main thread, the only caller of
 * appletMainLoop: the park below and a display-size change both depend on that pump to refresh what
 * appletGetFocusState and nwindowGetDimensions read. The game thread only reads. */
static NWindow *g_nw;
static nx_display g_disp;
static int g_parked;
static int g_hooks_logged;
static PadState g_pad;
static Mutex g_pad_lock;
static uint64_t g_phys_buttons;   /* the player's buttons as XInput bits, before ff7_pad_finish (M2-R20) */
static int g_layout;              /* 0 Nintendo, 1 Xbox positions: FF7NX_PAD_LAYOUT=xbox in env.txt */
static int g_inited;

static void platform_init(void)
{
    if (g_inited) return;
    g_inited = 1;
    Result rc = appletSetFocusHandlingMode(AppletFocusHandlingMode_SuspendHomeSleepNotify);
    nx_logf("nx: appletSetFocusHandlingMode(SuspendHomeSleepNotify) rc 0x%x", (unsigned)rc);
    g_nw = nwindowGetDefault();
    /* 0x0: the console's default resolution for handheld and docked (1920x1080, up to the TV setting) */
    rc = nwindowSetModeDimensions(g_nw, 0, 0, 0, 0);
    nx_logf("nx: nwindowSetModeDimensions(0,0,0,0) rc 0x%x", (unsigned)rc);
    rc = nwindowSetFrameRates(g_nw, 60, 60, true);
    nx_logf("nx: nwindowSetFrameRates(60,60,vrr) rc 0x%x", (unsigned)rc);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeAny(&g_pad);
    hidInitializeKeyboard();
    const char *lay = getenv("FF7NX_PAD_LAYOUT");
    g_layout = lay && (!strcmp(lay, "xbox") || !strcmp(lay, "1"));
    nx_logf("nx: pad layout %s", g_layout ? "xbox" : "nintendo");
}

void *ff7_platform_window(int *width, int *height)
{
    platform_init();
    u32 w = 0, h = 0;
    const Result rc = nwindowGetDimensions(g_nw, &w, &h);
    if (R_FAILED(rc)) nx_logf("nx: nwindowGetDimensions failed, rc 0x%x", (unsigned)rc);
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
    nx_frames_tick(ff7_current_mode ? ff7_current_mode() : -1);
    nx_focus_action a = nx_focus_step(&g_parked, (int)appletGetFocusState());
    if (a == NX_PARK) {
        nx_logf("nx: in the background (HOME menu or sleep): game paused");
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
        if (ff7r_ffnx_audio_suspend) ff7r_ffnx_audio_suspend(0);
        if (ff7_dsound_suspend) ff7_dsound_suspend(0);
        nx_logf("nx: back in focus: game resumed");
    }
    return g_nw;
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
    out->buttons = nx_pad_to_xinput(hid, g_layout);
    out->left_trigger = nx_trigger_to_xinput(hid, 0);
    out->right_trigger = nx_trigger_to_xinput(hid, 1);
    nx_stick_to_xinput(l.x, l.y, &out->lx, &out->ly);
    nx_stick_to_xinput(r.x, r.y, &out->rx, &out->ry);
    g_phys_buttons = out->buttons;
    /* the game's button mapping, save-state combos, autofire, injected presses and Customize's waits */
    ff7_pad_finish(out, 0);
    mutexUnlock(&g_pad_lock);
    return 1;
}

int ff7_platform_pad_buttons(void)
{
    mutexLock(&g_pad_lock);
    const int b = (int)g_phys_buttons;
    mutexUnlock(&g_pad_lock);
    return b;
}

void ff7_platform_pad_inject(unsigned short buttons) { ff7_pad_set_inject(buttons); }
void ff7_platform_pad_autofire(int on) { ff7_pad_set_autofire(on); }

static void log_rumble_once(const char *who)
{
    static int logged;
    if (logged) return;
    logged = 1;
    nx_logf("nx: rumble requested (%s): not implemented on the Switch 2 yet, ignored (logged once)", who);
}

void ff7_platform_pad_rumble(unsigned index, unsigned short left, unsigned short right)
{
    (void)index; (void)left; (void)right;
    log_rumble_once("pad_rumble");
}

void ff7_platform_rumble(int amplitude, int ms)
{
    (void)amplitude; (void)ms;
    log_rumble_once("rumble");
}
