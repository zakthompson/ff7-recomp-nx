/* nx_freeze.c - see nx_freeze.h.
 *
 * The rule that matters most: a thread that was paused is resumed, on every path, and none is paused once a way out has begun.
 *   - Between a pause and its resume there are only svcGetThreadContext3, reads of the paused thread's stack and writes to static
 *     memory: no malloc, no printf, no lock, no log line, no call into libnx or newlib beyond the bare svc. The paused thread may hold
 *     any lock there is.
 *   - What needs a lock (the thread registry's copy) comes before the first pause, the text later, on the main thread.
 *   - g_paused names the thread while it is paused. A resume that fails is made again until it is done or the thread is gone, and no
 *     other thread is paused after it: any call that fails turns the watcher off.
 *   - nx_freeze_stop sets g_stop, which is looked at right before each pause, and waits for the thread's end.
 *   - A fault in the watcher itself (a stack read) lands in the exception handler on this thread, whose nx_freeze_stop resumes g_paused.
 * The two svcs are asked for first (envIsSyscallHinted): one that the loader does not permit would end the process, not fail. */
#include "nx_freeze.h"
#include "nx_cardtime.h"
#include "nx_freeze_rules.h"
#include "nx_log.h"
#include "nx_perf_sys.h"
#include "nx_thread_reg.h"
#include "ff7_knob.h"
#include "ff7_perf.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <switch.h>

#define PRIO       0x2B              /* the mixer's: above the game and the main thread, so a busy core does not hide a stop */
#define CORE       0                 /* the main thread's, which mostly sleeps */
#define STACK      (32u * 1024)
#define JOIN_MS    2000
#define NS_PER_MS  1000000ull
#define RING       8                 /* pictures that wait for the main thread */
#define SVC_SET_THREAD_ACTIVITY 0x32
#define SVC_GET_THREAD_CONTEXT3 0x33
#define NOT_NOW    MAKERESULT(Module_Kernel, KernelError_InvalidState)   /* the thread has not started, or is ending; or is not paused */
#define NO_THREAD  MAKERESULT(Module_Kernel, KernelError_InvalidHandle)

_Static_assert((int)NX_FZ_GAME == (int)FF7R_BEAT_GAME && (int)NX_FZ_RENDER == (int)FF7R_BEAT_RENDER && (int)NX_FZ_MIXER == (int)FF7R_BEAT_MIXER &&
               (int)NX_FZ_COUNTERS == (int)FF7R_BEAT_N, "the counters are ff7_perf.h's");

static Thread g_thread;              /* closed by the exit itself (nx_exit.c), as every thread that has ended: closing frees memory, and
                                      * nx_freeze_stop may come from a thread that crashed inside malloc */
static atomic_int g_runs;            /* the thread was started and is not known to have ended */
static atomic_uint g_self;           /* its handle */
static atomic_int g_stop;
static Mutex g_stop_lock;            /* nx_freeze_stop's */
static int g_on;                     /* main thread: nx_freeze_setup started it */
static uint64_t g_t0;
static uint64_t g_text_lo, g_text_hi;   /* the program's code */
static uint64_t g_main_tid, g_main_lo, g_main_hi;   /* the main thread, which the registry does not have, and its stack */

/* the watcher's */
static nx_fz g_fz;
static nx_thread_rec g_rec[NX_THREAD_REG_MAX];
static ThreadContext g_ctx;
static atomic_uint g_paused;         /* the handle of the thread that is paused, 0 none */

/* to the main thread */
static nx_fz_pic g_pic[RING];
static atomic_uint g_head, g_tail;   /* pictures taken (the watcher writes it), written out (the main thread) */
static atomic_uint g_lost;           /* no room in the ring */
static atomic_uint g_stood_n, g_stood_ms;   /* the whole program stood still: times, the longest */
static _Atomic(const char *) g_failed;      /* the call that failed: the watcher is off */
static atomic_uint g_failed_rc;

static uint64_t ms_now(void) { return armTicksToNs(armGetSystemTick() - g_t0) / NS_PER_MS; }

/* the watcher is off from here on; the first failure is the one that is said. Memory only: a thread may still be paused */
static void fail(const char *what, Result rc)
{
    if (atomic_load(&g_failed)) return;
    atomic_store(&g_failed_rc, (unsigned)rc);
    atomic_store(&g_failed, what);
}

/* h runs again when this returns; or it is no thread any more, or (limit tries, 0: no limit) it did not work. 1: at the first try */
static int resume(uint32_t h, int limit)
{
    for (int n = 1;; n++) {
        const Result rc = svcSetThreadActivity(h, ThreadActivity_Runnable);
        if (R_SUCCEEDED(rc) || rc == NOT_NOW) return n == 1;
        fail("svcSetThreadActivity (resume)", rc);   /* now, not once it works: it may never */
        u64 id;
        if (R_FAILED(svcGetThreadId(&id, h)) || n == limit) return 0;
        svcSleepThread((n < 100 ? 1 : 10) * NS_PER_MS);
    }
}

enum { SHOT, SKIPPED, FAILED };

/* One thread into *t: handle h, whose id is tid and whose stack is [lo, hi). */
static int shoot(uint32_t h, uint64_t tid, uint64_t lo, uint64_t hi, nx_fz_thread *t)
{
    u64 id = 0;
    if (R_FAILED(svcGetThreadId(&id, h)) || id != tid) return SKIPPED;   /* closed since the copy; the handle may name another */
    if (R_SUCCEEDED(svcWaitSynchronizationSingle(h, 0))) return SKIPPED;   /* it has ended */
    t->tid = tid;
    t->pc = t->lr = t->sp = t->fp = 0;
    t->n = 0;
    t->state = NX_FZ_THR_NOT_RUNNING;
    memset(&g_ctx, 0, sizeof g_ctx);
    atomic_store(&g_paused, h);
    if (atomic_load(&g_stop)) {
        atomic_store(&g_paused, 0);
        return FAILED;
    }
    const Result prc = svcSetThreadActivity(h, ThreadActivity_Paused);
    if (R_FAILED(prc)) {
        atomic_store(&g_paused, 0);
        if (prc == NOT_NOW) return SHOT;
        if (prc == NO_THREAD) return SKIPPED;   /* closed since the look above */
        fail("svcSetThreadActivity", prc);
        return FAILED;
    }
    /* paused */
    const Result crc = svcGetThreadContext3(&g_ctx, h);
    if (R_SUCCEEDED(crc)) t->n = (uint8_t)nx_fz_walk(g_ctx.fp, g_ctx.sp, lo, hi, t->ret, NX_FZ_CALLERS);
    const int at_once = resume(h, 0);
    /* not any more */
    atomic_store(&g_paused, 0);
    if (R_FAILED(crc)) fail("svcGetThreadContext3", crc);
    if (R_FAILED(crc) || !at_once) return FAILED;
    t->pc = g_ctx.pc.x;
    t->lr = g_ctx.lr;
    t->sp = g_ctx.sp;
    t->fp = g_ctx.fp;
    t->state = NX_FZ_THR_OK;
    return SHOT;
}

/* all threads but this one, one after the other */
static void picture(const nx_fz_shot *s, int mode)
{
    const unsigned head = atomic_load(&g_head);
    if (head - atomic_load(&g_tail) >= RING) {
        atomic_fetch_add(&g_lost, 1);
        return;
    }
    nx_fz_pic *p = &g_pic[head % RING];
    p->shot = *s;
    p->at = ms_now();
    p->mode = mode;
    p->n = p->more = 0;
    int overflow = 0;
    const int n = nx_exit_threads(g_rec, NX_THREAD_REG_MAX, &overflow);   /* the registry's lock: before the first pause */
    const uint64_t t0 = armGetSystemTick();
    const uint32_t self = atomic_load(&g_self);
    for (int i = -1; i < n; i++) {   /* -1: the main thread */
        const nx_thread_rec *r = i < 0 ? NULL : &g_rec[i];
        const uint32_t h = r ? r->handle : envGetMainThreadHandle();
        if (h == self) continue;
        if (p->n == NX_FZ_THREADS) { p->more++; continue; }
        nx_fz_thread *t = &p->t[p->n];
        t->entry = r ? r->entry : 0;
        t->role = r ? (int8_t)nx_perf_sys_role(h) : FF7R_PERF_THR_MAIN;
        const int got = r ? shoot(h, r->tid, r->stack_mirror, r->stack_mirror + r->stack_sz, t) : shoot(h, g_main_tid, g_main_lo, g_main_hi, t);
        if (got == FAILED) break;
        p->n += got == SHOT;
    }
    p->took_us = (uint32_t)(armTicksToNs(armGetSystemTick() - t0) / 1000);
    if (p->n) atomic_store(&g_head, head + 1);   /* the picture before the count */
}

static void watch(void *arg)
{
    (void)arg;
    while (!atomic_load(&g_stop) && !atomic_load(&g_failed)) {
        svcSleepThread(NX_FZ_WAKE_MS * NS_PER_MS);
        if (!__atomic_load_n(&g_ff7_perf_on, __ATOMIC_ACQUIRE)) continue;   /* before the first drawn frame */
        uint32_t beat[NX_FZ_COUNTERS], steps;
        int mode;
        ff7r_perf_beats(beat, &steps, &mode);
        nx_fz_shot s;
        switch (nx_fz_look(&g_fz, ms_now(), beat, steps, appletGetFocusState() != AppletFocusState_InFocus, &s)) {
        case NX_FZ_SHOOT:
            picture(&s, mode);
            break;
        case NX_FZ_STOOD:
            atomic_fetch_add(&g_stood_n, 1);
            if (s.still[0] > atomic_load(&g_stood_ms)) atomic_store(&g_stood_ms, s.still[0]);
            break;
        default:
            break;
        }
    }
}

/* the mapping that at is in */
static int mapping(const void *at, uint64_t *lo, uint64_t *hi)
{
    MemoryInfo mi;
    u32 pi;
    if (R_FAILED(svcQueryMemory(&mi, &pi, (u64)(uintptr_t)at))) return 0;
    *lo = mi.addr;
    *hi = mi.addr + mi.size;
    return 1;
}

void nx_freeze_setup(void)
{
    if (!ff7r_perf_requested()) return;
    const char *e = getenv("FF7_FRAME_LOG");
    if (e && !strcmp(e, "0")) {
        nx_logf("nx: perf: freeze watcher: off: FF7_FRAME_LOG=0 turns FF7_PERF off");
        return;
    }
    nx_cardtime_start();
    g_on = 1;   /* the card's calls are written with each window, whatever becomes of the watcher */
    e = getenv("FF7_FREEZE_WATCH");
    int bad = 0;
    const int knob = ff7_knob(e, FF7_KNOB_ON, &bad);
    if (knob == FF7_KNOB_OFF) {
        nx_logf("nx: perf: freeze watcher: off (FF7_FREEZE_WATCH=0): no thread, no pictures; the card's calls are timed all the same");
        return;
    }
    char how[96];
    if (bad || knob == FF7_KNOB_ALT) snprintf(how, sizeof how, "FF7_FREEZE_WATCH=%.24s is not understood, 0 or 1: the default", e);
    else snprintf(how, sizeof how, "FF7_FREEZE_WATCH%s", e && *e ? "=1" : " unset: the default");
    if (!envIsSyscallHinted(SVC_SET_THREAD_ACTIVITY) || !envIsSyscallHinted(SVC_GET_THREAD_CONTEXT3)) {
        nx_logf("nx: perf: freeze watcher: off: this loader does not permit svcSetThreadActivity and svcGetThreadContext3");
        return;
    }
    u64 tid = 0;
    if (!mapping((const void *)nx_freeze_setup, &g_text_lo, &g_text_hi) || !mapping(__builtin_frame_address(0), &g_main_lo, &g_main_hi) ||
        R_FAILED(svcGetThreadId(&tid, envGetMainThreadHandle()))) {
        nx_logf("nx: perf: freeze watcher: off: the program's code or the main thread was not found");
        return;
    }
    g_main_tid = tid;
    g_t0 = armGetSystemTick();
    Result rc = threadCreate(&g_thread, watch, NULL, NULL, STACK, PRIO, CORE);
    if (R_SUCCEEDED(rc)) {
        atomic_store(&g_self, g_thread.handle);
        rc = threadStart(&g_thread);
        if (R_SUCCEEDED(rc)) atomic_store(&g_runs, 1);
        else threadClose(&g_thread);
    }
    if (R_FAILED(rc)) {
        nx_logf("nx: perf: freeze watcher: off: its thread could not be made (rc 0x%x)", (unsigned)rc);
        return;
    }
    nx_logf("nx: perf: freeze watcher: on (%s): a picture of every thread when the game, the renderer or the mixer stands still for %d ms, and at "
            "%d ms; at most %d a run, and %d of loads; tools/nx/freeze_names.py names the addresses", how, NX_FZ_FIRST_MS, NX_FZ_AGAIN_MS, NX_FZ_MAX_PLAY,
            NX_FZ_MAX_LOAD);
}

void nx_freeze_stop(const char *why)
{
    nx_cardtime_stop();
    if (!atomic_load(&g_runs)) return;
    atomic_store(&g_stop, 1);
    if (threadGetCurHandle() == atomic_load(&g_self)) {   /* a fault in the watcher: nobody else resumes what it had paused */
        const uint32_t h = atomic_exchange(&g_paused, 0);
        if (h) resume(h, 100);
        return;
    }
    int locked = 0;   /* bounded: a dying thread may come here while another one waits below */
    for (int i = 0; i < 2 * JOIN_MS / 10 && !(locked = mutexTryLock(&g_stop_lock)); i++) svcSleepThread(10 * NS_PER_MS);
    if (!locked) {
        nx_logf("nx: perf: freeze watcher: another way out has waited %d ms for its thread (%s): not waited for any longer", 2 * JOIN_MS, why);
        return;
    }
    if (atomic_load(&g_runs)) {
        const Result rc = svcWaitSynchronizationSingle(g_thread.handle, JOIN_MS * NS_PER_MS);
        if (R_SUCCEEDED(rc)) {
            atomic_store(&g_runs, 0);
            char over[96] = "";
            if (g_fz.over_play || g_fz.over_load)
                snprintf(over, sizeof over, "; not taken, the run's number used up: %u of play, %u of loads", g_fz.over_play, g_fz.over_load);
            nx_logf("nx: perf: freeze watcher: ended (%s): %u picture(s) taken, %u of play, %u of loads%s", why, atomic_load(&g_head), g_fz.play,
                    g_fz.load, over);
        } else {
            nx_logf("nx: perf: freeze watcher: did not end within %d ms (%s; wait 0x%x)", JOIN_MS, why, (unsigned)rc);
        }
    }
    mutexUnlock(&g_stop_lock);
}

/* ---- the main thread ---- */

static void write_failure(void)
{
    static int said;
    const char *what = atomic_load(&g_failed);
    if (what && !said) {
        said = 1;
        nx_logf("nx: perf: freeze watcher: off for the rest of this run: %s failed (rc 0x%x)", what, atomic_load(&g_failed_rc));
    }
}

/* a picture as one write: outside play each write is a sync of its own */
static void write_pictures(void)
{
    static char text[(NX_FZ_THREADS + 1) * 512];
    unsigned tail = atomic_load(&g_tail);
    for (; tail != atomic_load(&g_head); atomic_store(&g_tail, ++tail)) {
        const nx_fz_pic *p = &g_pic[tail % RING];
        nx_fz_head(p, text, sizeof text);
        size_t at = strlen(text);
        for (int i = 0; i < p->n && at + 2 < sizeof text; i++) {
            text[at++] = '\n';
            nx_fz_line(&p->t[i], g_text_lo, g_text_hi, text + at, sizeof text - at);
            at += strlen(text + at);
        }
        nx_log_lines(text, at, NULL, 0, 1);
    }
    const unsigned lost = atomic_exchange(&g_lost, 0);
    if (lost) nx_logf("nx: perf: freeze: %u picture(s) not taken: %d waited to be written", lost, RING);
}

void nx_freeze_pump(int window)
{
    if (!g_on) return;
    write_failure();
    const unsigned tail = atomic_load(&g_tail);
    if (tail != atomic_load(&g_head) && (window || ms_now() - g_pic[tail % RING].at >= 5000)) write_pictures();
    if (!window) return;
    const unsigned n = atomic_exchange(&g_stood_n, 0), ms = atomic_exchange(&g_stood_ms, 0);
    if (n) nx_logf("nx: perf: freeze: the whole program stood still %u time(s), %u ms the longest: held from outside, no picture", n, ms);
    char text[1500];
    if (nx_cardtime_text(text, sizeof text) > 0) nx_log_lines(text, strlen(text), NULL, 0, 1);
}
