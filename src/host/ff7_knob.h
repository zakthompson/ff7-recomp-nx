/* ff7_knob.h - a setting that is off, on, or both in turns, and the turns: FF7_LIGHT_LEAN (ff7_light.h, FFNx nx-0027 and
 * nx-0035), FF7_FIELD_NATIVE (ff7_field_native.c) and FF7_PACE (ff7_pace.c). Header only. Tests: tests/nx/test_light.c. */
#ifndef FF7_KNOB_H
#define FF7_KNOB_H
#include <stdint.h>
#include <string.h>

/* FF7_KNOB_ALT (test builds): off and on in turns of FF7_TURN_MS of play, whose turn it is named on the screen. */
enum { FF7_KNOB_OFF = 0, FF7_KNOB_ON = 1, FF7_KNOB_ALT = 2 };
#define FF7_TURN_MS 10000

/* Unset or empty: `def`; "0", "1", "alt"; anything else: `def`, *bad set. */
static inline int ff7_knob(const char *e, int def, int *bad)
{
    *bad = 0;
    if (!e || !*e) return def;
    if (!strcmp(e, "0")) return FF7_KNOB_OFF;
    if (!strcmp(e, "1")) return FF7_KNOB_ON;
    if (!strcmp(e, "alt")) return FF7_KNOB_ALT;
    *bad = 1;
    return def;
}

/* Play time: the time since the frame before, of the frames that count only. A long frame (a load, a held game) counts as
 * FF7_TURN_FRAME_MS at most. Returns 1 when the turn changes after this frame. */
#define FF7_TURN_FRAME_MS 100
typedef struct { uint32_t ms; int on; } ff7_turn;
static inline int ff7_turn_frame(ff7_turn *t, uint32_t frame_ms, int counts)
{
    if (!counts) return 0;
    t->ms += frame_ms < FF7_TURN_FRAME_MS ? frame_ms : FF7_TURN_FRAME_MS;
    if (t->ms < FF7_TURN_MS) return 0;
    t->ms = 0;
    t->on = !t->on;
    return 1;
}
#endif
