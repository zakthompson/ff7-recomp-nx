/* ff7_hotkeys.h - hotkeys: one click of a stick for one action (upstream 2.0.57, #149). Pure (header only, C and C++, no
 * platform includes), shared by the launcher (src/launcher/core: the settings), the pad (src/host/ff7_pad_common.c: the click) and
 * the game (src/ffnx_port/quickmenu.cpp: what it does); tests/nx/test_hotkeys.py.
 *
 * A setting is a line "hotkey_<action>=off|l3|r3" of boosters.txt, and a string of the same name in the launcher's settings. */
#ifndef FF7_HOTKEYS_H
#define FF7_HOTKEYS_H
#include <stddef.h>
#include <string.h>

/* The actions, in the settings' order: of two with the same button the first has it. */
enum { FF7_HK_SPEED, FF7_HK_SLOW, FF7_HK_BATTLES, FF7_HK_ENHANCE, FF7_HK_AUTO, FF7_HK_SAVE, FF7_HK_LOAD, FF7_HK_N };

/* The buttons: XInput bits (src/nx/nx_pad_map.c). The launcher's button map does not move the stick clicks. */
#define FF7_HK_L3 0x0040
#define FF7_HK_R3 0x0080

static inline const char *ff7_hk_key(int action) {
    static const char *const k[FF7_HK_N] = { "hotkey_speed", "hotkey_slow", "hotkey_battles", "hotkey_battle_plus", "hotkey_auto",
                                             "hotkey_save", "hotkey_load" };
    return action >= 0 && action < FF7_HK_N ? k[action] : "";
}
static inline int ff7_hk_action(const char *key) {   /* -1: none of them */
    for (int a = 0; a < FF7_HK_N; a++) if (!strcmp(key, ff7_hk_key(a))) return a;
    return -1;
}

static inline const char *ff7_hk_text(unsigned short button) { return button == FF7_HK_L3 ? "l3" : button == FF7_HK_R3 ? "r3" : "off"; }
static inline int ff7_hk_parse(const char *text, int *button) {   /* 1, or 0 with no button: not one of the three */
    *button = 0;
    if (!strcmp(text, "off")) return 1;
    if (!strcmp(text, "l3")) { *button = FF7_HK_L3; return 1; }
    if (!strcmp(text, "r3")) { *button = FF7_HK_R3; return 1; }
    return 0;
}

/* Each action's button from its text (NULL: not set). why: 0, or why the text counts as "off". */
enum { FF7_HK_UNKNOWN = 1, FF7_HK_TAKEN };
static inline void ff7_hk_resolve(const char *const text[FF7_HK_N], unsigned short button[FF7_HK_N], unsigned char why[FF7_HK_N]) {
    unsigned taken = 0;
    for (int a = 0; a < FF7_HK_N; a++) {
        int b = 0;
        button[a] = 0;
        why[a] = text[a] && !ff7_hk_parse(text[a], &b) ? FF7_HK_UNKNOWN : 0;
        if (taken & (unsigned)b) why[a] = FF7_HK_TAKEN;
        else { button[a] = (unsigned short)b; taken |= (unsigned)b; }
    }
}

/* The clicks, on every read of pad 0. A click counts on the read in which the button goes down, once. All times are wall clock (ms). */
typedef struct ff7_hk_pad {
    unsigned short buttons;   /* those with a hotkey: hidden from the game */
    unsigned short down;      /* of them, down at the last read */
    unsigned short pressed;   /* clicks nobody has taken yet */
    int reading;              /* 0: the next read is the first (the start, a loaded state, back from sleep or HOME) */
    long long at_ms;          /* when the last read was */
    long long up_ms[2], pressed_ms[2];   /* L3, R3: up at every read since then; when the click was */
} ff7_hk_pad;
/* The pad was not read for this long: the console slept, or the game was loading. What is down then went down unseen. */
#define FF7_HK_GAP_MS 1000
/* A stick bounces: only one that was seen up for this long goes down for a new click. The time is from the first read that found it up to
 * the last one, so a bounce that a single read happens to catch counts for nothing, however far apart the reads are. */
#define FF7_HK_UP_MS 50
/* A click nobody took for this long (frames that do not pass the game's limiter) is dropped: it would act out of nowhere. */
#define FF7_HK_LATE_MS 500

/* What is left for the game of `buttons`. masked: the quick menu has the pad. */
static inline unsigned short ff7_hk_step(ff7_hk_pad *p, unsigned short buttons, int masked, long long now_ms) {
    const int first = !p->reading || now_ms - p->at_ms > FF7_HK_GAP_MS;
    for (int i = 0; i < 2; i++) {
        const unsigned short b = (unsigned short)(p->buttons & (i ? FF7_HK_R3 : FF7_HK_L3)), was = (unsigned short)(p->down & b);
        if (buttons & b) {
            if (!first && !masked && !was && p->at_ms - p->up_ms[i] >= FF7_HK_UP_MS) {
                p->pressed |= b;
                p->pressed_ms[i] = now_ms;
            }
        } else if (first || was) {
            p->up_ms[i] = now_ms;
        }
    }
    p->down = (unsigned short)(buttons & p->buttons);
    p->reading = 1;
    p->at_ms = now_ms;
    return (unsigned short)(buttons & ~p->buttons);
}
/* The clicks since the last call; *late: those dropped for their age. */
static inline unsigned short ff7_hk_take(ff7_hk_pad *p, long long now_ms, unsigned short *late) {
    const unsigned short b = p->pressed;
    *late = 0;
    for (int i = 0; i < 2; i++)
        if (now_ms - p->pressed_ms[i] > FF7_HK_LATE_MS) *late |= (unsigned short)(b & (i ? FF7_HK_R3 : FF7_HK_L3));
    p->pressed = 0;
    return (unsigned short)(b & ~*late);
}
static inline void ff7_hk_rest(ff7_hk_pad *p) { p->reading = 0; p->pressed = 0; }
#endif
