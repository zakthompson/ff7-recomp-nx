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

/* g_lock covers every write and the close: a logger that had loaded the FILE* before nx_log_close exchanged it to
 * NULL could write into a freed FILE (the parked thread's watchdog logs and closes while the pump may be mid-line,
 * M2 F.4). Atomic still: nx_logf peeks at it without the lock to stay a no-op before init and after close. */
static _Atomic(FILE *) g_nx_log;
static Mutex g_lock;
static atomic_int g_marker;
static int g_redirected;
static int g_ff7_fd = -1;   /* ff7.log's fd once stdout is on it (the exception handler's fsync: no FILE lock) */
static int64_t g_prev_boot;
static int g_prev_unclean;   /* the marker was there at this start: the previous run did not exit cleanly */
static int g_prev_ff7log;    /* and the marker said that run wrote ff7.log */

static void sync_file(FILE *f)
{
    fflush(f);
    fsync(fileno(f));
}

/* One line, one fwrite from one buffer (so two threads cannot interleave a line's text with another's tail, even
 * where the lock is not taken), the newline in the same buffer; a line over the buffer is cut and still ends in one. */
void nx_logf(const char *fmt, ...)
{
    if (!atomic_load(&g_nx_log)) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    if ((size_t)n > sizeof buf - 2) n = (int)sizeof buf - 2;   /* cut: room for the newline */
    if (n == 0 || buf[n - 1] != '\n') buf[n++] = '\n';
    mutexLock(&g_lock);
    FILE *f = atomic_load(&g_nx_log);   /* again under the lock: nx_log_close may have taken it meanwhile */
    if (f) {
        fwrite(buf, 1, (size_t)n, f);
        sync_file(f);
    }
    mutexUnlock(&g_lock);
}

void nx_log_lines(const char *a, size_t na, const char *b, size_t nb, int sync)
{
    if (!atomic_load(&g_nx_log)) return;
    if (!b) nb = 0;
    if (!na && !nb) return;
    const char last = nb ? b[nb - 1] : a[na - 1];
    mutexLock(&g_lock);
    FILE *f = atomic_load(&g_nx_log);   /* again under the lock, as nx_logf */
    if (f) {
        if (na) fwrite(a, 1, na, f);
        if (nb) fwrite(b, 1, nb, f);
        if (last != '\n') fputc('\n', f);
        if (sync) sync_file(f);
    }
    mutexUnlock(&g_lock);
}

/* FFNx's log (external/FFNx/src/log.cpp: FFNx.log in the game folder, opened by FFNx's init and never closed): a weak
 * reference, so the NROs without FFNx link it as NULL. */
extern FILE *app_log __attribute__((weak));

/* ff7.log's two streams (one file: stderr is dup2'd onto stdout's fd), written and fsynced. stderr first: nearly all of
 * ff7.log comes through it, so a second's stdout lines follow that second's stderr lines. */
static void sync_stdio(void)
{
    fflush(stderr);
    fflush(stdout);
    fsync(fileno(stdout));
}

void nx_log_sync_game(void)
{
    sync_stdio();
    if (&app_log && app_log) sync_file(app_log);
}

void nx_log_flush_stdio_nowait(void)
{
    FILE *const streams[2] = { stderr, stdout };
    for (int i = 0; i < 2; i++) {
        if (ftrylockfile(streams[i]) != 0) continue;   /* another thread is inside it: not waited for */
        fflush(streams[i]);   /* the lock is recursive: fflush takes it again */
        funlockfile(streams[i]);
    }
    if (g_ff7_fd >= 0) fsync(g_ff7_fd);   /* not fileno(stdout): newlib's fileno takes the FILE's lock */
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
    /* the lock, but never forever: a logger stuck in fsync must not stop the watchdog that ends the process. After
     * ~500 ms the file is left open (the process is ending), the marker still goes. */
    int locked = 0;
    for (int i = 0; i < 50 && !(locked = mutexTryLock(&g_lock)); i++) svcSleepThread(10 * 1000 * 1000);
    FILE *f = atomic_exchange(&g_nx_log, NULL);   /* nx_logf is a no-op from here: the line below goes to the FILE */
    if (f) {
        if (locked) {
            sync_file(f);
            fclose(f);
        } else {
            /* the lock's holder is stuck: write straight to the file (no lock) and leave it open */
            fputs("nx: log close: the log lock was held for 500 ms; the file is left open\n", f);
            sync_file(f);
        }
    }
    if (locked) mutexUnlock(&g_lock);
    sync_stdio();   /* ff7.log's buffered lines; newlib's exit flushes stdio again after the atexit handlers */
    if (atomic_exchange(&g_marker, 0)) unlink(NX_LOG_DIR "/running");
}

int64_t nx_log_prev_boot_time(void) { return g_prev_boot; }
int nx_log_prev_unclean(void) { return g_prev_unclean; }

int nx_log_prev_wrote_ff7log(void) { return g_prev_ff7log; }

static uint64_t user_clock(void)
{
    u64 t = 0;
    /* timeInitialize is refcounted: libnx's __appInit already holds one reference and its __appExit drops exactly that
     * one. A reference of ours never closed leaves the time sessions open in hbloader after the NRO returns, and the
     * 4th start since hbloader last restarted dies in __appInit (2345-0038). So: open, read, close, here. timeExit
     * always follows: libnx's init guard may count the reference before the service opens, so a failed
     * timeInitialize is still balanced by one timeExit. A failed open or read leaves t = 0. */
    const Result opened = timeInitialize();
    if (R_SUCCEEDED(opened) && R_FAILED(timeGetCurrentTime(TimeType_UserSystemClock, &t))) t = 0;
    timeExit();
    return t;
}

int nx_log_init(void)
{
    mkdir(NX_DIR, 0777);
    mkdir(NX_DIR "/config", 0777);
    mkdir(NX_DIR "/mods", 0777);   /* hext_status.txt goes here (ff7_hext.cpp); the stage step makes it too */
    mkdir(NX_LOG_DIR, 0777);
    int stale = 0;
    FILE *old = fopen(NX_LOG_DIR "/running", "r");
    if (old) {   /* the marker holds the previous boot's time */
        char text[64] = {0};
        if (fread(text, 1, sizeof text - 1, old) == 0) text[0] = 0;
        fclose(old);
        g_prev_boot = nx_marker_time(text);
        g_prev_ff7log = nx_marker_wrote_ff7log(text);
        stale = 1;
        g_prev_unclean = 1;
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

/* ff7.log's stdio buffers. Fully buffered, so a print on the game thread is a memory copy: unbuffered, each of
 * boosters.cpp's 10 s report lines was a write to the SD card from the game thread, and on Switch 1 one frame took
 * 70-90 ms every 10 s (docs/NX_NOTES.md "The 10 s hitch"). The main thread's pump writes them once a second
 * (nx_log_sync_game), the exit at nx_log_close; a hard crash can lose up to the last second. 64 KB each: far more
 * than a second's usual output, so the printing thread writes only if a burst fills one. Two buffers on one fd:
 * within a second, stderr's lines come before stdout's (sync_stdio). */
static char g_stdout_buf[64 * 1024];
static char g_stderr_buf[64 * 1024];

void nx_log_redirect_stdio(void)
{
    /* the previous ff7.log is kept as ff7.prev.log */
    unlink(NX_LOG_DIR "/ff7.prev.log");
    rename(NX_LOG_DIR "/ff7.log", NX_LOG_DIR "/ff7.prev.log");
    if (!freopen(NX_LOG_DIR "/ff7.log", "w", stdout)) {
        nx_logf("nx: could not open ff7.log (errno %d): stdout/stderr stay where they were", errno);
        return;
    }
    g_ff7_fd = fileno(stdout);
    setvbuf(stdout, g_stdout_buf, _IOFBF, sizeof g_stdout_buf);
    /* the marker says so: after an unclean end, the next start knows ff7.log is the crashed run's own and keeps it
     * (nx_startup.c, ff7.crash.log) before the game's next start rotates it away */
    if (atomic_load(&g_marker)) {
        FILE *m = fopen(NX_LOG_DIR "/running", "a");
        if (m) {
            fputs("ff7.log\n", m);
            sync_file(m);
            fclose(m);
        }
    }
    /* one open file for both streams (as ff7_android_main.cpp): a second handle would clash on the offset */
    const int rc = dup2(fileno(stdout), STDERR_FILENO);
    const int err = errno;
    setvbuf(stderr, g_stderr_buf, _IOFBF, sizeof g_stderr_buf);
    g_redirected = rc >= 0;
    if (rc >= 0)
        nx_logf("nx: stdout -> ff7.log; stderr dup2 ok (fd %d); both buffered (%u KB each), written by the main "
                "thread's 1 s sync", rc, (unsigned)(sizeof g_stderr_buf >> 10));
    else
        nx_logf("nx: stdout -> ff7.log; stderr dup2 FAILED (rc %d, errno %d): stderr is lost", rc, err);
}

int nx_log_stdio_redirected(void) { return g_redirected; }
