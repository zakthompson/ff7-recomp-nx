/* ff7_scene_format.h - FF7_SCENE_FORMAT (Switch 1): the colour format of the target the scene is drawn into, 8 bytes a pixel (rgba16, as
 * FFNx makes it) or 4 (rgb10a2, Switch 1's default), or both in turns (alt, for measuring), and when the one target may take over from the
 * other (FFNx nx-0047, renderer.cpp). Header only. Tests: tests/nx/test_scene_format.c. */
#ifndef FF7_SCENE_FORMAT_H
#define FF7_SCENE_FORMAT_H
#include "ff7_knob.h"

/* ASIS: FFNx's own choice, and nothing of this file in use. The two formats' numbers are nx_perf.h's NX_PERF_SCENE_*. */
enum { FF7_SCENE_ASIS = 0, FF7_SCENE_RGBA16 = 1, FF7_SCENE_RGB10A2 = 2, FF7_SCENE_ALT = 3 };

/* "rgba16", "rgb10a2", "alt"; unset or empty: ASIS, which leaves the choice to the build's default (ff7_scene_choose); anything else too, *bad set. */
static inline int ff7_scene_format(const char *e, int *bad)
{
    *bad = 0;
    if (!e || !*e) return FF7_SCENE_ASIS;
    if (!strcmp(e, "rgba16")) return FF7_SCENE_RGBA16;
    if (!strcmp(e, "rgb10a2")) return FF7_SCENE_RGB10A2;
    if (!strcmp(e, "alt")) return FF7_SCENE_ALT;
    *bad = 1;
    return FF7_SCENE_ASIS;
}

/* The format without the setting. Measured on the console, RGB10A2 makes the scene's pass 0.5 ms shorter at 384 MHz.
 * A test build may give its own (-DFF7_SCENE_DEFAULT=...). */
#ifndef FF7_SCENE_DEFAULT
#if defined(__SWITCH__) && !defined(__SWITCH2__)
#define FF7_SCENE_DEFAULT FF7_SCENE_RGB10A2
#else
#define FF7_SCENE_DEFAULT FF7_SCENE_ASIS
#endif
#endif
/* The setting's word for a format */
static inline const char *ff7_scene_name(int f)
{
    return f == FF7_SCENE_RGBA16 ? "rgba16" : f == FF7_SCENE_RGB10A2 ? "rgb10a2" : f == FF7_SCENE_ALT ? "alt" : "FFNx's own choice";
}

/* Why a format is not the one asked for */
enum { FF7_SCENE_OK = 0, FF7_SCENE_BAD, FF7_SCENE_ELSEWHERE, FF7_SCENE_HDR, FF7_SCENE_NO_RGBA16, FF7_SCENE_NO_RGB10A2 };
/* here: a renderer the setting is for; hdr: the screen's; the formats the GPU can draw into */
typedef struct { int here, hdr, rgba16, rgb10a2; } ff7_scene_gpu;

static inline int ff7_scene_refused(int knob, const ff7_scene_gpu *g)
{
    if (knob == FF7_SCENE_ASIS) return FF7_SCENE_OK;
    if (!g->here) return FF7_SCENE_ELSEWHERE;
    if (g->hdr) return FF7_SCENE_HDR;
    if (knob != FF7_SCENE_RGB10A2 && !g->rgba16) return FF7_SCENE_NO_RGBA16;
    if (knob != FF7_SCENE_RGBA16 && !g->rgb10a2) return FF7_SCENE_NO_RGB10A2;
    return FF7_SCENE_OK;
}

/* What is used: the setting; when it is unset, not understood or refused the default `def`; when that is refused as is. *why: what is wrong with
 * the setting (unset: with the default); *why_def: what else is wrong with the default taken in its place. */
static inline int ff7_scene_choose(const char *e, int def, const ff7_scene_gpu *g, int *why, int *why_def)
{
    int bad;
    const int set = ff7_scene_format(e, &bad), asked = set == FF7_SCENE_ASIS ? def : set;
    *why = bad ? FF7_SCENE_BAD : ff7_scene_refused(asked, g);
    *why_def = FF7_SCENE_OK;
    if (*why == FF7_SCENE_OK) return asked;
    const int no = ff7_scene_refused(def, g);
    if (no == FF7_SCENE_OK) return def;
    if (no != *why) *why_def = no;
    return FF7_SCENE_ASIS;
}

/* The target may only change where nobody can want the old picture any more: at a frame's first clear of the colour, before its first draw.
 * Until then the old target holds the last frame, for the quick menu that shows it again and for a capture (the battle's swirl) taken
 * ahead of the clear. A capture's texture is made in the target's format, as the copy needs it, and may be filled later in the frame:
 * between the two the target stays. */
typedef struct {
    int knob;
    int format;            /* the target in use: FF7_SCENE_RGBA16 or _RGB10A2; _ASIS: FFNx's own choice */
    ff7_turn turn;         /* alt: on, rgb10a2 is due */
    unsigned captures;     /* made in this frame and not filled yet */
} ff7_scene;

static inline void ff7_scene_start(ff7_scene *s, int knob)
{
    memset(s, 0, sizeof *s);
    s->knob = knob;
    s->format = knob == FF7_SCENE_ALT ? FF7_SCENE_RGBA16 : knob;
}

/* The target in use may be left for another at this clear of the colour (FF7_BATTLE_RES asks it too: ff7_battle_res.h) */
static inline int ff7_scene_free(const ff7_scene *s, int drawn, int skipped) { return !drawn && !skipped && !s->captures; }

/* A clear of the colour. 1: the other target takes over, before the clear (format is then its). */
static inline int ff7_scene_clear(ff7_scene *s, int drawn, int skipped)
{
    if (s->knob != FF7_SCENE_ALT || !ff7_scene_free(s, drawn, skipped)) return 0;
    const int due = s->turn.on ? FF7_SCENE_RGB10A2 : FF7_SCENE_RGBA16;
    if (s->format == due) return 0;
    s->format = due;
    return 1;
}

static inline void ff7_scene_capture_made(ff7_scene *s) { s->captures++; }
static inline void ff7_scene_capture_filled(ff7_scene *s) { if (s->captures) s->captures--; }

/* After a frame that was shown: its time counts when something was drawn. 1: a turn is over. */
static inline int ff7_scene_frame(ff7_scene *s, uint32_t frame_ms, int drawn)
{
    s->captures = 0;
    return s->knob == FF7_SCENE_ALT && ff7_turn_frame(&s->turn, frame_ms, drawn);
}
#endif
