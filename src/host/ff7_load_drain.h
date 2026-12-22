/*
 * ff7_load_drain.h - a load's texture uploads end inside the load frame (FF7_GL_LOAD_DRAIN, Switch 1; S1c Task 33). Pure
 * decisions, header only; what follows from them is FFNx's (patches/ffnx/nx-0032: Renderer::ff7rFrame) and bgfx's
 * (patches/bgfx/nx-0009). Tests: tests/nx/test_load_drain.c.
 *
 * bgfx makes textures on its render thread, one frame behind the game. After a field's load that takes about 50 ms, and what
 * it leaves behind makes the frame after it slow too: the game's next two frames wait for it, 56-60 ms each. A longer load
 * is better than a slow frame in play. So after such a frame the game waits at once, while the old picture still shows.
 *
 * Which frame? Three things must be true:
 *   - much was made: FF7_LD_TEXTURES textures or FF7_LD_BYTES. Counted on the game thread, as the textures are asked for;
 *   - the frame was a stop already: FF7_LD_STOP_US since the last one was sent. So play never waits: a mod's texture
 *     animation, or an effect in a battle, makes its textures in frames far shorter than that, and bgfx makes them beside
 *     the game. (In slow motion, and at 15 FPS, every frame is longer than that. A wait there is taken from the pause that
 *     follows the frame anyway.) In Switch 1's logs every load frame with 8 or more textures took at least 50.1 ms (102 of them);
 *   - it is not the quick menu's held frame, not in a movie, and not the first frame after a save state was loaded.
 *
 * The limit: a mod that makes that much in every frame, each of them slow, must not be made slower for good. After FF7_LD_RUN
 * waits without FF7_LD_QUIET frames in a row between them that made little, there are no more until such a pause comes.
 * Loads come nowhere near it: the densest in the logs are 2 in 5 s, and a start of the game has 4 or 5 in its first 90 frames.
 */
#ifndef FF7_LOAD_DRAIN_H
#define FF7_LOAD_DRAIN_H
#include <stdint.h>

#define FF7_LD_TEXTURES 8u
#define FF7_LD_BYTES (2ull << 20)
#define FF7_LD_STOP_US 50000u          /* three refreshes at 60 Hz: what FF7_PERF calls a hitch */
#define FF7_LD_RUN 8u
#define FF7_LD_QUIET 60u               /* drawn frames: about a second */

typedef struct {
    uint32_t textures;                 /* made with their picture since the last frame was sent */
    uint64_t bytes;                    /* ... of these */
    uint64_t since_us;                 /* since the last frame was sent, its own wait not counted */
    int held, movie, restored;
} ff7_ld_ask;
typedef struct {
    unsigned run;                      /* waits since the last pause */
    unsigned quiet;                    /* drawn frames in a row that made little */
} ff7_ld;

enum { FF7_LD_FEW, FF7_LD_HELD, FF7_LD_MOVIE, FF7_LD_RESTORED, FF7_LD_SHORT, FF7_LD_LIMIT, FF7_LD_DRAIN };

/* One frame about to be sent (stop_us: FF7_LD_STOP_US, but for the Mac's tests). FF7_LD_DRAIN: wait after it. */
static inline int ff7_ld_next(ff7_ld *s, const ff7_ld_ask *a, uint64_t stop_us)
{
    if (a->held) return FF7_LD_HELD;   /* not a frame of the game */
    if (a->textures < FF7_LD_TEXTURES && a->bytes < FF7_LD_BYTES) {
        if (s->quiet != ~0u) s->quiet++;
        if (s->quiet >= FF7_LD_QUIET) s->run = 0;
        return FF7_LD_FEW;
    }
    s->quiet = 0;
    if (a->movie) return FF7_LD_MOVIE;
    if (a->restored) return FF7_LD_RESTORED;
    if (a->since_us < stop_us) return FF7_LD_SHORT;
    if (s->run >= FF7_LD_RUN) return FF7_LD_LIMIT;
    s->run++;
    return FF7_LD_DRAIN;
}
#endif
