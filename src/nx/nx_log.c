#include "nx_log.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <switch.h>

static FILE *g_nx_log;
static int g_marker;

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

void nx_log_sync_game(void)
{
    sync_file(stdout);
    sync_file(stderr);
}

static void log_exit(void)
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

int nx_log_init(void)
{
    mkdir(NX_DIR, 0777);
    mkdir(NX_DIR "/config", 0777);
    mkdir(NX_LOG_DIR, 0777);
    const int stale = access(NX_LOG_DIR "/running", F_OK) == 0;
    /* the previous ff7.log is kept as ff7.prev.log */
    unlink(NX_LOG_DIR "/ff7.prev.log");
    rename(NX_LOG_DIR "/ff7.log", NX_LOG_DIR "/ff7.prev.log");
    g_nx_log = fopen(NX_LOG_DIR "/nx.log", "a");
    if (freopen(NX_LOG_DIR "/ff7.log", "w", stdout)) setvbuf(stdout, NULL, _IOLBF, 0);
    if (freopen(NX_LOG_DIR "/ff7.log", "a", stderr)) setvbuf(stderr, NULL, _IONBF, 0);
    FILE *m = fopen(NX_LOG_DIR "/running", "w");
    if (m) {
        fputs("running\n", m);
        sync_file(m);
        fclose(m);
        g_marker = 1;
    }
    atexit(log_exit);
    nx_logf("==== nx boot ==== (previous run %s; log %s, marker %s)", stale ? "did NOT exit cleanly" : "exited cleanly",
            g_nx_log ? "open" : "NOT OPENED", g_marker ? "written" : "NOT WRITTEN");
    return stale;
}
