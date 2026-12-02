#include "nx_log.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <stdint.h>

#include <switch.h>

#include "nx_pure.h"

static FILE *g_nx_log;
static int g_marker, g_redirected;
static int64_t g_prev_boot;

static void sync_file(FILE *f)
{
    fflush(f);
    fsync(fileno(f));
}

void nx_logf(const char *fmt, ...)
{
    if (!g_nx_log) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_nx_log, fmt, ap);
    va_end(ap);
    if (!strchr(fmt, '\n')) fputc('\n', g_nx_log);
    sync_file(g_nx_log);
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

/* Closes the logs and removes the marker; safe to call twice. Also the atexit handler. */
void nx_log_close(void)
{
    if (g_nx_log) {
        nx_logf("nx: exit (logs closed, marker removed)");
        FILE *f = g_nx_log;
        g_nx_log = NULL;
        sync_file(f);
        fclose(f);
    }
    fflush(stdout);
    fflush(stderr);
    if (g_marker) {
        unlink(NX_LOG_DIR "/running");
        g_marker = 0;
    }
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
