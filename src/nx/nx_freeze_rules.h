/* nx_freeze_rules.h - the freeze watcher's rules (S1c Task 27; src/nx/nx_freeze.c runs them on the console): when a stop is worth a
 * picture, how far up a paused thread's stack to read, and the lines. Pure, header only: tests/nx/test_freeze.c. */
#ifndef NX_FREEZE_RULES_H
#define NX_FREEZE_RULES_H
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define NX_FZ_WAKE_MS   50      /* the watcher looks this often */
#define NX_FZ_FIRST_MS  300     /* a counter stood still for this long: a picture */
#define NX_FZ_AGAIN_MS  800     /* ... and once more */
#define NX_FZ_MERGE_MS  100     /* a second counter's turn so soon after a picture: that picture shows it */
#define NX_FZ_LATE_MS   250     /* the watcher itself came this late: the whole program stood still, no thread did it */
#define NX_FZ_MAX_PLAY  20      /* pictures a run */
#define NX_FZ_MAX_LOAD  6       /* ... and of loads, apart from those */
#define NX_FZ_LOAD_STEPS 16     /* files, textures or programs done since the counter moved: it is a load that takes long */
#define NX_FZ_CALLERS   12
#define NX_FZ_THREADS   24      /* threads in one picture */

enum { NX_FZ_GAME, NX_FZ_RENDER, NX_FZ_MIXER, NX_FZ_COUNTERS };   /* ff7_perf.h's FF7R_BEAT_* */

typedef struct {
    int begun;
    uint64_t looked, taken;                 /* ms: the last look, the last picture */
    uint32_t seen[NX_FZ_COUNTERS];          /* each counter's value, */
    uint64_t moved[NX_FZ_COUNTERS];         /* ... when it was seen to change, */
    uint32_t steps_at[NX_FZ_COUNTERS];      /* ... the load steps then, */
    uint8_t armed[NX_FZ_COUNTERS];          /* ... whether it ever moved, */
    uint8_t stage[NX_FZ_COUNTERS];          /* ... and the pictures this stop had (0, 1, 2) */
    unsigned play, load;                    /* pictures taken */
    unsigned over_play, over_load;          /* ... and not taken: the run's number was used up */
} nx_fz;

typedef struct {
    int load;                               /* a load's (the smaller budget) */
    unsigned no, of;                        /* the n-th of its kind, of how many */
    uint32_t still[NX_FZ_COUNTERS];         /* ms each counter stands still; 0 moving or never seen to move */
    uint32_t steps;                         /* load steps since the counter that stopped last moved */
} nx_fz_shot;

enum { NX_FZ_NOTHING, NX_FZ_SHOOT, NX_FZ_STOOD };   /* STOOD: the whole program stood still, shot->still[0] is how long */

/* One look at the counters. away: the program is not in focus (HOME, sleep): nothing is a stop then. */
static inline int nx_fz_look(nx_fz *z, uint64_t now, const uint32_t beat[NX_FZ_COUNTERS], uint32_t steps, int away, nx_fz_shot *shot)
{
    memset(shot, 0, sizeof *shot);
    const uint64_t gap = z->begun ? now - z->looked : 0;
    const int stood = gap >= NX_FZ_LATE_MS + NX_FZ_WAKE_MS;
    const int anew = !z->begun || away || stood;
    z->begun = 1;
    z->looked = now;
    int due = 0;
    for (int i = 0; i < NX_FZ_COUNTERS; i++) {
        if (beat[i] != z->seen[i]) z->armed[i] = 1;
        if (anew || beat[i] != z->seen[i] || !z->armed[i]) {
            z->seen[i] = beat[i];
            z->moved[i] = now;
            z->steps_at[i] = steps;
            z->stage[i] = 0;
            continue;
        }
        shot->still[i] = (uint32_t)(now - z->moved[i]);
        const int stage = shot->still[i] >= NX_FZ_AGAIN_MS ? 2 : shot->still[i] >= NX_FZ_FIRST_MS ? 1 : 0;
        if (stage <= z->stage[i]) continue;
        z->stage[i] = (uint8_t)stage;
        due = 1;
        const uint32_t s = steps - z->steps_at[i];
        if (s > shot->steps) shot->steps = s;
    }
    if (stood && !away) {
        shot->still[0] = (uint32_t)(gap - NX_FZ_WAKE_MS);
        return NX_FZ_STOOD;
    }
    if (!due || (z->taken && now - z->taken < NX_FZ_MERGE_MS)) return NX_FZ_NOTHING;
    shot->load = shot->steps >= NX_FZ_LOAD_STEPS;
    unsigned *const n = shot->load ? &z->load : &z->play;
    shot->of = shot->load ? NX_FZ_MAX_LOAD : NX_FZ_MAX_PLAY;
    if (*n >= shot->of) {
        ++*(shot->load ? &z->over_load : &z->over_play);
        return NX_FZ_NOTHING;
    }
    shot->no = ++*n;
    z->taken = now;
    return NX_FZ_SHOOT;
}

/* The return addresses up a chain of frame records (each: the caller's frame, the return address) from fp, inside [lo, hi), where
 * the thread's stack is, and not below sp. Ends at a record outside it or not aligned, and where the chain does not go up (its end, a
 * broken one, a loop). Memory reads only: the thread is paused. Returns how many. */
static inline int nx_fz_walk(uint64_t fp, uint64_t sp, uint64_t lo, uint64_t hi, uint64_t *out, int max)
{
    int n = 0;
    if (sp < lo || sp >= hi) return 0;   /* on another stack: these bounds say nothing */
    while (n < max && fp >= sp && fp < hi && hi - fp >= 16 && !(fp & 7)) {
        const uint64_t *const record = (const uint64_t *)(uintptr_t)fp;   /* host-only: the paused thread's own stack */
        const uint64_t next = record[0], ret = record[1];
        if (!ret) break;
        out[n++] = ret;
        if (next <= fp) break;
        fp = next;
    }
    return n;
}

/* one thread of a picture */
enum { NX_FZ_THR_OK, NX_FZ_THR_NOT_RUNNING };   /* not started yet, or ending */
typedef struct {
    uint64_t tid, entry, pc, lr, sp, fp;    /* entry: an offset, like the log's "thread N made" lines (0: the main thread) */
    int8_t role;                            /* ff7_perf.h's FF7R_PERF_THR_*, -1 another */
    uint8_t state, n;
    uint64_t ret[NX_FZ_CALLERS];
} nx_fz_thread;

typedef struct {
    nx_fz_shot shot;
    uint64_t at;                            /* ms since the watcher began */
    int mode;                               /* the last frame's game mode */
    uint32_t took_us;                       /* the whole picture; each thread was paused for a small part of it */
    int n, more;                            /* threads in it, threads left out */
    nx_fz_thread t[NX_FZ_THREADS];
} nx_fz_pic;

static inline int nx_fz_head(const nx_fz_pic *p, char *buf, size_t n)
{
    const nx_fz_shot *s = &p->shot;
    char more[32] = "";
    if (p->more) snprintf(more, sizeof more, ", %d left out", p->more);
    return snprintf(buf, n, "nx: perf: freeze %s %u of %u at %.1f s: mode %d, stood still: game %u ms, render %u ms, mixer %u ms; load steps %u; "
                    "%d thread(s)%s in %u us", s->load ? "load" : "play", s->no, s->of, p->at / 1000.0, p->mode, (unsigned)s->still[NX_FZ_GAME],
                    (unsigned)s->still[NX_FZ_RENDER], (unsigned)s->still[NX_FZ_MIXER], (unsigned)s->steps, p->n, more, (unsigned)p->took_us);
}

/* an address in the program's code as its offset (+0x..., what addr2line takes), any other as it is */
static inline int nx_fz_addr(uint64_t a, uint64_t lo, uint64_t hi, char *buf, size_t n)
{
    return a >= lo && a < hi ? snprintf(buf, n, "+0x%" PRIx64, a - lo) : snprintf(buf, n, "0x%" PRIx64, a);
}

/* [lo, hi): the program's code */
static inline int nx_fz_line(const nx_fz_thread *t, uint64_t lo, uint64_t hi, char *buf, size_t n)
{
    static const char *const role[] = { "game", "render", "main", "mixer" };
    char pc[24], lr[24];
    nx_fz_addr(t->pc, lo, hi, pc, sizeof pc);
    nx_fz_addr(t->lr, lo, hi, lr, sizeof lr);
    int at = snprintf(buf, n, "nx: perf: freeze thread %s id %" PRIu64 " entry +0x%" PRIx64, t->role >= 0 && t->role < 4 ? role[t->role] : "other",
                      t->tid, t->entry);
    if (at < 0 || (size_t)at >= n) return at;
    if (t->state != NX_FZ_THR_OK) return at + snprintf(buf + at, n - (size_t)at, ": not running");
    at += snprintf(buf + at, n - (size_t)at, ": pc %s lr %s sp 0x%" PRIx64 " fp 0x%" PRIx64 " from", pc, lr, t->sp, t->fp);
    for (int i = 0; i < t->n && (size_t)at < n; i++) {
        char r[24];
        nx_fz_addr(t->ret[i], lo, hi, r, sizeof r);
        at += snprintf(buf + at, n - (size_t)at, " %s", r);
    }
    return at;
}
#endif
