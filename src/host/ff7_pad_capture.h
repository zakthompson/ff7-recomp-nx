/* ff7_pad_capture.h - the in-game quick menu's hold on the pad (M3 Task 11, spec 6.8). Pure (header only, C and C++,
 * no platform includes): src/host/ff7_pad_common.c runs it on every read of pad 0, tests/nx/test_nx_pure.c tests it.
 *
 * The open combo is "hold one set of buttons, then press another" (default hold Minus, then press Plus:
 * FF7_QUICKMENU_COMBO, read by src/ffnx_port/quickmenu.cpp). From the read in which the pressed button goes down with
 * the held ones still down, the menu has the pad: the game reads nothing (no buttons, triggers or sticks), so neither
 * the pressed button nor the held ones reach it from then on. When the menu closes, the game keeps reading nothing until
 * every button and trigger has been let go, so the button that closed it (or any still held) never lands in the game.
 *
 * The buttons are XInput bits in the game's default meaning: the player's (src/nx/nx_pad_map.c: Minus 0x20, Plus 0x10)
 * with any injected press (ff7_pad_set_inject: the launcher's, quickboot's, the M3 fixture's) merged in, before the
 * game's own button mapping (Config > Customize) is applied to injected presses. */
#ifndef FF7_PAD_CAPTURE_H
#define FF7_PAD_CAPTURE_H
#include <string.h>
#include "ff7_boot.h"   /* ff7_pad_state */

typedef struct ff7_pad_hold {
    unsigned short hold, press;   /* the combo: `hold` down, then `press` pressed. press 0: no combo (the default) */
    unsigned short prev;          /* the buttons at the last read */
    int open;                     /* the menu has the pad */
    int draining;                 /* closed: the game waits until every button is up */
    int fired;                    /* the combo opened it (the menu takes this: ff7_pad_take_combo) */
} ff7_pad_hold;

/* One read of pad 0: `buttons` as above, `trig` 1 when a trigger is down. Returns 1 when the game must read nothing.
 * The pressed button must go down in this read (a held Plus is not a press) while every held one is down; the held
 * ones may go down in the same read (a two-button press within one frame counts). Plus first, then Minus: no. */
static inline int ff7_pad_capture_step(ff7_pad_hold *c, unsigned short buttons, int trig) {
    const unsigned short pressed = (unsigned short)(buttons & ~c->prev);
    c->prev = buttons;
    if (!c->open && c->press && (pressed & c->press) == c->press && (buttons & c->hold) == c->hold) {
        c->open = 1;
        c->draining = 0;
        c->fired = 1;
    }
    if (c->open) return 1;
    if (c->draining) {
        if (buttons || trig) return 1;
        c->draining = 0;
    }
    return 0;
}

/* The menu's own open (1) and close (0). Closing starts the wait for every button to be let go. */
static inline void ff7_pad_capture_set(ff7_pad_hold *c, int on) {
    if (on) { c->open = 1; c->draining = 0; }
    else if (c->open) { c->open = 0; c->draining = 1; }
}

/* 1 while the game reads nothing: the menu is open, or it closed and a button is still down. */
static inline int ff7_pad_capture_active(const ff7_pad_hold *c) { return c->open || c->draining; }

/* What the game reads while the capture is active. */
static inline void ff7_pad_capture_blank(ff7_pad_state *st) { memset(st, 0, sizeof *st); }

/* The combo setting: button names joined by '+', case ignored; every name but the last is held, the last is pressed
 * ("minus+plus", "l+r+plus", "rstick"). Names (Switch buttons, as nx_pad_map.c reports them in the Nintendo layout):
 * minus plus l r a b x y up down left right lstick rstick. 0 and *hold / *press set, or -1 (an unknown or empty name, or
 * the pressed button also held) with nothing set. */
static inline unsigned short ff7_pad_button_named(const char *s, size_t n) {
    static const struct { const char *name; unsigned short bit; } k[] = {
        { "minus", 0x0020 }, { "plus", 0x0010 }, { "l", 0x0100 }, { "r", 0x0200 }, { "a", 0x2000 }, { "b", 0x1000 },
        { "x", 0x8000 }, { "y", 0x4000 }, { "up", 0x0001 }, { "down", 0x0002 }, { "left", 0x0004 }, { "right", 0x0008 },
        { "lstick", 0x0040 }, { "rstick", 0x0080 } };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        if (strlen(k[i].name) != n) continue;
        size_t j = 0;
        while (j < n && (s[j] | 0x20) == k[i].name[j]) j++;
        if (j == n) return k[i].bit;
    }
    return 0;
}
static inline int ff7_pad_combo_parse(const char *s, unsigned short *hold, unsigned short *press) {
    if (!s || !*s) return -1;
    unsigned short h = 0, p = 0;
    for (;;) {
        const char *plus = strchr(s, '+');
        const size_t n = plus ? (size_t)(plus - s) : strlen(s);
        const unsigned short bit = ff7_pad_button_named(s, n);
        if (!bit) return -1;
        if (!plus) { p = bit; break; }
        h = (unsigned short)(h | bit);
        s = plus + 1;
    }
    if (h & p) return -1;
    *hold = h;
    *press = p;
    return 0;
}
#endif
