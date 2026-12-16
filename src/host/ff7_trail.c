/* ff7_trail.c - FF7_TRAIL's slots, their text and the trail file (ff7_trail.h). The writer thread is ff7_crash.c's
 * (a watcher: it stops at the teardown's first step, as FF7_WATCHDOG's does). */
#include "ff7_trail.h"
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SLOTS 64
#define DEPTH 8
#define RING 8
#define NOTE 64

enum { FREE = 0, LIVE = 1, ENDED = 2 };

typedef struct {
    _Atomic(const char *) what;
    _Atomic uint32_t arg;
    _Atomic uint64_t at;
} frame_t;

typedef struct {
    _Atomic(const char *) what;
    _Atomic uint32_t arg;
    _Atomic uint64_t at;
    _Atomic int kind;   /* '>' begin, '<' end, '.' mark */
} event_t;

typedef struct {
    _Atomic int state;
    _Atomic(const char *) name;
    _Atomic(const char *) first;   /* the first scope or mark: names an unnamed thread */
    _Atomic uint64_t ended_at, last_at;
    _Atomic uint32_t events;       /* begins and marks */
    _Atomic int depth;             /* may exceed DEPTH: the frames past it are counted, not kept */
    frame_t stack[DEPTH];
    event_t ring[RING];
    _Atomic uint32_t ring_n;
    volatile char note[2][NOTE];   /* the owner writes the one not shown, then flips note_i */
    _Atomic int note_i;
} slot_t;

int g_ff7_trail_on;
static slot_t g_slots[SLOTS];
static slot_t g_none;              /* a thread that found no slot: probes write here, it is never shown */
static _Thread_local slot_t *t_slot;
static pthread_key_t g_key;
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static const volatile uint32_t *g_func;
static const char *const volatile *g_import;
static int g_period;
static _Atomic uint32_t g_seq;
static uint64_t g_t0;   /* when the trail was turned on */

static uint64_t now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

/* The thread's end (its key's destructor): the slot stays, marked ended, until another thread needs it. */
static void slot_ended(void *p) {
    slot_t *s = p;
    if (!s || s == &g_none) return;
    atomic_store_explicit(&s->ended_at, now_us(), memory_order_relaxed);
    atomic_store_explicit(&s->state, ENDED, memory_order_release);
}

static void make_key(void) { pthread_key_create(&g_key, slot_ended); }

static slot_t *claim(slot_t *s, int from) {
    int want = from;
    if (!atomic_compare_exchange_strong(&s->state, &want, LIVE)) return NULL;
    atomic_store_explicit(&s->name, NULL, memory_order_relaxed);
    atomic_store_explicit(&s->first, NULL, memory_order_relaxed);
    atomic_store_explicit(&s->ended_at, 0, memory_order_relaxed);
    atomic_store_explicit(&s->last_at, now_us(), memory_order_relaxed);
    atomic_store_explicit(&s->events, 0, memory_order_relaxed);
    atomic_store_explicit(&s->depth, 0, memory_order_relaxed);
    atomic_store_explicit(&s->ring_n, 0, memory_order_relaxed);
    s->note[0][0] = s->note[1][0] = 0;
    atomic_store_explicit(&s->note_i, 0, memory_order_relaxed);
    return s;
}

/* The calling thread's slot: a free one, else the one that ended longest ago, else g_none. */
static slot_t *slot(void) {
    slot_t *s = t_slot;
    if (s) return s;
    pthread_once(&g_once, make_key);
    for (int i = 0; i < SLOTS && !s; i++) s = claim(&g_slots[i], FREE);
    while (!s) {
        slot_t *old = NULL;
        uint64_t old_at = UINT64_MAX;
        for (int i = 0; i < SLOTS; i++) {
            if (atomic_load(&g_slots[i].state) != ENDED) continue;
            const uint64_t at = atomic_load_explicit(&g_slots[i].ended_at, memory_order_relaxed);
            if (at < old_at) old_at = at, old = &g_slots[i];
        }
        if (!old) { s = &g_none; break; }
        s = claim(old, ENDED);   /* NULL when another thread took it first: look again */
    }
    t_slot = s;
    if (s != &g_none) pthread_setspecific(g_key, s);
    return s;
}

static void event(slot_t *s, int kind, const char *what, uint32_t arg, uint64_t at) {
    const uint32_t n = atomic_load_explicit(&s->ring_n, memory_order_relaxed);
    event_t *e = &s->ring[n % RING];
    atomic_store_explicit(&e->kind, kind, memory_order_relaxed);
    atomic_store_explicit(&e->what, what, memory_order_relaxed);
    atomic_store_explicit(&e->arg, arg, memory_order_relaxed);
    atomic_store_explicit(&e->at, at, memory_order_relaxed);
    atomic_store_explicit(&s->ring_n, n + 1, memory_order_release);
    atomic_store_explicit(&s->last_at, at, memory_order_relaxed);
    if (!atomic_load_explicit(&s->first, memory_order_relaxed) && kind != '<')
        atomic_store_explicit(&s->first, what, memory_order_relaxed);
}

void ff7_trail_name(const char *name) {
    if (!g_ff7_trail_on) return;
    atomic_store_explicit(&slot()->name, name, memory_order_release);
}

void ff7_trail_begin_(const char *what, uint32_t arg) {
    slot_t *s = slot();
    const uint64_t at = now_us();
    const int d = atomic_load_explicit(&s->depth, memory_order_relaxed);
    if (d >= 0 && d < DEPTH) {
        atomic_store_explicit(&s->stack[d].what, what, memory_order_relaxed);
        atomic_store_explicit(&s->stack[d].arg, arg, memory_order_relaxed);
        atomic_store_explicit(&s->stack[d].at, at, memory_order_relaxed);
    }
    atomic_store_explicit(&s->depth, d + 1, memory_order_release);
    atomic_fetch_add_explicit(&s->events, 1, memory_order_relaxed);
    event(s, '>', what, arg, at);
}

void ff7_trail_end_(void) {
    slot_t *s = slot();
    const int d = atomic_load_explicit(&s->depth, memory_order_relaxed);
    if (d <= 0) return;
    const char *what = d <= DEPTH ? atomic_load_explicit(&s->stack[d - 1].what, memory_order_relaxed) : "?";
    const uint32_t arg = d <= DEPTH ? atomic_load_explicit(&s->stack[d - 1].arg, memory_order_relaxed) : 0;
    atomic_store_explicit(&s->depth, d - 1, memory_order_release);
    event(s, '<', what, arg, now_us());
}

void ff7_trail_mark_(const char *what, uint32_t arg) {
    slot_t *s = slot();
    atomic_fetch_add_explicit(&s->events, 1, memory_order_relaxed);
    event(s, '.', what, arg, now_us());
}

void ff7_trail_note_(const char *text) {
    slot_t *s = slot();
    const int i = !atomic_load_explicit(&s->note_i, memory_order_relaxed);
    const size_t len = text ? strlen(text) : 0;
    const size_t from = len > NOTE - 1 ? len - (NOTE - 1) : 0;   /* a path's end (the file) matters most */
    size_t k = 0;
    for (; from + k < len; k++) s->note[i][k] = text[from + k];
    s->note[i][k] = 0;
    atomic_store_explicit(&s->note_i, i, memory_order_release);
}

void ff7_trail_enable(int on, const volatile uint32_t *cur_func, const char *const volatile *cur_import) {
    g_func = cur_func;
    g_import = cur_import;
    g_t0 = now_us();
    g_ff7_trail_on = on;
}

int ff7_debug_mode(void) {
    const char *e = getenv("FF7_DEBUG");
    return e && atoi(e) > 0;
}

int ff7_trail_init(const volatile uint32_t *cur_func, const char *const volatile *cur_import) {
    const char *e = getenv("FF7_TRAIL");
    int v = e ? atoi(e) : ff7_debug_mode();
    g_period = v <= 0 ? 0 : v < 20 ? 200 : v;
    ff7_trail_enable(g_period > 0, cur_func, cur_import);
    return g_period;
}

/* ---- the text */
typedef struct { char *p; size_t n, len; } out_t;

static void put(out_t *o, const char *fmt, ...) {
    if (o->len + 1 >= o->n) return;
    va_list ap;
    va_start(ap, fmt);
    const int w = vsnprintf(o->p + o->len, o->n - o->len, fmt, ap);
    va_end(ap);
    if (w < 0) return;
    o->len += (size_t)w;
    if (o->len >= o->n) o->len = o->n - 1;   /* cut: vsnprintf stopped at the end */
}

static unsigned long long ms_ago(uint64_t now, uint64_t at) { return at && at <= now ? (now - at) / 1000u : 0; }

static void put_what(out_t *o, const char *what, uint32_t arg) {
    if (arg) put(o, "%s(%x)", what ? what : "?", arg);
    else put(o, "%s", what ? what : "?");
}

static void put_slot(out_t *o, int idx, slot_t *s, uint64_t now) {
    const int state = atomic_load_explicit(&s->state, memory_order_acquire);
    const char *name = atomic_load_explicit(&s->name, memory_order_acquire);
    const char *first = atomic_load_explicit(&s->first, memory_order_relaxed);
    put(o, "[%2d] ", idx);
    if (name) put(o, "%s", name);
    else if (first) put(o, "first:%s", first);
    else put(o, "thread");
    if (state == LIVE) put(o, " live");
    else put(o, " ended %llu ms ago", ms_ago(now, atomic_load_explicit(&s->ended_at, memory_order_relaxed)));
    put(o, " ev %u idle %llu ms; in: ", atomic_load_explicit(&s->events, memory_order_relaxed),
        ms_ago(now, atomic_load_explicit(&s->last_at, memory_order_relaxed)));
    const int depth = atomic_load_explicit(&s->depth, memory_order_acquire);
    if (depth <= 0) put(o, "-");
    for (int d = 0; d < depth && d < DEPTH; d++) {
        if (d) put(o, " > ");
        put_what(o, atomic_load_explicit(&s->stack[d].what, memory_order_relaxed),
                 atomic_load_explicit(&s->stack[d].arg, memory_order_relaxed));
        put(o, " %llu ms", ms_ago(now, atomic_load_explicit(&s->stack[d].at, memory_order_relaxed)));
    }
    if (depth > DEPTH) put(o, " (+%d deeper)", depth - DEPTH);
    char note[NOTE];
    const int ni = atomic_load_explicit(&s->note_i, memory_order_acquire);
    for (int k = 0; k < NOTE; k++) note[k] = s->note[ni][k];
    note[NOTE - 1] = 0;
    if (note[0]) put(o, "; last note \"%s%s\"", strlen(note) == NOTE - 1 ? "..." : "", note);
    const uint32_t n = atomic_load_explicit(&s->ring_n, memory_order_acquire);
    put(o, "; last: ");
    if (!n) put(o, "-");
    for (uint32_t k = 0; k < RING && k < n; k++) {
        event_t *e = &s->ring[(n - 1 - k) % RING];
        if (k) put(o, ", ");
        put(o, "%c", (char)atomic_load_explicit(&e->kind, memory_order_relaxed));
        put_what(o, atomic_load_explicit(&e->what, memory_order_relaxed),
                 atomic_load_explicit(&e->arg, memory_order_relaxed));
        put(o, " -%llu ms", ms_ago(now, atomic_load_explicit(&e->at, memory_order_relaxed)));
    }
    put(o, "\n");
}

size_t ff7_trail_format(char *buf, size_t n) {
    if (!buf || !n) return 0;
    out_t o = { buf, n, 0 };
    buf[0] = 0;
    const uint64_t now = now_us();
    const char *imp = g_import ? *g_import : NULL;
    const uint64_t up = now - g_t0;
    put(&o, "trail #%u at %llu.%03llu s since the start, clock %lld (every %d ms); game: func %08X import %s\n",
        atomic_fetch_add(&g_seq, 1) + 1, (unsigned long long)(up / 1000000u), (unsigned long long)(up / 1000u % 1000u),
        (long long)time(NULL), g_period, g_func ? (unsigned)*g_func : 0u, imp ? imp : "-");
    for (int pass = 0; pass < 2; pass++)   /* live slots first, then the ended ones */
        for (int i = 0; i < SLOTS; i++) {
            const int st = atomic_load_explicit(&g_slots[i].state, memory_order_acquire);
            if (st == (pass ? ENDED : LIVE)) put_slot(&o, i, &g_slots[i], now);
        }
    return o.len;
}

/* ---- the file */
const char *ff7_trail_path(void) {
#ifdef __SWITCH__
    return "sdmc:/ff7-recomp-nx/logs/trail.txt";
#else
    const char *p = getenv("FF7_TRAIL_PATH");
    return p && p[0] ? p : "trail.txt";
#endif
}

static FILE *g_file;
static char g_open_path[512];

void ff7_trail_finish(void) {
    if (g_file) fclose(g_file);
    g_file = NULL;
    remove(ff7_trail_path());
    g_open_path[0] = 0;
}

int ff7_trail_write(void) {
    static char text[64 * 1024];
    static size_t prev_len;
    FILE *f = g_file;
    char *const open_path = g_open_path;
    const char *path = ff7_trail_path();
    if (f && strcmp(path, open_path) != 0) {
        fclose(f);
        f = g_file = NULL;
    }
    if (!f) {
        f = g_file = fopen(path, "w+b");   /* a new run's file: the last one was kept at this start, before the game ran */
        if (!f) return -1;
        snprintf(open_path, sizeof g_open_path, "%s", path);
        prev_len = 0;
    }
    const size_t len = ff7_trail_format(text, sizeof text);
    if (fseek(f, 0, SEEK_SET) != 0 || fwrite(text, 1, len, f) != len) return -1;
    /* a shorter text than the last: blank the rest (no truncate per write), so no old line shows */
    for (size_t k = len; k < prev_len; k++) fputc(k + 1 == prev_len ? '\n' : ' ', f);
    if (len > prev_len) prev_len = len;
    return fflush(f) == 0 ? 0 : -1;
}
