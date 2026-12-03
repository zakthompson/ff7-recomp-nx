#include "nx_log.h"
#include <errno.h>
#include <stdatomic.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <stdint.h>

#include <switch.h>

#include "nx_pure.h"

/* atomic: nx_log_close may run on the main thread (atexit) and on a parked thread's watchdog (nx_exit.c) at once,
 * and only one of them may fclose */
static _Atomic(FILE *) g_nx_log;
static atomic_int g_marker;
static int g_redirected;
static int64_t g_prev_boot;

static void sync_file(FILE *f)
{
    fflush(f);
    fsync(fileno(f));
}

void nx_logf(const char *fmt, ...)
{
    FILE *f = atomic_load(&g_nx_log);
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    if (!strchr(fmt, '\n')) fputc('\n', f);
    sync_file(f);
}

/* FFNx's log (external/FFNx/src/log.cpp: FFNx.log in the game folder, opened by FFNx's init and never closed): a weak
 * reference, so the NROs without FFNx link it as NULL. */
extern FILE *app_log __attribute__((weak));

void nx_log_sync_game(void)
{
    sync_file(stdout);
    sync_file(stderr);
    if (&app_log && app_log) sync_file(app_log);
}

/* The game NRO's exit decision (src/nx/nx_exit.c, M2-R32): how the process ends, logged while the log is still open.
 * A weak reference: the other NROs have none. */
extern void nx_exit_decide_at_log_close(void) __attribute__((weak));

/* Closes the logs and removes the marker; safe to call twice, from two threads at once. Also the atexit handler (the
 * first registered, so the last to run). */
void nx_log_close(void)
{
    if (nx_exit_decide_at_log_close) nx_exit_decide_at_log_close();
    if (atomic_load(&g_nx_log)) nx_logf("nx: exit (logs closed, marker removed)");
    FILE *f = atomic_exchange(&g_nx_log, NULL);
    if (f) {
        sync_file(f);
        fclose(f);
    }
    fflush(stdout);
    fflush(stderr);
    if (atomic_exchange(&g_marker, 0)) unlink(NX_LOG_DIR "/running");
}

int64_t nx_log_prev_boot_time(void) { return g_prev_boot; }

static uint64_t user_clock(void)
{
    u64 t = 0;
    timeInitialize();   /* counted: harmless if libnx already did it */
    if (R_FAILED(timeGetCurrentTime(TimeType_UserSystemClock, &t))) t = 0;
    return t;
}

int nx_log_init(void)
{
    mkdir(NX_DIR, 0777);
    mkdir(NX_DIR "/config", 0777);
    mkdir(NX_DIR "/mods", 0777);   /* hext_status.txt goes here (ff7_hext.cpp); the stage step makes it too */
    mkdir(NX_LOG_DIR, 0777);
    int stale = 0;
    if (FILE *old = fopen(NX_LOG_DIR "/running", "r")) {   /* the marker holds the previous boot's time */
        char text[64] = {0};
        if (fread(text, 1, sizeof text - 1, old) == 0) text[0] = 0;
        fclose(old);
        g_prev_boot = nx_marker_time(text);
        stale = 1;
    }
    g_nx_log = fopen(NX_LOG_DIR "/nx.log", "a");
    FILE *m = fopen(NX_LOG_DIR "/running", "w");
    const uint64_t now = user_clock();
    if (m) {
        fprintf(m, "running %llu\n", (unsigned long long)now);
        sync_file(m);
        fclose(m);
        g_marker = 1;
    }
    atexit(nx_log_close);
    nx_logf("==== nx boot ==== (clock %llu; previous run %s%s; log %s, marker %s)", (unsigned long long)now,
            stale ? "did NOT exit cleanly" : "exited cleanly", stale ? (g_prev_boot ? ", its boot time known" : ", its boot time unknown") : "",
            g_nx_log ? "open" : "NOT OPENED", g_marker ? "written" : "NOT WRITTEN");
    return stale;
}

void nx_log_redirect_stdio(void)
{
    /* the previous ff7.log is kept as ff7.prev.log */
    unlink(NX_LOG_DIR "/ff7.prev.log");
    rename(NX_LOG_DIR "/ff7.log", NX_LOG_DIR "/ff7.prev.log");
    if (!freopen(NX_LOG_DIR "/ff7.log", "w", stdout)) {
        nx_logf("nx: could not open ff7.log (errno %d): stdout/stderr stay where they were", errno);
        return;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    /* one open file for both streams (as ff7_android_main.cpp): a second handle would clash on the offset */
    const int rc = dup2(fileno(stdout), STDERR_FILENO);
    setvbuf(stderr, NULL, _IONBF, 0);
    g_redirected = rc >= 0;
    nx_logf("nx: stdout -> ff7.log; stderr dup2 %s", rc >= 0 ? "ok" : "FAILED (stderr is lost)");
}

int nx_log_stdio_redirected(void) { return g_redirected; }
