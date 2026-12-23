/*
 * ff7_crash.c - on a host fault (SIGSEGV/SIGBUS/SIGILL/SIGFPE) or abort (SIGABRT), report where the lifted
 * program was: the faulting address, the lifted function (g_cur_func), the last shim,
 * the guest registers and the last indirect calls. Diagnostics only; not async-signal
 * safe, which is acceptable for a process that is about to exit.
 */
#define _GNU_SOURCE
#include "ff7_trail.h"
#ifndef __SWITCH__
#include <dlfcn.h>
#endif
#include <signal.h>
#if defined(__SWITCH__)
/* Horizon: no ucontext, no dladdr, no fault signals to catch (a fault is the system's crash report). */
#elif defined(__APPLE__)
#include <sys/ucontext.h>   /* <ucontext.h> is the deprecated makecontext API on Darwin */
#else
#include <ucontext.h>
#endif
#ifndef __SWITCH__
#include <unwind.h>
#endif
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#ifndef __SWITCH__
#include <sys/mman.h>
#endif
#include "recomp_types.h"
#include "win32hle.h"

extern const char *g_cur_import;
void ff7_trace_dump(int last);

#ifndef __SWITCH__   /* signal + dladdr handler: not on Horizon */
/* The host pc / link register at the fault, from the signal's ucontext. */
#if defined(__APPLE__) && defined(__aarch64__)
#define CRASH_PC(u) ((uintptr_t)(u)->uc_mcontext->__ss.__pc)
#define CRASH_LR(u) ((uintptr_t)(u)->uc_mcontext->__ss.__lr)
#elif defined(__aarch64__)
#define CRASH_PC(u) ((uintptr_t)(u)->uc_mcontext.pc)
#define CRASH_LR(u) ((uintptr_t)(u)->uc_mcontext.regs[30])
#elif defined(__x86_64__) && defined(__linux__)
#define CRASH_PC(u) ((uintptr_t)(u)->uc_mcontext.gregs[REG_RIP])
#endif

/* A host code address as "<library>+0x<offset>" (symbolize with llvm-symbolizer). */
static void host_where(const char *what, uintptr_t a) {
    Dl_info di;
    if (a && dladdr((void *)a, &di) && di.dli_fbase) {
        const char *lib = di.dli_fname ? strrchr(di.dli_fname, '/') : NULL;
        fprintf(stderr, "  %s %s+0x%lx%s%s\n", what, lib ? lib + 1 : "?", (unsigned long)(a - (uintptr_t)di.dli_fbase),
                di.dli_sname ? " " : "", di.dli_sname ? di.dli_sname : "");
    } else {
        fprintf(stderr, "  %s 0x%lx\n", what, (unsigned long)a);
    }
}

/* The native call stack at the fault (through the signal frame). */
static int g_bt_n;
static _Unwind_Reason_Code bt_frame(struct _Unwind_Context *ctx, void *arg) {
    (void)arg;
    uintptr_t pc = _Unwind_GetIP(ctx);
    if (!pc || g_bt_n++ >= 24) return _URC_END_OF_STACK;
    host_where("  at", pc);
    return _URC_NO_REASON;
}

#endif /* !__SWITCH__ */

/* True when the 4 guest bytes at va are mapped. Flat memory: mincore fails with ENOMEM on unmapped
 * pages. Base memory: the whole guest window is reserved (mapped, PROT_NONE where not committed),
 * so ask the window's own bookkeeping, guest_mem_committed (no mincore, nothing that can fault
 * while dumping). */
static int guest_mapped(uint32_t va) {
#ifdef RECOMP_FLAT_MEMORY
    long pg = sysconf(_SC_PAGESIZE);
    unsigned char v[2];
    uintptr_t a = ADDR(va), b = ADDR(va + 3u);
    uintptr_t lo = a & ~(uintptr_t)(pg - 1), hi = b & ~(uintptr_t)(pg - 1);
    return va <= 0xFFFFFFFCu && mincore((void *)lo, (size_t)(hi - lo + pg), v) == 0;
#else
    return (uint64_t)va + 4 <= guest_mem_window_size() && guest_mem_committed(va, va + 4u);
#endif
}
static int guest_text(uint32_t v) { return v >= 0x00401000u && v < 0x007BA000u; }

/* The guest call chain: the ebp frame links, then return-address-like values on the top of the guest stack. */
static void guest_stack_dump(void) {
    fprintf(stderr, "  guest ebp chain (return addr <- frame):\n");
    uint32_t bp = g_ebp;
    for (int i = 0; i < 16 && bp && !(bp & 3) && guest_mapped(bp) && guest_mapped(bp + 4); i++) {
        uint32_t ret = MEM32(bp + 4), next = MEM32(bp);
        uint32_t a1 = guest_mapped(bp + 8) ? MEM32(bp + 8) : 0, a2 = guest_mapped(bp + 12) ? MEM32(bp + 12) : 0;
        fprintf(stderr, "    0x%08X <- ebp 0x%08X  args %08X %08X%s\n", ret, bp, a1, a2, guest_text(ret) ? "" : "  (not code)");
        if (next <= bp) break;
        bp = next;
    }
    fprintf(stderr, "  guest stack code pointers (esp+off: value):\n");
    int n = 0;
    for (uint32_t off = 0; off < 0x400 && n < 24; off += 4) {
        uint32_t a = g_esp + off;
        if (!guest_mapped(a)) break;
        uint32_t v = MEM32(a);
        if (guest_text(v)) { fprintf(stderr, "    +0x%03X: 0x%08X\n", off, v); n++; }
    }
}

__attribute__((weak)) void ff7_interp_dump(void);    /* src/interp/x86_interp.c */
void ffnx_applog_crash(void) __attribute__((weak));  /* src/ffnx_port/ffnx_boot.cpp: FFNx.log's buffered lines */
#ifndef __SWITCH__   /* the signal handler and its test: Horizon has no sigaction fault path, no dladdr */
static struct sigaction g_old_action[NSIG];   /* the handlers ours replaced, chained to after the dump */
static void on_fault(int sig, siginfo_t *si, void *uc) {
#if defined(CRASH_PC)
    ucontext_t *u = (ucontext_t *)uc;
    host_where("host pc", CRASH_PC(u));
#if defined(CRASH_LR)
    host_where("host lr", CRASH_LR(u));
#endif
#else
    (void)uc;
#endif
    fprintf(stderr, "  native backtrace:\n");
    g_bt_n = 0;
    _Unwind_Backtrace(bt_frame, NULL);
    fprintf(stderr, "[ff7] FAULT: signal %d (%s) at host address %p",
            sig, strsignal(sig), si->si_addr);
#ifdef RECOMP_FLAT_MEMORY
    uintptr_t a = (uintptr_t)si->si_addr;
    if (a <= 0xFFFFFFFFu) fprintf(stderr, " (guest VA 0x%08X)", (unsigned)a);
#else
    if (guest_mem_in_window(si->si_addr)) fprintf(stderr, " (guest VA 0x%08X)", H2G(si->si_addr));
    else if ((uintptr_t)si->si_addr <= 0xFFFFFFFFu) fprintf(stderr, " (below 4 GB: NULL, or a raw guest VA used as a host pointer)");
#endif
    fprintf(stderr, "\n  in lifted func 0x%08X, last import %s\n", g_cur_func, g_cur_import ? g_cur_import : "(none)");
    fprintf(stderr, "  eax=%08X ebx=%08X ecx=%08X edx=%08X esi=%08X edi=%08X ebp=%08X esp=%08X\n",
            g_eax, g_ebx, g_ecx, g_edx, g_esi, g_edi, g_ebp, g_esp);
    guest_stack_dump();
    if (ff7_interp_dump) ff7_interp_dump();          /* the x86 interpreter's last steps, if it ran */
    fprintf(stderr, "  recent indirect calls (target <- from):\n");
    for (uint32_t i = 0; i < 8 && i < g_icall_count; i++) {
        uint32_t k = (g_icall_trace_idx - 1 - i) & (ICALL_TRACE_SIZE - 1);
        const char *nm = hle_name(g_icall_trace[k]);
        fprintf(stderr, "    0x%08X <- 0x%08X%s%s\n", g_icall_trace[k], g_icall_from[k], nm ? "  " : "", nm ? nm : "");
    }
    ff7_trace_dump(64);
    if (ffnx_applog_crash) ffnx_applog_crash();
    fflush(stderr);
    usleep(400000);   /* the app pumps stderr to its log from another thread: let it drain */
    /* Hand the signal on to the handler that was there before ours (Android's debuggerd), so the system still
     * writes its crash report (tombstone): it holds what our dump cannot, such as the message a graphics driver
     * leaves when it calls abort() on one of its own threads (#90). The launcher's problem report attaches it. */
    struct sigaction *old = &g_old_action[sig];
    sigaction(sig, old, NULL);
    if ((old->sa_flags & SA_SIGINFO) && old->sa_sigaction) {
        old->sa_sigaction(sig, si, uc);
    } else if (old->sa_handler != SIG_DFL && old->sa_handler != SIG_IGN) {
        old->sa_handler(sig);
    } else {
        signal(sig, SIG_DFL);
        raise(sig);
    }
    /* The system's handler re-sends the signal, still blocked while we are in this handler: return with the
     * default action in place so it ends the process, which Android then files as a native crash with its
     * report (an _exit here would be filed as "closed itself", without it). A fault re-runs its instruction. */
    signal(sig, SIG_DFL);
}

/* FF7_TEST_ABORT=<seconds>: a test of the crash path above. A thread of its own ends the process the way a
 * graphics driver does (an abort with a message, not on the game's thread); the system's crash report should
 * then carry the message, and the game's ff7.log the usual dump. FF7_TEST_ABORT=segv:<seconds>: a fault instead (an abort
 * may flush stdio's streams itself, a fault never does: what the dump leaves out of the logs is lost). */
#include <pthread.h>
#include <stdlib.h>
#if defined(__ANDROID__)
#include <android/log.h>
#endif
static int g_test_segv;
static void *test_abort(void *arg) {
    sleep((unsigned)(uintptr_t)arg);   /* host-only: seconds passed through the thread argument */
    if (g_test_segv) raise(SIGSEGV);
    fprintf(stderr, "[ff7] FF7_TEST_ABORT: aborting from a side thread\n");
    fflush(stderr);
#if defined(__ANDROID__)
    __android_log_assert(NULL, "FF7Recomp", "FF7_TEST_ABORT: test abort from a side thread");
#endif
    abort();
}

#endif /* !__SWITCH__ */

#ifdef __SWITCH__
void ff7_install_crash_handler(void) {
    /* A fault on Horizon ends the process through the system's own crash report; the guest dump (the
     * regions above) is for the Switch bring-up's own handler. Nothing to install here. */
    fprintf(stderr, "[ff7] crash handler: none on Horizon (the watchdog still runs)\n");
}
#else
void ff7_install_crash_handler(void) {
    static char altstack[64 * 1024];
    stack_t ss = { .ss_sp = altstack, .ss_size = sizeof altstack, .ss_flags = 0 };
    sigaltstack(&ss, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_fault;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, &g_old_action[SIGSEGV]);
    sigaction(SIGBUS, &sa, &g_old_action[SIGBUS]);
    sigaction(SIGILL, &sa, &g_old_action[SIGILL]);
    sigaction(SIGFPE, &sa, &g_old_action[SIGFPE]);
    sigaction(SIGABRT, &sa, &g_old_action[SIGABRT]);   /* abort(): guest_abi fatal()s, failed asserts */
    const char *ta = getenv("FF7_TEST_ABORT");
    if (ta && !strncmp(ta, "segv:", 5)) { g_test_segv = 1; ta += 5; }
    if (ta && atoi(ta) > 0) {
        pthread_t t;
        if (pthread_create(&t, NULL, test_abort, (void *)(uintptr_t)atoi(ta)) == 0) pthread_detach(t);   /* host-only */
    }
}
#endif

/* ---- watchdog (FF7_WATCHDOG=<seconds>): a sampling profile of the lifted program.
 * Every period it samples g_cur_func (the last lifted function entered) for one second
 * and prints the hottest functions and the last import, to see where a hung or slow
 * game is spending its time without a debugger. */
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <time.h>

/* The watcher threads (FF7_WATCHDOG, FF7_MEMDIFF, FF7_WATCH) stop at the teardown (ff7_stop_watchdog): on the Switch a
 * thread still running at the exit means svcExitProcess, the HOME menu and no relaunch. g_watch_live counts the
 * threads started and not yet returned (raised before pthread_create, so a stop right after the start still waits). */
static atomic_int g_watch_stop, g_watch_live;

/* Sleeps ms in steps of at most 10 ms; 1 when the teardown has asked the watchers to stop. */
static int watch_nap(long ms) {
    for (; ms > 0; ms -= 10) {
        if (atomic_load(&g_watch_stop)) return 1;
        struct timespec t = { 0, (ms < 10 ? ms : 10) * 1000000L };
        nanosleep(&t, NULL);
    }
    return atomic_load(&g_watch_stop);
}

static void *watch_done(void) {
    atomic_fetch_sub(&g_watch_live, 1);
    return NULL;
}

/* FFNx's patch manifest (src/ffnx_port/patch_recomp.cpp), when FFNx is linked. */
int ffnx_recomp_write_manifest(const char *path) __attribute__((weak));
void ffnx_recomp_report(void) __attribute__((weak));

static void *watchdog(void *arg) {
    int period = (int)(intptr_t)arg;
    enum { NS = 1000, TOP = 8 };
    uint32_t va[NS];
    const char *manifest = getenv("FF7_FFNX_MANIFEST");
    for (;;) {
        if (watch_nap(period * 1000L)) return watch_done();
        if (manifest && ffnx_recomp_write_manifest) {
            ffnx_recomp_write_manifest(manifest);
            if (ffnx_recomp_report) ffnx_recomp_report();
        }
        for (int i = 0; i < NS; i++) {
            if (atomic_load(&g_watch_stop)) return watch_done();
            va[i] = g_cur_func;
            struct timespec t = { 0, 1000000 };
            nanosleep(&t, NULL);
        }
        /* count distinct values (small n: quadratic is fine) */
        uint32_t uv[NS]; int cnt[NS]; int nu = 0;
        for (int i = 0; i < NS; i++) {
            int j = 0;
            while (j < nu && uv[j] != va[i]) j++;
            if (j == nu) { uv[nu] = va[i]; cnt[nu] = 0; nu++; }
            cnt[j]++;
        }
        fprintf(stderr, "[watchdog] %d distinct funcs in 1s; last import %s; top:", nu, g_cur_import ? g_cur_import : "-");
        for (int k = 0; k < TOP && k < nu; k++) {
            int best = 0;
            for (int j = 1; j < nu; j++) if (cnt[j] > cnt[best]) best = j;
            fprintf(stderr, " %08X:%d", uv[best], cnt[best]);
            cnt[best] = -1;
        }
        fprintf(stderr, "\n");
    }
    return NULL;
}

/* ---- FF7_MEMDIFF=1: a research aid for finding game variables. Every 2 s, the bytes of the
 * exe's .data/.bss that changed between two small values (0..3) since the last look, so a
 * menu cursor or a flag shows up as the input that moves it is pressed. */
#define MD_LO 0x007BA000u
#define MD_HI 0x00F51000u
static void *memdiff(void *arg) {
    (void)arg;
    static uint8_t prev[MD_HI - MD_LO];
    if (watch_nap(10000)) return watch_done();   /* started at boot: the exe is mapped a moment later */
    memcpy(prev, G2H(MD_LO), sizeof prev);
    for (int round = 0;; round++) {
        if (watch_nap(2000)) return watch_done();
        const uint8_t *cur = G2HT(const uint8_t, MD_LO);
        int shown = 0;
        for (uint32_t i = 0; i < sizeof prev; i++) {
            uint8_t a = prev[i], b = cur[i];
            if (a != b && a <= 3 && b <= 3 && shown < 40) {
                fprintf(stderr, "[memdiff] %d 0x%08X %u -> %u\n", round, MD_LO + i, a, b);
                shown++;
            }
            prev[i] = b;
        }
    }
    return NULL;
}

/* FF7_MEMDIFF=2: counters. Every 2 s, the 16-bit words of .data/.bss that rose in at least 7 of
 * the last 8 quarter-second looks (never falling), with how much they rose: a gauge or timer
 * and its speed. */
static void *memdiff_counters(void *arg) {
    (void)arg;
    enum { N = (MD_HI - MD_LO) / 2 };
    static uint16_t prev[N], start[N];
    static uint8_t ups[N], downs[N];
    if (watch_nap(10000)) return watch_done();
    memcpy(prev, G2H(MD_LO), sizeof prev);
    memcpy(start, prev, sizeof start);
    for (int round = 0;; round++) {
        for (int k = 0; k < 8; k++) {
            if (watch_nap(250)) return watch_done();
            const uint16_t *cur = G2HT(const uint16_t, MD_LO);
            for (uint32_t i = 0; i < N; i++) {
                uint16_t a = prev[i], b = cur[i];
                if (b > a) ups[i]++; else if (b < a) downs[i]++;
                prev[i] = b;
            }
        }
        int shown = 0;
        for (uint32_t i = 0; i < N; i++) {
            if (ups[i] >= 7 && !downs[i] && shown < 60) {
                fprintf(stderr, "[counter] %d 0x%08X %u -> %u (+%u)\n", round, MD_LO + 2 * i, start[i], prev[i], (unsigned)(prev[i] - start[i]));
                shown++;
            }
            ups[i] = downs[i] = 0;
            start[i] = prev[i];
        }
    }
    return NULL;
}

/* FF7_WATCH=9A8B14,9A8C24: those 16-bit words every 50 ms, with the time in ms, whenever one
 * of them changed -- a gauge's timeline. */
static void *watch_words(void *arg) {
    (void)arg;
    /* each entry: ADDR, or *ADDR+OFF (the dword at ADDR, plus OFF: a field in a struct the
     * game points to) */
    uint32_t addr[8], off[8];
    int deref[8], n = 0;
    for (const char *p = getenv("FF7_WATCH"); p && *p && n < 8;) {
        char *end;
        deref[n] = *p == '*';
        if (deref[n]) p++;
        unsigned long v = strtoul(p, &end, 16);
        if (end == p) break;
        off[n] = 0;
        if (*end == '+') { const char *q = end + 1; off[n] = (uint32_t)strtoul(q, &end, 16); }
        addr[n++] = (uint32_t)v;
        p = *end ? end + 1 : end;
    }
    uint16_t last[8] = {0};
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    if (watch_nap(10000)) return watch_done();
    for (;;) {
        if (watch_nap(50)) return watch_done();
        int changed = 0;
        uint16_t v[8];
        for (int i = 0; i < n; i++) {
            uint32_t a = addr[i];
            if (deref[i]) {
                a = *G2HT(volatile uint32_t, a);
                if (a < 0x400000u) { v[i] = 0; continue; }
                a += off[i];
            }
            v[i] = *G2HT(volatile uint16_t, a);
            changed |= v[i] != last[i];
            last[i] = v[i];
        }
        if (!changed) continue;
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        long ms = (long)(t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000;
        char line[160];
        int k = snprintf(line, sizeof line, "[watch] %ld", ms);
        for (int i = 0; i < n && k < (int)sizeof line; i++) k += snprintf(line + k, sizeof line - k, " %u", v[i]);
        fprintf(stderr, "%s\n", line);
    }
    return NULL;
}

/* Starts a watcher thread, detached, counted in g_watch_live before it runs. */
static void watch_start(void *(*fn)(void *), void *arg) {
    pthread_t t;
    atomic_fetch_add(&g_watch_live, 1);
    if (pthread_create(&t, NULL, fn, arg) != 0) {
        atomic_fetch_sub(&g_watch_live, 1);
        return;
    }
    pthread_detach(t);
}

/* FF7_TRAIL (ff7_trail.h): the trail file rewritten every period ms until the teardown stops the watchers. */
static void *trail_writer(void *arg) {
    const long period = (long)(intptr_t)arg;
    int failed = 0;
    for (;;) {
        if (watch_nap(period)) {
            ff7_trail_finish();   /* the teardown: no trail.txt left, so the next start keeps none */
            return watch_done();
        }
        if (ff7_trail_write() != 0 && !failed++)
            fprintf(stderr, "[trail] cannot write %s: the trail goes on, unwritten\n", ff7_trail_path());
    }
}

void ff7_start_watchdog(void) {
    const int debug = ff7_debug_mode();   /* FF7_DEBUG=1: the launcher's Debug mode (ff7_trail.h) */
    const int trail = ff7_trail_init(&g_cur_func, &g_cur_import);
    if (trail > 0) {
        ff7_trail_name("game");
        fprintf(stderr, "[trail] FF7_TRAIL on: %s every %d ms\n", ff7_trail_path(), trail);
        watch_start(trail_writer, (void *)(intptr_t)trail);
    }
    if (getenv("FF7_WATCH")) watch_start(watch_words, NULL);
    if (getenv("FF7_MEMDIFF") && getenv("FF7_MEMDIFF")[0] == '2') watch_start(memdiff_counters, NULL);
    if (getenv("FF7_MEMDIFF") && getenv("FF7_MEMDIFF")[0] == '1') watch_start(memdiff, NULL);
    const char *e = getenv("FF7_WATCHDOG");
    int period = e ? atoi(e) : debug;   /* debug mode: every second, unless FF7_WATCHDOG says otherwise */
    if (debug)
        fprintf(stderr, "[ff7] debug mode on (FF7_DEBUG=1): watchdog %s, trail %s\n", period > 0 ? "on" : "off (FF7_WATCHDOG)",
                trail > 0 ? "on" : "off (FF7_TRAIL)");
    if (period <= 0) return;
    watch_start(watchdog, (void *)(intptr_t)period);
}

/* The teardown's first step: the watcher threads are asked to stop and awaited, at most 500 ms (each notices within
 * about 10 ms, a memdiff pass a little later). A detached thread that has returned counts as ended at the Switch's
 * exit, which then returns to the loader (and relaunches) instead of svcExitProcess. */
void ff7_stop_watchdog(void) {
    const int n = atomic_load(&g_watch_live);
    if (n <= 0) return;
    atomic_store(&g_watch_stop, 1);
    int ms = 0;
    for (; atomic_load(&g_watch_live) > 0 && ms < 500; ms++) {
        struct timespec t = { 0, 1000000L };
        nanosleep(&t, NULL);
    }
    const int left = atomic_load(&g_watch_live);
    fprintf(stderr, "[ff7] teardown: %d watcher thread(s) stopped after %d ms%s\n", n - left, ms,
            left > 0 ? " (some still running: the exit will find them)" : "");
    fflush(stderr);
}
