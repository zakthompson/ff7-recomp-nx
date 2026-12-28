/* ff7_battle_res.h - FF7_BATTLE_RES (Switch 1): the size a battle is drawn at. The scene's target is a whole multiple of the game's 640x480 (854x480
 * wide), so for the console's own 1280x720 Automatic takes 2x, 1708x960: 1.78 times the screen's pixels, made smaller at the end. In the hand
 * a battle, the dearest scene there is, is drawn at the screen's size instead. Everything else keeps the usual size (FFNx nx-0048,
 * renderer.cpp). Header only. Tests: tests/nx/test_battle_res.c. */
#ifndef FF7_BATTLE_RES_H
#define FF7_BATTLE_RES_H
#include "ff7_knob.h"

enum { FF7_BATTLE_FULL = 0, FF7_BATTLE_SCREEN = 1, FF7_BATTLE_ALT = 2 };
/* The windows' "| scene" tag with "alt" (nx_perf.h's NX_PERF_SCENE_FULL and _SCREEN) */
enum { FF7_BATTLE_TAG_FULL = 3, FF7_BATTLE_TAG_SCREEN = 4 };

/* The size without the setting. A test build may give its own (-DFF7_BATTLE_DEFAULT=...). */
#ifndef FF7_BATTLE_DEFAULT
#if defined(__SWITCH__) && !defined(__SWITCH2__)
#define FF7_BATTLE_DEFAULT FF7_BATTLE_SCREEN
#else
#define FF7_BATTLE_DEFAULT FF7_BATTLE_FULL
#endif
#endif

/* Unset or empty: `def`; "screen", "full", "alt"; anything else: `def`, *bad set. */
static inline int ff7_battle_knob(const char *e, int def, int *bad)
{
    *bad = 0;
    if (!e || !*e) return def;
    if (!strcmp(e, "screen")) return FF7_BATTLE_SCREEN;
    if (!strcmp(e, "full")) return FF7_BATTLE_FULL;
    if (!strcmp(e, "alt")) return FF7_BATTLE_ALT;
    *bad = 1;
    return def;
}

/* The console's own screen. Docked the picture is 1920x1080 (src/nx/nx_display_target.c). */
#define FF7_SCREEN_H 720
static inline int ff7_battle_docked(int out_w, int out_h) { return out_w * 9 > FF7_SCREEN_H * 16 || out_h > FF7_SCREEN_H; }

/* Why a battle has the usual size (SMALL: it has not) */
enum { FF7_BATTLE_SMALL = 0, FF7_BATTLE_ASKED, FF7_BATTLE_ELSEWHERE, FF7_BATTLE_DOCKED, FF7_BATTLE_CHOSEN, FF7_BATTLE_NO_LARGER, FF7_BATTLE_NOT_NOW };
/* here: a renderer the setting is for; automatic: the launcher's Resolution, no number of the player's; battle: the battle module runs;
 * full: the usual target */
typedef struct { int knob, here, docked, automatic, battle, full_w, full_h; } ff7_battle_in;
typedef struct { int w, h; } ff7_battle_size;

/* The scene's size: as high as the screen, as wide as the usual target's proportion asks, even (16:9: 1280, not 1281), and never larger. */
static inline ff7_battle_size ff7_battle_rule(const ff7_battle_in *in, int *why)
{
    ff7_battle_size s = { in->full_w, in->full_h };
    *why = in->knob == FF7_BATTLE_FULL ? FF7_BATTLE_ASKED
         : !in->here ? FF7_BATTLE_ELSEWHERE
         : in->docked ? FF7_BATTLE_DOCKED
         : !in->automatic ? FF7_BATTLE_CHOSEN
         : in->full_h <= FF7_SCREEN_H ? FF7_BATTLE_NO_LARGER
         : !in->battle ? FF7_BATTLE_NOT_NOW : FF7_BATTLE_SMALL;
    if (*why != FF7_BATTLE_SMALL) return s;
    s.w = in->full_w * FF7_SCREEN_H / in->full_h & ~1;
    s.h = FF7_SCREEN_H;
    return s;
}

/* Which of the two targets is in use. It changes at a clear of the colour by the game alone, which leaves nothing of the old picture (ff7_scene_format.h's
 * ff7_scene_free says when such a clear is free of anything else that wants it). The battle clears at the start of each frame; its first is after
 * the load, with the swirl's last frame, black, on the screen. The swirl draws over the field's picture, so it keeps the field's size: it clears
 * once, to black, after its last draw. What comes after a battle (the results, a field, the map, game over) clears in its first frame. */
typedef struct {
    int knob;
    int small;       /* the small target is in use */
    ff7_turn turn;   /* alt: on, the small one is due */
} ff7_battle;

static inline void ff7_battle_start(ff7_battle *b, int knob)
{
    memset(b, 0, sizeof *b);
    b->knob = knob;
}

/* The targets were made again (start, dock, undock): the usual one is in use */
static inline void ff7_battle_targets_made(ff7_battle *b) { b->small = 0; }

/* A clear of the colour; can: the small target is there. 1: the other target takes over, before the clear. */
static inline int ff7_battle_clear(ff7_battle *b, int can, int battle, int free)
{
    const int due = can && battle && (b->knob == FF7_BATTLE_SCREEN || (b->knob == FF7_BATTLE_ALT && b->turn.on));
    if (!can || !free || b->small == due) return 0;
    b->small = due;
    return 1;
}

/* After a frame that was shown; counts: drawn, in a battle. 1: a turn is over. */
static inline int ff7_battle_frame(ff7_battle *b, uint32_t frame_ms, int counts)
{
    return b->knob == FF7_BATTLE_ALT && ff7_turn_frame(&b->turn, frame_ms, counts);
}

/* A scissor's edges in pixels, of a value in the game's units: the first pixel, and the one after the last, of those whose centre lies in the
 * rectangle or on its edge. At a whole multiple that is the value times it. At 1.5 FFNx's own rounding, down for the place and down for the
 * width, leaves out the last line or column of a rectangle at an odd place. */
static inline int ff7_battle_floor(long long a, long long b) { return (int)(a / b - (a % b < 0)); }
static inline int ff7_battle_first(int v, int size, int units) { return ff7_battle_floor(2ll * v * size + units - 1, 2ll * units); }
static inline int ff7_battle_end(int v, int size, int units) { return ff7_battle_floor(2ll * v * size + units, 2ll * units); }

/* A scissor in one direction, for bgfx::setScissor, of the place and length the renderer keeps in 16 bits: a place below zero is one, as bgfx
 * reads its own. No length stays none: bgfx then skips the draw. */
typedef struct { int at, len; } ff7_battle_span;
static inline ff7_battle_span ff7_battle_scissor(uint16_t at, uint16_t len, int size, int units)
{
    const int from = (int16_t)at;
    ff7_battle_span s = { ff7_battle_first(from, size, units), 0 };
    if (len) s.len = ff7_battle_end(from + len, size, units) - s.at;
    return s;
}
#endif
