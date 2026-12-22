/* src/host/ff7_load_drain.h: which frame waits for its texture uploads (FF7_GL_LOAD_DRAIN, patches/ffnx/nx-0032 and
 * patches/bgfx/nx-0009). */
#include "ff7_load_drain.h"
#include <stdio.h>
#include <string.h>

static int g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)
#define MB(n) ((uint64_t)(n) << 20)
#define STOP FF7_LD_STOP_US

static ff7_ld_ask ask(uint32_t textures, uint64_t bytes, uint64_t since_us)
{
    ff7_ld_ask a;
    memset(&a, 0, sizeof a);
    a.textures = textures;
    a.bytes = bytes;
    a.since_us = since_us;
    return a;
}
static int once(ff7_ld_ask a) { ff7_ld s = { 0, 0 }; return ff7_ld_next(&s, &a, STOP); }

/* the threshold: 8 textures or 2 MB, and a frame that was a stop already */
static int test_rule(void)
{
    CHECK(once(ask(0, 0, 500000)) == FF7_LD_FEW, "a long frame that made nothing");
    CHECK(once(ask(7, MB(2) - 1, 500000)) == FF7_LD_FEW, "just under both");
    CHECK(once(ask(8, 0, 500000)) == FF7_LD_DRAIN, "8 small ones");
    CHECK(once(ask(1, MB(2), 500000)) == FF7_LD_DRAIN, "2 MB in one");
    CHECK(once(ask(748, MB(46), 2700000)) == FF7_LD_DRAIN, "a world mesh");
    CHECK(once(ask(25, MB(18), STOP)) == FF7_LD_DRAIN && once(ask(25, MB(18), STOP - 1)) == FF7_LD_SHORT, "the stop, to the us");
    /* the loads measured on the console: the shortest load frame that made 8 or more took 50.1 ms */
    CHECK(once(ask(10, MB(1), 50100)) == FF7_LD_DRAIN, "the shortest measured");
    /* play at 60, at 30, and a frame that missed one more refresh: never, whatever it makes */
    for (uint32_t us = 0; us < STOP; us += 100)
        CHECK(once(ask(100, MB(100), us)) == FF7_LD_SHORT, "%u us is not a stop", us);
    return 0;
}

/* a pause on purpose is no stop: slow motion, 15 FPS. Only what the frame took without it counts */
static int test_pause(void)
{
    /* slow motion at a quarter, 60 Hz play: frames of 66.7 ms, 6 to 40 ms of them work. A texture animation: never */
    ff7_ld s = { 0, 0 };
    for (uint64_t work = 6000; work < STOP; work += 100) {
        ff7_ld_ask a = ask(8, MB(4), work < 66667 ? 66667 : work);
        a.pause_us = a.since_us - work;
        CHECK(ff7_ld_next(&s, &a, STOP) == FF7_LD_SHORT, "work of %u us in a slow frame", (unsigned)work);
    }
    CHECK(s.run == 0, "no wait was used up");
    /* a load in slow motion: late, so there is no pause left, or a short one */
    ff7_ld_ask a = ask(25, MB(18), 507000);
    CHECK(once(a) == FF7_LD_DRAIN, "a load without a pause");
    a.pause_us = 16000;
    CHECK(once(a) == FF7_LD_DRAIN, "... with one");
    a = ask(8, 0, STOP + 20000);
    a.pause_us = 20000;
    CHECK(once(a) == FF7_LD_DRAIN, "50 ms of work, to the us");
    a.pause_us = 20001;
    CHECK(once(a) == FF7_LD_SHORT, "one less");
    a.pause_us = STOP * 10;
    CHECK(once(a) == FF7_LD_SHORT, "a pause longer than the frame does not wrap");

    /* which pause: the limiter's stamps, in ticks. The last frame was sent at 1000, now is 2000 */
    CHECK(ff7_ld_pause(1000, 2000, 1100, 1700) == 600, "between the two");
    CHECK(ff7_ld_pause(1000, 2000, 0, 0) == 0, "never stamped");
    CHECK(ff7_ld_pause(1000, 2000, 400, 900) == 0, "before the last frame was sent");
    CHECK(ff7_ld_pause(1000, 2000, 900, 1300) == 300, "only the part after it");
    CHECK(ff7_ld_pause(1000, 2000, 1100, 700) == 0, "begun, no end seen (the \"Original\" rate)");
    CHECK(ff7_ld_pause(1000, 2000, 1100, 2500) == 0, "an end that is not yet");
    CHECK(ff7_ld_pause(1000, 2000, 1000, 2000) == 1000, "all of it");
    /* the "Original" rate has no limiter to stamp it: its slowest frame, 15 FPS in battles, is taken as the pause */
    a = ask(8, MB(4), 66700);
    a.pause_us = FF7_LD_ORIGINAL_US;
    CHECK(once(a) == FF7_LD_SHORT, "a battle at 15 FPS");
    a.since_us = 145000;
    CHECK(once(a) == FF7_LD_DRAIN, "a load of 145 ms there");
    return 0;
}

/* held, movie, restored: never, however much was made and however long it took */
static int test_never(void)
{
    for (int k = 1; k < 8; k++) {
        ff7_ld_ask a = ask(100, MB(100), 1000000);
        a.held = k & 1;
        a.movie = k >> 1 & 1;
        a.restored = k >> 2 & 1;
        const int want = a.held ? FF7_LD_HELD : a.movie ? FF7_LD_MOVIE : FF7_LD_RESTORED;
        CHECK(once(a) == want, "held %d movie %d restored %d", a.held, a.movie, a.restored);
    }
    /* ... and none of them uses up a drain */
    ff7_ld s = { 0, 0 };
    ff7_ld_ask a = ask(100, MB(100), 1000000);
    for (int i = 0; i < 100; i++) {
        a.held = i % 3 == 0;
        a.movie = i % 3 == 1;
        a.restored = i % 3 == 2;
        CHECK(ff7_ld_next(&s, &a, STOP) != FF7_LD_DRAIN, "%d", i);
    }
    CHECK(s.run == 0, "run %u", s.run);
    a.held = a.movie = a.restored = 0;
    CHECK(ff7_ld_next(&s, &a, STOP) == FF7_LD_DRAIN, "the load after them");
    return 0;
}

/* a run of loads: FF7_LD_RUN drains, then none until FF7_LD_QUIET drawn frames in a row made few */
static int test_limit(void)
{
    const ff7_ld_ask load = ask(8, 0, 60000), play = ask(1, 4096, 16667), quick = ask(8, 0, 16667);
    ff7_ld s = { 0, 0 };
    int drains = 0;
    for (int i = 0; i < 10000; i++) drains += ff7_ld_next(&s, &load, STOP) == FF7_LD_DRAIN;
    CHECK(drains == FF7_LD_RUN, "every frame, for ever: %d drains", drains);
    CHECK(ff7_ld_next(&s, &load, STOP) == FF7_LD_LIMIT, "said as the limit");
    for (unsigned i = 0; i + 1 < FF7_LD_QUIET; i++) CHECK(ff7_ld_next(&s, &play, STOP) == FF7_LD_FEW, "play");
    CHECK(ff7_ld_next(&s, &load, STOP) == FF7_LD_LIMIT, "one quiet frame too few");
    for (unsigned i = 0; i < FF7_LD_QUIET; i++) ff7_ld_next(&s, &play, STOP);
    CHECK(ff7_ld_next(&s, &load, STOP) == FF7_LD_DRAIN, "after a quiet second");

    /* every 10th frame: the same limit */
    s = (ff7_ld){ 0, 0 };
    drains = 0;
    for (int i = 0; i < 10000; i++) drains += ff7_ld_next(&s, i % 10 ? &play : &load, STOP) == FF7_LD_DRAIN;
    CHECK(drains == FF7_LD_RUN, "every 10th frame: %d drains", drains);
    /* many textures in short frames drain nothing, and are not quiet either */
    s = (ff7_ld){ FF7_LD_RUN, 0 };
    for (int i = 0; i < 1000; i++) CHECK(ff7_ld_next(&s, &quick, STOP) == FF7_LD_SHORT, "short");
    CHECK(ff7_ld_next(&s, &load, STOP) == FF7_LD_LIMIT, "still the same run");

    /* loads with a second of play between them: all of them, for as long as it goes on */
    s = (ff7_ld){ 0, 0 };
    drains = 0;
    for (int i = 0; i < 500; i++) {
        drains += ff7_ld_next(&s, &load, STOP) == FF7_LD_DRAIN;
        for (unsigned k = 0; k < FF7_LD_QUIET; k++) ff7_ld_next(&s, &play, STOP);
    }
    CHECK(drains == 500, "loads apart: %d", drains);
    /* the console's densest: two such loads in 5 s of play. A field, the swirl and the battle in a row fit */
    s = (ff7_ld){ 0, 0 };
    for (int i = 0; i < 3; i++) CHECK(ff7_ld_next(&s, &load, STOP) == FF7_LD_DRAIN, "load %d of a chain", i);
    /* the count of quiet frames does not wrap */
    s = (ff7_ld){ 1, ~0u };
    ff7_ld_next(&s, &play, STOP);
    CHECK(s.quiet == ~0u && s.run == 0, "quiet %u run %u", s.quiet, s.run);
    return 0;
}

int main(void)
{
    if (test_rule() || test_pause() || test_never() || test_limit()) return 1;
    printf("test_load_drain: ok (%d checks)\n", g_checks);
    return 0;
}
