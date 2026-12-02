/* nx_platform.c - the Switch 2's ff7_platform_* (src/host/ff7_boot.h): the window, display size, focus park, pad,
 * keyboard and rumble. Pure steps are in nx_pad_map.c and nx_display.c (tested on the Mac); this file is the
 * libounce side. Linked only into the game NRO (nx_game_platform): it needs ff7_core's ff7_pad_finish. */
#include "ff7_boot.h"
#include "ff7_pad_common.h"
#include "nx_display.h"
#include "nx_log.h"
#include "nx_pad_map.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

/* The game's audio while parked (src/hle/ff7_dsound.c, FFNx's audio.cpp), as the Android layer uses them. */
extern void ff7_dsound_suspend(int on) __attribute__((weak));
extern void ff7r_ffnx_audio_suspend(int on) __attribute__((weak));
/* Leave the game: WM_CLOSE to its window on the game thread, as Android's Select+Start+Leave does. */
extern void hle_post_message(uint32_t hwnd, uint32_t message, uint32_t wParam, uint32_t lParam);
extern uint32_t hle_first_hwnd(void);

static NWindow *g_nw;
static nx_display g_disp;
static int g_parked;
static int g_closing;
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
    if (!appletMainLoop() && !g_closing) {   /* the system asks the application to exit */
        g_closing = 1;
        const uint32_t hwnd = hle_first_hwnd();
        nx_logf("nx: exit requested: WM_CLOSE to window 0x%X", (unsigned)hwnd);
        if (hwnd) hle_post_message(hwnd, 0x0010u /* WM_CLOSE */, 0, 0);
    }
    nx_focus_action a = nx_focus_step(&g_parked, (int)appletGetFocusState());
    if (a == NX_PARK) {
        nx_logf("nx: in the background (HOME menu or sleep): game paused");
        if (ff7_dsound_suspend) ff7_dsound_suspend(1);
        if (ff7r_ffnx_audio_suspend) ff7r_ffnx_audio_suspend(1);
        while (g_parked) {
            svcSleepThread(50ll * 1000 * 1000);
            if (!appletMainLoop() && !g_closing) {
                g_closing = 1;
                const uint32_t hwnd = hle_first_hwnd();
                nx_logf("nx: exit requested while parked: WM_CLOSE to window 0x%X", (unsigned)hwnd);
                if (hwnd) hle_post_message(hwnd, 0x0010u, 0, 0);
                g_parked = 0;   /* let the game see the close */
                break;
            }
            a = nx_focus_step(&g_parked, (int)appletGetFocusState());
            if (a == NX_RESUME) break;
        }
        a = NX_RESUME;
    }
    if (a == NX_RESUME) {
        if (ff7r_ffnx_audio_suspend) ff7r_ffnx_audio_suspend(0);
        if (ff7_dsound_suspend) ff7_dsound_suspend(0);
        g_parked = 0;
        nx_logf("nx: back in focus: game resumed");
    }
    return g_nw;
}

void *ff7_platform_companion_window(int *width, int *height)
{
    if (width) *width = 0;
    if (height) *height = 0;
    return NULL;
}

int ff7_platform_keyboard_state(unsigned char keys[256])
{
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
