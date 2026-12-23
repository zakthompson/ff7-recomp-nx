/* src/nx/nx_freeze.c on the host (tests/nx/freeze_host for libnx): the watcher's thread is a real one, against a made-up kernel with a
 * few threads, whose time goes on by the watcher's own sleeps. The kernel ends the test when a thread is paused that must not be
 * (the watcher itself, any after nx_freeze_stop returned), or when the watcher does anything but read while one is paused.
 *   test_nx_freeze                 pictures, their lines, the stop from another thread at any moment
 *   test_nx_freeze off             without FF7_PERF, with FF7_FRAME_LOG=0 or FF7_FREEZE_WATCH=0, or without the permission: no thread, one line
 *   test_nx_freeze pause|context   that call refused: one line, the watcher off, nothing left paused
 *   test_nx_freeze resume|never    the resume refused for a while: asked again until it works, then the watcher is off; for ever: the exit still
 *                                  goes on
 *   test_nx_freeze closed          a thread closed right before its pause: left out, and the watcher stays on
 *   test_nx_freeze budget          more stops than pictures: the last line says how many had none
 *   test_nx_freeze stuck           a second way out while the first still waits: it says so and goes on
 *   test_nx_freeze fault           a fault in the watcher while a thread is paused: its own stop resumes that thread */
#include "nx_freeze.h"
#include "nx_cardtime.h"
#include "nx_freeze_rules.h"
#include "nx_perf_sys.h"
#include "nx_thread_reg.h"
#include "ff7_perf.h"
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <switch.h>
#include <unistd.h>

static int g_checks;
#define CHECK(c) do { g_checks++; if (!(c)) { printf("FAIL %s:%d: %s\n%s", __FILE__, __LINE__, #c, g_log); return 1; } } while (0)
#define DIE(...) do { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); fflush(stdout); _exit(1); } while (0)

/* ---- the kernel ---- */
#define MAIN 1u
#define WATCHER 99u
#define REFUSED 0xD401u
typedef struct { uint32_t handle; uint64_t tid; int ended, unstarted, closing; atomic_int paused; int pauses; uint64_t stack[64]; uint64_t fp, sp; } thr;
static thr g_t[5] = { { .handle = MAIN, .tid = 80 }, { .handle = 11, .tid = 91 }, { .handle = 12, .tid = 92 }, { .handle = 13, .tid = 93 }, { .handle = 14, .tid = 94 } };
static _Atomic uint64_t g_ticks = 1000;   /* 19.2 MHz */
static atomic_int g_npaused, g_ended, g_made, g_after_stop, g_svc_n, g_resume_left, g_focus = AppletFocusState_InFocus;
static int g_refuse_pause, g_refuse_context, g_no_hint, g_fault;
static atomic_uint g_beat[3], g_steps;
static _Atomic uint64_t g_limit = 1000, g_to;   /* how far the clock may go; the end of the watcher's sleep, */
static atomic_int g_waits, g_free;   /* ... which waits for the limit; no limit any more */
static atomic_int g_hold;            /* bit per counter */
static __thread uint32_t t_handle;
static pthread_t g_th;
static ThreadFunc g_entry;
static char g_log[65536];
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;
int g_ff7_perf_on;

static thr *of(uint32_t h) { for (int i = 0; i < 5; i++) if (g_t[i].handle == h) return &g_t[i]; return NULL; }
static void calm(const char *what) { if (t_handle == WATCHER && atomic_load(&g_npaused)) DIE("%s while a thread is paused", what); }

void nx_logf(const char *fmt, ...)
{
    if (t_handle == WATCHER) DIE("the watcher logged");
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    const int r = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (r >= (int)sizeof b) DIE("a line was cut");
    pthread_mutex_lock(&g_log_lock);
    strncat(g_log, b, sizeof g_log - strlen(g_log) - 2);
    strcat(g_log, "\n");
    pthread_mutex_unlock(&g_log_lock);
}
void nx_log_lines(const char *a, size_t na, const char *b, size_t nb, int sync)
{
    (void)b; (void)nb;
    if (t_handle == WATCHER || !sync) DIE("lines by the watcher, or left unsynced");
    pthread_mutex_lock(&g_log_lock);
    if (strlen(g_log) + na + 2 < sizeof g_log) { strncat(g_log, a, na); strcat(g_log, "\n"); }
    pthread_mutex_unlock(&g_log_lock);
}
void nx_cardtime_start(void) { nx_logf("card on"); }
void nx_cardtime_stop(void) {}
int nx_cardtime_text(char *buf, size_t n) { return snprintf(buf, n, "nx: perf: card: game 1 calls"); }
int ff7r_perf_requested(void) { const char *e = getenv("FF7_PERF"); return e && e[0] == '1'; }
void ff7r_perf_beats(uint32_t beat[FF7R_BEAT_N], uint32_t *steps, int *mode)
{
    calm("the counters were read");
    for (int i = 0; i < 3; i++) {
        if (!(atomic_load(&g_hold) >> i & 1)) atomic_fetch_add(&g_beat[i], 1);
        beat[i] = atomic_load(&g_beat[i]);
    }
    *steps = atomic_load(&g_steps);
    *mode = 7;
}
int nx_perf_sys_role(uint32_t h) { return h == 11 ? 0 : h == 12 ? 1 : h == MAIN ? 2 : h == 13 ? 3 : -1; }
int nx_exit_threads(nx_thread_rec *out, int max, int *overflow)
{
    calm("the registry was read");
    (void)max;
    int n = 0;
    for (int i = 1; i < 5; i++) {
        memset(&out[n], 0, sizeof out[n]);
        out[n].handle = g_t[i].handle;
        out[n].tid = g_t[i].tid;
        out[n].entry = 0x1000u * (unsigned)i;
        out[n].stack_mirror = (uint64_t)(uintptr_t)g_t[i].stack;
        out[n++].stack_sz = sizeof g_t[i].stack;
    }
    memset(&out[n], 0, sizeof out[n]);
    out[n].handle = WATCHER;
    out[n++].tid = 199;
    out[n].handle = 77;   /* closed since: the handle names nothing */
    out[n++].tid = 177;
    *overflow = 0;
    return n;
}
Result svcGetThreadId(u64 *id, Handle h)
{
    const thr *t = of(h);
    if (h == WATCHER) { *id = 199; return 0; }
    if (!t) return MAKERESULT(Module_Kernel, KernelError_InvalidHandle);
    *id = t->tid;
    return 0;
}
Result svcSetThreadActivity(Handle h, ThreadActivity a)
{
    thr *t = of(h);
    atomic_fetch_add(&g_svc_n, 1);
    if (h == t_handle || h == WATCHER) DIE("the watcher paused itself");
    if (!t) return MAKERESULT(Module_Kernel, KernelError_InvalidHandle);
    if (a == ThreadActivity_Paused) {
        if (g_refuse_pause) return REFUSED;
        if (t->closing) return MAKERESULT(Module_Kernel, KernelError_InvalidHandle);
        if (t->unstarted) return MAKERESULT(Module_Kernel, KernelError_InvalidState);
        if (atomic_load(&g_after_stop)) DIE("thread %u paused after the stop", h);
        if (atomic_exchange(&t->paused, 1)) DIE("thread %u paused twice", h);
        if (atomic_fetch_add(&g_npaused, 1)) DIE("two threads paused at once");
        t->pauses++;
        return 0;
    }
    if (atomic_load(&g_resume_left)) { atomic_fetch_sub(&g_resume_left, 1); return REFUSED; }
    if (!atomic_exchange(&t->paused, 0)) return MAKERESULT(Module_Kernel, KernelError_InvalidState);
    atomic_fetch_sub(&g_npaused, 1);
    return 0;
}
Result svcGetThreadContext3(ThreadContext *c, Handle h)
{
    const thr *t = of(h);
    if (!atomic_load(&t->paused)) DIE("the registers of a thread that is not paused");
    if (g_fault) {   /* the exception handler, on the watcher's thread */
        nx_freeze_stop("a crash");
        if (atomic_load(&g_npaused)) DIE("the fault left a thread paused");
        atomic_store(&g_ended, 1);
        pthread_exit(NULL);
    }
    if (g_refuse_context) return REFUSED;
    c->pc.x = 0x500000 + 0x10;
    c->lr = 0x500000 + 0x20;
    c->sp = t->sp;
    c->fp = t->fp;
    return 0;
}
Result svcWaitSynchronizationSingle(Handle h, u64 ns)
{
    if (h == WATCHER) {
        atomic_store(&g_free, 1);
        for (u64 i = 0; !atomic_load(&g_ended); i++) {   /* the watcher's end: 2 s are 200 ms here */
            if (i * 1000 * 10 >= ns / 1000) return MAKERESULT(Module_Kernel, KernelError_TimedOut);
            usleep(1000);
        }
        return 0;
    }
    if (ns) DIE("a wait on thread %u", h);
    return of(h) && of(h)->ended ? 0 : MAKERESULT(Module_Kernel, KernelError_TimedOut);
}
Result svcQueryMemory(MemoryInfo *mi, u32 *pi, u64 at)
{
    (void)pi;
    calm("svcQueryMemory");
    if (at == (u64)(uintptr_t)nx_freeze_setup) { mi->addr = 0x500000; mi->size = 0x1000; }
    else { mi->addr = (u64)(uintptr_t)g_t[0].stack; mi->size = sizeof g_t[0].stack; }
    return 0;
}
/* The watcher's sleeps are the clock. The test says how far it may go (pass), so nothing depends on how fast this computer is; whoever
 * waits for the watcher's end lets it run free. */
void svcSleepThread(int64_t ns)
{
    if (t_handle != WATCHER) { usleep(1000); return; }
    const uint64_t to = atomic_load(&g_ticks) + (uint64_t)ns * 12 / 625;
    atomic_store(&g_to, to);
    while (to > atomic_load(&g_limit) && !atomic_load(&g_free)) { atomic_store(&g_waits, 1); usleep(50); }
    atomic_store(&g_waits, 0);
    atomic_store(&g_ticks, to);
    if (atomic_load(&g_free)) usleep(20);
}
static atomic_int g_lock_stuck;
int mutexTryLock(Mutex *m) { calm("a lock"); return !atomic_load(&g_lock_stuck) && !atomic_exchange(m, 1); }
void mutexUnlock(Mutex *m) { atomic_store(m, 0); }
AppletFocusState appletGetFocusState(void) { return (AppletFocusState)atomic_load(&g_focus); }
u64 armGetSystemTick(void) { return atomic_load(&g_ticks); }
Handle threadGetCurHandle(void) { return t_handle; }
Handle envGetMainThreadHandle(void) { return MAIN; }
int envIsSyscallHinted(unsigned svc) { if (svc != 0x32 && svc != 0x33) DIE("svc 0x%x", svc); return !g_no_hint; }
static void *run_entry(void *arg)
{
    t_handle = WATCHER;
    g_entry(arg);
    atomic_store(&g_ended, 1);
    return NULL;
}
Result threadCreate(Thread *t, ThreadFunc entry, void *arg, void *mem, size_t sz, int prio, int cpu)
{
    (void)arg; (void)mem;
    if (sz != 32 * 1024 || prio != 0x2B || cpu != 0) DIE("the thread");
    t->handle = WATCHER;
    g_entry = entry;
    atomic_fetch_add(&g_made, 1);
    return 0;
}
Result threadStart(Thread *t) { (void)t; return pthread_create(&g_th, NULL, run_entry, NULL) ? 1 : 0; }
Result threadClose(Thread *t) { (void)t; DIE("closed here: the exit does that, on a heap that is whole"); }

/* ---- the test ---- */
static int said(const char *what)
{
    pthread_mutex_lock(&g_log_lock);
    int n = 0;
    for (const char *p = g_log; (p = strstr(p, what)); p++) n++;
    pthread_mutex_unlock(&g_log_lock);
    return n;
}
static void pass(uint64_t dt)   /* dt ms go by; back when the watcher has nothing left to do in them */
{
    atomic_fetch_add(&g_limit, dt * 19200);
    while (!(atomic_load(&g_waits) && atomic_load(&g_to) > atomic_load(&g_limit)) && !atomic_load(&g_ended)) usleep(50);
}
static void stop(const char *why)
{
    nx_freeze_stop(why);
    atomic_store(&g_after_stop, 1);
}
static void *stop_thread(void *arg) { (void)arg; t_handle = 11; stop("teardown"); return NULL; }

int main(int argc, char **argv)
{
    const char *how = argc > 1 ? argv[1] : "";

    t_handle = MAIN;
    for (int i = 0; i < 5; i++) {
        thr *t = &g_t[i];
        const uint64_t base = (uint64_t)(uintptr_t)t->stack;
        t->sp = base + 16;
        t->fp = base + 32;
        t->stack[4] = base + 80; t->stack[5] = 0x500000u + 0x100u * (unsigned)(i + 1);
        t->stack[10] = base + 80; t->stack[11] = 0x500004;   /* a loop: the walk ends here */
    }
    if (!strcmp(how, "off")) {
        nx_freeze_setup();
        nx_freeze_pump(1);
        nx_freeze_stop("x");
        CHECK(!g_made && !g_log[0]);
        setenv("FF7_PERF", "1", 1);
        setenv("FF7_FRAME_LOG", "0", 1);
        nx_freeze_setup();
        CHECK(!g_made && said("\n") == 1 && said("freeze watcher: off: FF7_FRAME_LOG=0") == 1);
        unsetenv("FF7_FRAME_LOG");
        setenv("FF7_FREEZE_WATCH", "0", 1);
        nx_freeze_setup();
        nx_freeze_pump(1);
        nx_freeze_stop("x");
        CHECK(!g_made && said("freeze watcher: ") == 2 && said("nx: perf: freeze watcher: off (FF7_FREEZE_WATCH=0)") == 1);
        CHECK(said("card on") == 1 && said("nx: perf: card: game 1 calls") == 1);   /* the card's calls are timed all the same */
        unsetenv("FF7_FREEZE_WATCH");
        g_log[0] = 0;
        g_no_hint = 1;
        nx_freeze_setup();
        CHECK(!g_made && said("card on") == 1 && said("freeze watcher: off: this loader does not permit") == 1);
        nx_freeze_pump(1);
        CHECK(said("nx: perf: card: game 1 calls") == 1 && !atomic_load(&g_svc_n));
        printf("test_nx_freeze off: ok\n");
        return 0;
    }
    setenv("FF7_PERF", "1", 1);
    if (!strcmp(how, "pause")) g_refuse_pause = 1;
    if (!strcmp(how, "context")) g_refuse_context = 1;
    if (!strcmp(how, "resume")) atomic_store(&g_resume_left, 150);
    if (!strcmp(how, "never")) atomic_store(&g_resume_left, 1 << 30);
    if (!strcmp(how, "fault")) g_fault = 1;
    if (!strcmp(how, "closed")) g_t[2].closing = 1;
    if (!strcmp(how, "pause")) setenv("FF7_FREEZE_WATCH", "1", 1);
    if (!strcmp(how, "context")) setenv("FF7_FREEZE_WATCH", "alt", 1);
    nx_freeze_setup();
    CHECK(g_made == 1 && said("freeze watcher: ") == 1);
    CHECK(said(!strcmp(how, "pause") ? "nx: perf: freeze watcher: on (FF7_FREEZE_WATCH=1): " :
               !strcmp(how, "context") ? "nx: perf: freeze watcher: on (FF7_FREEZE_WATCH=alt is not understood, 0 or 1: the default): " :
               "nx: perf: freeze watcher: on (FF7_FREEZE_WATCH unset: the default): ") == 1);
    atomic_store(&g_hold, 7);
    pass(3000);
    CHECK(!atomic_load(&g_svc_n));   /* before the first drawn frame nothing is looked at */
    atomic_store(&g_hold, 0);
    __atomic_store_n(&g_ff7_perf_on, 1, __ATOMIC_RELEASE);
    pass(1000);
    CHECK(!atomic_load(&g_svc_n));
    atomic_store(&g_hold, 1);
    if (how[0]) {
        pass(how[0] == 'r' || how[0] == 'n' ? 1200 : 400);
        nx_freeze_pump(1);
        const int n = atomic_load(&g_svc_n);
        if (!strcmp(how, "fault")) {
            CHECK(!atomic_load(&g_npaused));
            stop("a crash");
        } else if (!strcmp(how, "never")) {
            /* the kernel refuses for ever: the watcher keeps asking, and whoever leaves is not held up for ever */
            CHECK(said("off for the rest of this run: svcSetThreadActivity (resume) failed (rc 0xd401)") == 1);
            nx_freeze_stop("exit");
            CHECK(said("did not end within 2000 ms") == 1 && !atomic_load(&g_ended));
            atomic_store(&g_resume_left, 0);   /* it asks still: the moment it is allowed the thread runs */
            for (int i = 0; i < 20000 && !atomic_load(&g_ended); i++) usleep(1000);
            CHECK(!atomic_load(&g_npaused));
            nx_freeze_stop("exit");
        } else if (!strcmp(how, "resume")) {
            /* it runs again, no other thread was paused after it, and none will be */
            CHECK(said("off for the rest of this run: svcSetThreadActivity (resume) failed (rc 0xd401)") == 1 && said("freeze watcher: ") == 2);
            CHECK(!atomic_load(&g_resume_left) && n == 152 && g_t[0].pauses == 1 && !g_t[1].pauses && !g_t[2].pauses && !g_t[3].pauses && !g_t[4].pauses);
            pass(5000);
            nx_freeze_pump(1);
            CHECK(atomic_load(&g_svc_n) == n && said("off for the rest") == 1);
            stop("exit");
        } else if (!strcmp(how, "closed")) {
            CHECK(said("4 thread(s) in ") == 1 && said("freeze thread render") == 0 && said("off for the rest") == 0);
            g_t[2].closing = 0;
            pass(500);
            nx_freeze_pump(1);
            CHECK(said("freeze play 2 of 20") == 1 && said("5 thread(s) in ") == 1);
            stop("exit");
        } else if (!strcmp(how, "budget")) {
            for (int i = 0; i < 24; i++) {
                atomic_store(&g_hold, 0);
                pass(200);
                atomic_store(&g_hold, 1);
                pass(400);
                nx_freeze_pump(1);
            }
            for (int i = 0; i < 8; i++) {
                atomic_store(&g_hold, 0);
                pass(200);
                atomic_store(&g_hold, 1);
                pass(100);
                atomic_fetch_add(&g_steps, 100);
                pass(300);
                nx_freeze_pump(1);
            }
            stop("exit");
            CHECK(said("ended (exit): 26 picture(s) taken, 20 of play, 6 of loads; not taken, the run's number used up: 5 of play, 2 of loads\n") == 1);
        } else if (!strcmp(how, "stuck")) {
            atomic_store(&g_lock_stuck, 1);
            nx_freeze_stop("teardown");
            CHECK(said("another way out has waited 4000 ms for its thread (teardown): not waited for any longer") == 1 && !atomic_load(&g_ended));
            atomic_store(&g_lock_stuck, 0);
            stop("exit");
        } else {
            const char *want = how[0] == 'p' ? "off for the rest of this run: svcSetThreadActivity failed (rc 0xd401)"
                                             : "off for the rest of this run: svcGetThreadContext3 failed (rc 0xd401)";
            CHECK(said(want) == 1 && n <= 2);
            pass(5000);
            nx_freeze_pump(1);
            CHECK(atomic_load(&g_svc_n) == n && said("off for the rest") == 1);
            stop("exit");
        }
        CHECK(!atomic_load(&g_npaused) && atomic_load(&g_ended) && said("freeze watcher: ended (") == 1);
        for (int i = 0; i < 5; i++) CHECK(!atomic_load(&g_t[i].paused));
        pthread_join(g_th, NULL);
        printf("test_nx_freeze %s: ok\n", how);
        return 0;
    }
    /* a picture of the four threads that run, main first; the ended, the closed and the watcher are not in it; the one that has not
     * started is */
    pass(400);
    atomic_store(&g_hold, 0);
    pass(200);
    CHECK(!said("freeze play"));   /* written by the main thread, with the window */
    nx_freeze_pump(0);
    CHECK(!said("freeze play"));
    nx_freeze_pump(1);
    CHECK(said("nx: perf: freeze play 1 of 20 at ") == 1 && said(": mode 7, stood still: game 300 ms, render 0 ms, mixer 0 ms; load steps 0; 5 thread(s) in ") == 1);
    CHECK(said("nx: perf: freeze thread ") == 5);
    for (int i = 0; i < 5; i++) {
        static const char *const who[] = { "main id 80 entry +0x0", "game id 91 entry +0x1000", "render id 92 entry +0x2000", "mixer id 93 entry +0x3000",
                                           "other id 94 entry +0x4000" };
        char want[200];
        snprintf(want, sizeof want, "nx: perf: freeze thread %s: pc +0x10 lr +0x20 sp 0x%llx fp 0x%llx from +0x%x +0x4\n", who[i],
                 (unsigned long long)g_t[i].sp, (unsigned long long)g_t[i].fp, 0x100 * (i + 1));
        CHECK(said(want) == 1);
        CHECK(g_t[i].pauses == 1);
    }
    /* without a window for 5 s it is written all the same; an ended thread is left out, one not started is said to be */
    g_t[3].ended = 1;
    g_t[4].unstarted = 1;
    atomic_store(&g_hold, 2);
    pass(350);
    atomic_store(&g_hold, 0);
    pass(1000);
    nx_freeze_pump(0);
    CHECK(said("freeze play 2") == 0);
    pass(5000);
    nx_freeze_pump(0);
    CHECK(said("freeze play 2 of 20") == 1 && said("4 thread(s) in ") == 1 && said("id 94 entry +0x4000: not running") == 1 && g_t[3].pauses == 1);
    /* HOME */
    const int n = atomic_load(&g_svc_n);
    atomic_store(&g_hold, 7);
    atomic_store(&g_focus, AppletFocusState_Background);
    pass(5000);
    CHECK(atomic_load(&g_svc_n) == n);
    atomic_store(&g_focus, AppletFocusState_InFocus);
    /* more pictures than the ring holds, while the main thread is stuck: counted, and said */
    for (int i = 0; i < 12; i++) {
        atomic_store(&g_hold, 1);
        pass(500);
        atomic_store(&g_hold, 0);
        pass(200);
    }
    nx_freeze_pump(1);
    CHECK(said("freeze play") >= 9 && said("picture(s) not taken: 8 waited to be written") == 1);
    /* the way out begins on another thread, in the middle of a stop, while the main thread goes on */
    atomic_store(&g_hold, 7);
    pass(290);   /* the next look takes a picture */
    pthread_t th;
    CHECK(pthread_create(&th, NULL, stop_thread, NULL) == 0);
    nx_freeze_stop("exit");
    pthread_join(th, NULL);
    CHECK(atomic_load(&g_ended) && !atomic_load(&g_npaused) && said("freeze watcher: ended (") == 1);
    const int after = atomic_load(&g_svc_n);
    usleep(20000);
    nx_freeze_stop("again");
    nx_freeze_pump(1);
    CHECK(atomic_load(&g_svc_n) == after && said("freeze watcher: ended (") == 1);
    pthread_join(g_th, NULL);
    printf("test_nx_freeze: %d checks passed\n", g_checks);
    return 0;
}
