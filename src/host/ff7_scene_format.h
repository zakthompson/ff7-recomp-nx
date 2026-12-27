/* ff7_scene_format.h - FF7_SCENE_FORMAT (Switch 1, a measuring setting): the colour format of the target the scene is drawn into, 8 bytes a
 * pixel (rgba16, as FFNx makes it) or 4 (rgb10a2), or both in turns (alt), and when the one target may take over from the other (FFNx
 * nx-0047, renderer.cpp). Header only. Tests: tests/nx/test_scene_format.c. */
#ifndef FF7_SCENE_FORMAT_H
#define FF7_SCENE_FORMAT_H
#include "ff7_knob.h"

/* ASIS: not set, FFNx's own choice, and nothing of this file in use. The two formats' numbers are nx_perf.h's NX_PERF_SCENE_*. */
enum { FF7_SCENE_ASIS = 0, FF7_SCENE_RGBA16 = 1, FF7_SCENE_RGB10A2 = 2, FF7_SCENE_ALT = 3 };

/* Unset or empty: as is; "rgba16", "rgb10a2", "alt"; anything else: as is, *bad set. */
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

/* The target may only change where nobody can want the old picture any more: at a frame's first clear of the colour, before its first draw.
 * Until then the old target holds the last frame, for the quick menu that shows it again and for a capture (the battle's swirl) taken
 * ahead of the clear. A capture's texture is made in the target's format, as the copy needs it, and may be filled later in the frame:
 * between the two the target stays. */
typedef struct {
    int knob;
    int format;            /* the target in use: FF7_SCENE_RGBA16 or _RGB10A2; _ASIS: the setting is not in use */
    ff7_turn turn;         /* alt: on, rgb10a2 is due */
    unsigned captures;     /* made in this frame and not filled yet */
} ff7_scene;

static inline void ff7_scene_start(ff7_scene *s, int knob)
{
    memset(s, 0, sizeof *s);
    s->knob = knob;
    s->format = knob == FF7_SCENE_ALT ? FF7_SCENE_RGBA16 : knob;
}

/* A clear of the colour. 1: the other target takes over, before the clear (format is then its). */
static inline int ff7_scene_clear(ff7_scene *s, int drawn, int skipped)
{
    if (s->knob != FF7_SCENE_ALT || drawn || skipped || s->captures) return 0;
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
