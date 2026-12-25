/* ff7_pad_common.c - see ff7_pad_common.h. Moved from src/android/ff7_android_main.cpp (its
 * ff7_platform_pad_state), the order of the steps unchanged. */
#include "ff7_pad_common.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include "guest_mem.h"
#include "ff7_pad_remap.h"
#include "ff7_pad_capture.h"
#include "ff7_hotkeys.h"

// Hold confirm to repeat (GitHub #33; Settings > Controller, battles only, set each frame by
// src/ffnx_port/boosters.cpp): while the button that has OK (Circle, 0x2000, unless
// Config > Customize moved it: #98) is held, the game sees it pressed
// for k_fire_ms, released for k_fire_ms, and so on -- about five presses a second. The first
// press counts at once.
#define K_FIRE_MS 100L

// Config > Controller > Customize (ff7_en 1.02, 0x6CE3C1). Its state word at 0xDC16B4 is 0 on
// the list, 1 while it waits for a keyboard key, 2 while it waits for a pad button. The
// button wait (0x6CDCAA) takes Square and Circle on a new press but every other button
// while it is held, so with OK moved off Circle the press that started the wait was taken as
// the new button at once (GitHub #42). The keyboard wait ends only on a keyboard key, which
// the platform layers never report, so it never ended. Now buttons held when a wait starts
// reach the game only after they are let go, and a new press during the keyboard wait goes back
// to the list.
#define K_CFG_WAIT 0xDC16B4u
#define K_TRIGGER_ON 30      /* XInput's trigger threshold (FFNx: button 7/8) */

// Auto battle (src/ffnx_port/battle_menu.cpp; absent in the bring-up NRO and without FFNx): it is told of the player's hand
// on the pad and waits, and its own press comes in below, for the game alone.
extern void ff7_bm_player_input(void) __attribute__((weak));
extern unsigned short ff7_bm_pressed(void) __attribute__((weak));
#define K_STICK_PRESS 12000  /* the left stick, further out than it rests */

static atomic_int g_autofire;
static atomic_ushort g_inject;

static struct pad_slot {
    int fire_held;
    long long fire_since_ms;
    uint32_t cfg_prev;
    unsigned short cfg_mask;           /* held since a wait started: not shown yet */
    int cfg_mask_lt, cfg_mask_rt;
} g_slot[FF7_PAD_MAX];

void ff7_pad_set_autofire(int on) { atomic_store(&g_autofire, on != 0); }
void ff7_pad_set_inject(unsigned short buttons) { atomic_store(&g_inject, buttons); }

// The quick menu's hold on the pad (ff7_pad_capture.h). The menu (game thread) and the reads (the
// platform's pad thread: the game thread on the Switch and the headless runner) share it.
static ff7_pad_hold g_cap;
static pthread_mutex_t g_cap_lock = PTHREAD_MUTEX_INITIALIZER;

void ff7_pad_set_combo(unsigned short hold, unsigned short press) {
    pthread_mutex_lock(&g_cap_lock);
    g_cap.hold = hold;
    g_cap.press = press;
    pthread_mutex_unlock(&g_cap_lock);
}
void ff7_pad_capture(int on) {
    pthread_mutex_lock(&g_cap_lock);
    ff7_pad_capture_set(&g_cap, on);
    pthread_mutex_unlock(&g_cap_lock);
}
int ff7_pad_captured(void) {
    pthread_mutex_lock(&g_cap_lock);
    const int r = ff7_pad_capture_active(&g_cap);
    pthread_mutex_unlock(&g_cap_lock);
    return r;
}
int ff7_pad_take_combo(void) {
    pthread_mutex_lock(&g_cap_lock);
    const int r = g_cap.fired;
    g_cap.fired = 0;
    pthread_mutex_unlock(&g_cap_lock);
    return r;
}
unsigned short ff7_pad_menu_buttons(void) {
    pthread_mutex_lock(&g_cap_lock);
    const unsigned short b = g_cap.prev;
    pthread_mutex_unlock(&g_cap_lock);
    return b;
}

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// Hotkeys (ff7_hotkeys.h), under the same lock. g_hk_on: there is one.
static ff7_hk_pad g_hk;
static atomic_int g_hk_on;

void ff7_pad_set_hotkeys(unsigned short buttons) {
    pthread_mutex_lock(&g_cap_lock);
    g_hk.buttons = buttons;
    ff7_hk_rest(&g_hk);
    pthread_mutex_unlock(&g_cap_lock);
    atomic_store(&g_hk_on, buttons != 0);
}
unsigned short ff7_pad_take_hotkeys(void) {
    unsigned short late;
    pthread_mutex_lock(&g_cap_lock);
    const unsigned short b = ff7_hk_take(&g_hk, now_ms(), &late);
    pthread_mutex_unlock(&g_cap_lock);
    if (late) fprintf(stderr, "[hotkeys] a click (0x%04X) waited over %d ms for the game: dropped\n", late, FF7_HK_LATE_MS);
    return b;
}
void ff7_pad_hotkeys_rest(void) {
    pthread_mutex_lock(&g_cap_lock);
    ff7_hk_rest(&g_hk);
    pthread_mutex_unlock(&g_cap_lock);
}

void ff7_pad_finish(ff7_pad_state *out, int index) {
    if (index < 0 || index >= FF7_PAD_MAX) return;
    struct pad_slot *s = &g_slot[index];
    const volatile uint32_t *map = (const volatile uint32_t *)G2H(FF7_PAD_MAP);
    // The player's own hand: `out` is still what the hardware says, nothing injected in it.
    const int hand = index == 0 && (out->buttons || out->left_trigger >= K_TRIGGER_ON || out->right_trigger >= K_TRIGGER_ON
                                    || out->lx > K_STICK_PRESS || out->lx < -K_STICK_PRESS || out->ly > K_STICK_PRESS || out->ly < -K_STICK_PRESS);
    if (hand && ff7_bm_player_input) ff7_bm_player_input();
    // The quick menu's combo and hold (ff7_pad_capture.h), first: on pad 0's buttons with any
    // injected press merged in, before the game's mapping. While it holds the pad the game reads
    // nothing from any pad, and none of the steps below run.
    pthread_mutex_lock(&g_cap_lock);
    const int masked = index == 0
        ? ff7_pad_capture_step(&g_cap, (unsigned short)(out->buttons | atomic_load(&g_inject)),
                               out->left_trigger >= K_TRIGGER_ON || out->right_trigger >= K_TRIGGER_ON)
        : ff7_pad_capture_active(&g_cap);
    // A hotkey's click, after the quick menu has seen the pad (none while it has it); neither the game nor FFNx sees that button.
    if (index == 0 && atomic_load_explicit(&g_hk_on, memory_order_relaxed)) out->buttons = ff7_hk_step(&g_hk, out->buttons, masked, now_ms());
    pthread_mutex_unlock(&g_cap_lock);
    if (masked) {
        ff7_pad_capture_blank(out);
        s->fire_held = 0;
        return;
    }
    // Select+L1 / Select+R1 / Select+Left / Select+Right are the save-state buttons
    // (src/host/ff7_savestate.c): the game does not see those combinations.
    if ((out->buttons & 0x0020) && (out->buttons & 0x030C)) out->buttons &= (unsigned short)~0x032C;
    // OK is on whichever button Config > Customize gave it, not always B/Circle (#98)
    const unsigned short fire_bit = atomic_load_explicit(&g_autofire, memory_order_relaxed)
        ? ff7_pad_remap(0x2000, map) : 0;
    if (fire_bit && (out->buttons & fire_bit)) {
        const long long now = now_ms();
        if (!s->fire_held) { s->fire_held = 1; s->fire_since_ms = now; }
        const long ms = (long)(now - s->fire_since_ms);
        if ((ms / K_FIRE_MS) & 1) out->buttons &= (unsigned short)~fire_bit;
    } else {
        s->fire_held = 0;
    }
    // the launcher's presses mean menu / OK / cancel: on the buttons the game now has for them (#34)
    // and so do auto battle's, which come in only here: past the quick menu's view of the pad (above), and never beside a
    // button of the player's, so that they complete no combination (FFNx's shortcuts read the pad after this)
    const unsigned short steer = index == 0 && !hand && ff7_bm_pressed ? ff7_bm_pressed() : 0;
    const unsigned short inject = (unsigned short)(atomic_load(&g_inject) | steer);
    if (inject) {
        const unsigned short to = ff7_pad_remap(inject, map);
        static unsigned short logged;
        if (to != inject && logged != inject) { logged = inject; fprintf(stderr, "[pad] press %04X sent as %04X (the game's button mapping)\n", inject, to); }
        out->buttons |= to;
    }
    // Customize's waits (#42; see K_CFG_WAIT)
    volatile uint32_t *cfg = (volatile uint32_t *)G2H(K_CFG_WAIT);
    uint32_t wait = *cfg;
    if (wait != 0 && s->cfg_prev == 0) {
        s->cfg_mask = out->buttons;
        s->cfg_mask_lt = out->left_trigger >= K_TRIGGER_ON;
        s->cfg_mask_rt = out->right_trigger >= K_TRIGGER_ON;
    }
    s->cfg_mask &= out->buttons;               // let go: no longer held back
    if (out->left_trigger < K_TRIGGER_ON) s->cfg_mask_lt = 0;
    if (out->right_trigger < K_TRIGGER_ON) s->cfg_mask_rt = 0;
    if (wait == 1 && ((out->buttons & ~s->cfg_mask)
                      || (out->left_trigger >= K_TRIGGER_ON && !s->cfg_mask_lt)
                      || (out->right_trigger >= K_TRIGGER_ON && !s->cfg_mask_rt))) {
        *cfg = wait = 0;                       // back to the list; this press stays unseen
        s->cfg_mask = out->buttons;
        s->cfg_mask_lt = out->left_trigger >= K_TRIGGER_ON;
        s->cfg_mask_rt = out->right_trigger >= K_TRIGGER_ON;
        fprintf(stderr, "[pad] Customize: no keyboard here, back to the list\n");
    }
    s->cfg_prev = wait;
    out->buttons &= (unsigned short)~s->cfg_mask;
    if (s->cfg_mask_lt) out->left_trigger = 0;
    if (s->cfg_mask_rt) out->right_trigger = 0;
}
