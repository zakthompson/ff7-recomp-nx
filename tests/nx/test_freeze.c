/* src/nx/nx_freeze_rules.h: when the freeze watcher takes a picture, and what it reads of a paused thread's stack. */
#include "nx_freeze_rules.h"
#include <stdlib.h>

static int g_checks;
#define CHECK(c) do { g_checks++; if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

/* a run of the program: counters that move unless they are held */
static nx_fz z;
static uint64_t now;
static uint32_t beat[3], steps;
static int hold[3], away, shots, stood;
static nx_fz_shot last;

static void look(void)
{
    for (int i = 0; i < 3; i++) if (!hold[i]) beat[i] += 3;
    nx_fz_shot s;
    const int r = nx_fz_look(&z, now, beat, steps, away, &s);
    if (r != NX_FZ_NOTHING) last = s;
    shots += r == NX_FZ_SHOOT;
    stood += r == NX_FZ_STOOD;
}
static void run(unsigned ms) { for (unsigned t = 0; t < ms; t += NX_FZ_WAKE_MS) { now += NX_FZ_WAKE_MS; look(); } }
static void begin(void)
{
    memset(&z, 0, sizeof z);
    memset(hold, 0, sizeof hold);
    now = 5000; steps = 0; away = shots = stood = 0;
    look();
    run(1000);
}

static int stops(void)
{
    begin();
    CHECK(!shots);
    /* one counter still for 250 ms: none; 300: one; 800: a second, and no more however long it lasts */
    hold[1] = 1;
    run(250);
    CHECK(!shots);
    run(50);
    CHECK(shots == 1 && last.still[NX_FZ_RENDER] == 300 && !last.still[NX_FZ_GAME] && !last.still[NX_FZ_MIXER] && !last.load && last.no == 1 && last.of == 20);
    run(450);
    CHECK(shots == 1);
    run(50);
    CHECK(shots == 2 && last.still[NX_FZ_RENDER] == 800 && last.no == 2);
    run(20000);
    CHECK(shots == 2);
    /* it moves again: the next stop is a new one */
    hold[1] = 0;
    run(100);
    hold[1] = 1;
    run(300);
    CHECK(shots == 3);

    /* two that stop at nearly the same time are one picture; the third, which stops while they still stand, has its own */
    begin();
    hold[0] = 1;
    run(50);
    hold[1] = 1;
    run(300);
    CHECK(shots == 1 && last.still[NX_FZ_GAME] == 300 && last.still[NX_FZ_RENDER] == 250);
    run(100);
    CHECK(shots == 1);
    hold[2] = 1;
    run(300);
    CHECK(shots == 2 && last.still[NX_FZ_MIXER] == 300 && last.still[NX_FZ_GAME] == 750);
    /* a counter that never moved (no sound, no renderer yet) is not watched */
    memset(&z, 0, sizeof z);
    memset(beat, 0, sizeof beat);
    hold[0] = hold[1] = hold[2] = 1;
    shots = 0;
    look();
    run(5000);
    CHECK(!shots);
    return 0;
}

static int budgets(void)
{
    /* loads are told by what was done meanwhile, and do not use up the pictures of the game */
    begin();
    for (int k = 0; k < 30; k++) {
        hold[0] = hold[1] = 1;
        for (int i = 0; i < 40; i++) { steps += 5; run(50); }
        hold[0] = hold[1] = 0;
        run(500);
    }
    CHECK(shots == NX_FZ_MAX_LOAD && last.load && last.no == NX_FZ_MAX_LOAD && last.of == NX_FZ_MAX_LOAD && z.play == 0);
    CHECK(z.over_load == 2 * 30 - NX_FZ_MAX_LOAD && !z.over_play);   /* what had no picture is counted */
    for (int k = 0; k < 30; k++) {
        hold[0] = 1;
        steps += NX_FZ_LOAD_STEPS - 1;   /* a few files: a freeze in one of them, not a load */
        run(900);
        hold[0] = 0;
        run(500);
    }
    CHECK(shots == NX_FZ_MAX_LOAD + NX_FZ_MAX_PLAY && !last.load && last.no == NX_FZ_MAX_PLAY);
    CHECK(z.over_play == 2 * 30 - NX_FZ_MAX_PLAY && z.over_load == 2 * 30 - NX_FZ_MAX_LOAD);
    return 0;
}

static int whole_program(void)
{
    /* HOME: nothing stands still that should not; back: from the start */
    begin();
    hold[0] = hold[1] = hold[2] = 1;
    away = 1;
    run(60000);
    away = 0;
    run(250);
    CHECK(!shots && !stood);
    run(50);
    CHECK(shots == 1);
    /* the watcher itself did not run (the system held the program): said, no picture of it, and the stop begins anew */
    begin();
    hold[0] = 1;
    run(200);
    now += 5850;
    look();
    CHECK(!shots && stood == 1 && last.still[0] == 5800);
    run(250);
    CHECK(!shots);
    run(50);
    CHECK(shots == 1);
    /* a late wake below that is none */
    begin();
    now += 250;
    look();
    CHECK(!stood && !shots);
    return 0;
}

static int walks(void)
{
    static uint64_t s[64] __attribute__((aligned(16)));
    uint64_t out[NX_FZ_CALLERS + 1];
    const uint64_t lo = (uint64_t)(uintptr_t)s, hi = lo + sizeof s;
#define AT(i) (lo + (uint64_t)(i) * 8)
#define RECORD(i, to, r) (s[i] = (to), s[(i) + 1] = (r))
    /* three records, the last one ends the chain */
    RECORD(4, AT(10), 0x101);
    RECORD(10, AT(20), 0x102);
    RECORD(20, 0, 0x103);
    CHECK(nx_fz_walk(AT(4), AT(2), lo, hi, out, 12) == 3 && out[0] == 0x101 && out[1] == 0x102 && out[2] == 0x103);
    CHECK(nx_fz_walk(AT(4), AT(2), lo, hi, out, 2) == 2);
    /* the bounds: outside, below sp, the last whole record, half a record, not aligned */
    CHECK(nx_fz_walk(hi, AT(2), lo, hi, out, 12) == 0 && nx_fz_walk(lo - 16, lo, lo, hi, out, 12) == 0 && nx_fz_walk(AT(4), AT(5), lo, hi, out, 12) == 0);
    RECORD(62, 0, 0x104);
    CHECK(nx_fz_walk(AT(62), AT(2), lo, hi, out, 12) == 1 && nx_fz_walk(AT(63), AT(2), lo, hi, out, 12) == 0 && nx_fz_walk(AT(4) + 4, AT(2), lo, hi, out, 12) == 0);
    /* sp not on this stack: nothing is read */
    CHECK(nx_fz_walk(AT(4), hi, lo, hi, out, 12) == 0 && nx_fz_walk(AT(4), lo - 8, lo, hi, out, 12) == 0);
    /* a broken chain: out of the stack, near the end of the address space, no return address */
    RECORD(10, 0xdead0000beef0000ull, 0x102);
    CHECK(nx_fz_walk(AT(4), AT(2), lo, hi, out, 12) == 2);
    RECORD(10, ~0ull - 7, 0x102);
    CHECK(nx_fz_walk(AT(4), AT(2), lo, hi, out, 12) == 2);
    RECORD(10, AT(20), 0);
    CHECK(nx_fz_walk(AT(4), AT(2), lo, hi, out, 12) == 1);
    /* a loop: onto itself, and back down */
    RECORD(10, AT(10), 0x102);
    CHECK(nx_fz_walk(AT(4), AT(2), lo, hi, out, 12) == 2);
    RECORD(10, AT(4), 0x102);
    CHECK(nx_fz_walk(AT(4), AT(2), lo, hi, out, 12) == 2);
    /* more records than a picture holds */
    for (int i = 0; i < 31; i++) RECORD(2 * i, AT(2 * i + 2), 0x200 + i);
    out[NX_FZ_CALLERS] = 7;
    CHECK(nx_fz_walk(AT(0), lo, lo, hi, out, NX_FZ_CALLERS) == NX_FZ_CALLERS && out[11] == 0x20b && out[NX_FZ_CALLERS] == 7);
    return 0;
}

static int lines(void)
{
    char b[600];
    nx_fz_pic p = { .shot = { .load = 0, .no = 3, .of = 20, .still = { 312, 300, 0 }, .steps = 2 }, .at = 123456, .mode = 3, .took_us = 210, .n = 9 };
    nx_fz_head(&p, b, sizeof b);
    CHECK(!strcmp(b, "nx: perf: freeze play 3 of 20 at 123.5 s: mode 3, stood still: game 312 ms, render 300 ms, mixer 0 ms; load steps 2; "
                     "9 thread(s) in 210 us"));
    p.shot.load = 1;
    p.more = 4;
    nx_fz_head(&p, b, sizeof b);
    CHECK(strstr(b, "freeze load 3 of 20 ") && strstr(b, "9 thread(s), 4 left out in 210 us"));
    nx_fz_thread t = { .tid = 145, .entry = 0x1234, .pc = 0x8000100, .lr = 0x8000200, .sp = 0x50, .fp = 0x60, .role = 1, .n = 3,
                       .ret = { 0x8000300, 0x7ffffff, 0x8001000 } };
    nx_fz_line(&t, 0x8000000, 0x8001000, b, sizeof b);
    CHECK(!strcmp(b, "nx: perf: freeze thread render id 145 entry +0x1234: pc +0x100 lr +0x200 sp 0x50 fp 0x60 from +0x300 0x7ffffff 0x8001000"));
    t.role = -1;
    t.state = NX_FZ_THR_NOT_RUNNING;
    nx_fz_line(&t, 0x8000000, 0x8001000, b, sizeof b);
    CHECK(!strcmp(b, "nx: perf: freeze thread other id 145 entry +0x1234: not running"));
    /* the longest line fits the 512 bytes a thread that nx_freeze.c has for them, and one that does not fit is cut, not written past */
    t.state = NX_FZ_THR_OK;
    t.tid = t.entry = t.pc = t.lr = t.sp = t.fp = ~0ull;
    t.n = NX_FZ_CALLERS;
    for (int i = 0; i < NX_FZ_CALLERS; i++) t.ret[i] = ~0ull;
    CHECK(nx_fz_line(&t, 0, 1, b, sizeof b) < 512);
    for (size_t n = 1; n < sizeof b; n++) {
        memset(b, 'x', sizeof b);
        nx_fz_line(&t, 0, 1, b, n);
        CHECK(memchr(b, 0, n) && b[n] == 'x');
    }
    return 0;
}

int main(void)
{
    if (stops() || budgets() || whole_program() || walks() || lines()) return 1;
    printf("test_freeze: %d checks passed\n", g_checks);
    return 0;
}
