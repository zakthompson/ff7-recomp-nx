/*
 * ff7_audio_gap.h - when the sound has a gap, by time (ff7_audio_out_audren.c; tests/hle/test_audio_mix.c).
 *
 * The feeder refills the wave buffers it finds played. "All of them played" is not the only gap: a mix that takes 1.4 s
 * begins with one buffer played and three queued, and at the next look one is queued and three played. So the queue's end is
 * kept as a time: at a look, what is still queued lasts at most `kept` whole blocks from now; new blocks queued after that
 * end come too late, and the output was dry in between. It is the latest possible end (how much of the block that plays has
 * been played is not known), so a gap that is counted was one, at least that long; one shorter than a block can be missed.
 * Any clock, as long as the block's length is in its units. No state outside the struct.
 */
#ifndef FF7_AUDIO_GAP_H
#define FF7_AUDIO_GAP_H
#include <stdint.h>

typedef struct { uint64_t end; } ff7_audio_gap;   /* 0: nothing known (the start, a resume) */

static inline void ff7_audio_gap_reset(ff7_audio_gap *g) { g->end = 0; }

/* The feeder looked: kept blocks are not played yet. The one that plays may be nearly over, the others last their whole length:
 * an end before that is out of date (the console slept: the clock went on, the voice did not). */
static inline void ff7_audio_gap_look(ff7_audio_gap *g, uint64_t now, int kept, uint64_t block) {
    const uint64_t end = now + (uint64_t)kept * block;
    if (g->end ? end < g->end : kept > 0) g->end = end;
    else if (kept > 0 && g->end + block < end) g->end = end - block;
}

/* It has mixed `blocks` new ones and queues them now: how long the output was dry before them (0: it was not). */
static inline uint64_t ff7_audio_gap_queued(ff7_audio_gap *g, uint64_t now, int blocks, uint64_t block) {
    if (blocks <= 0) return 0;
    const uint64_t dry = g->end && now > g->end ? now - g->end : 0;
    if (!g->end || dry) g->end = now;
    g->end += (uint64_t)blocks * block;
    return dry;
}
#endif
