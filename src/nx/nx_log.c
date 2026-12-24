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
 * M2 F.4). Atomic still: nx_logf peeks at it without the lock to stay a no-op before init and after close.
 * g_sync_lock is held for an fsync of nx.log, and by the close, which so waits for one in progress. The fsync can take long
 * on a slow card, so it never runs under g_lock: other threads' lines go on. Taken before g_lock, never inside it. */
static _Atomic(FILE *) g_nx_log;
static Mutex g_lock, g_sync_lock;
static int g_nx_fd = -1;             /* nx.log's */
static int g_left;                   /* under g_lock: lines wait in the FILE (nx_log_lines without sync) */
static _Atomic uint64_t g_written;   /* counts the writes that reached the file; changed under g_lock */
static uint64_t g_synced;            /* under g_sync_lock: g_written at the last fsync */
static atomic_int g_play;            /* 0 before play, 1 in play (Switch 1 only), -1 on the way out (for good) */
static atomic_int g_marker;
static int g_redirected;
static int g_ff7_fd = -1;   /* ff7.log's fd once stdout is on it (the exception handler's fsync: no FILE lock) */
static atomic_int g_app_fd = -1;   /* FFNx.log's, from play's start */
static _Atomic int64_t g_ff7_at = -1, g_app_at = -1;   /* where ff7.log and FFNx.log ended at their last fsync */
static int64_t g_prev_boot;
static int g_prev_unclean;   /* the marker was there at this start: the previous run did not exit cleanly */
static int g_prev_ff7log;    /* and the marker said that run wrote ff7.log */
static int g_prev_exception; /* and nx.log ends with a crash's line */

/* FFNx's log (external/FFNx/src/log.cpp: FFNx.log in the game folder, opened by FFNx's init and never closed), and its flag
 * for play (patches/ffnx/nx-0037: a line is then not flushed by the thread that logs it). Weak references, so the NROs
 * without FFNx link them as NULL. */
extern FILE *app_log __attribute__((weak));
extern int ff7r_applog_in_play __attribute__((weak));

/* the trail (src/host/ff7_trail.c): on in Debug mode. Weak too: the core's NROs have no host */
extern int g_ff7_trail_on __attribute__((weak));

static void sync_file(FILE *f)
{
    fflush(f);
    fsync(fileno(f));
}

/* an fsync of fd if it has grown since the last one (*at). Its offset is kept in memory: no card request to ask for it */
static void sync_grown(int fd, _Atomic int64_t *at)
{
    const int64_t end = (int64_t)lseek(fd, 0, SEEK_CUR);
    if (end >= 0 && end == atomic_load(at)) return;
    if (fsync(fd) == 0) atomic_store(at, end);
}

/* under g_lock: what the FILE holds goes to the file */
static void write_out(FILE *f)
{
    fflush(f);
    g_left = 0;
    atomic_fetch_add(&g_written, 1);
}

/* an fsync of nx.log if it has something new; not under g_lock */
static void sync_nx(void)
{
    mutexLock(&g_sync_lock);
    const uint64_t w = atomic_load(&g_written);
    if (atomic_load(&g_nx_log) && w != g_synced && fsync(g_nx_fd) == 0) g_synced = w;
    mutexUnlock(&g_sync_lock);
}

static void applog_play(int on)
{
    if (&ff7r_applog_in_play) __atomic_store_n(&ff7r_applog_in_play, on, __ATOMIC_RELEASE);
}

void nx_log_play(int on)
{
    if (!on) {
        atomic_store(&g_play, -1);
        applog_play(0);
        return;
    }
#ifndef __SWITCH2__   /* there no exception handler writes what waits: everything stays as outside play */
    if (&app_log && app_log) atomic_store(&g_app_fd, fileno(app_log));
    int before = 0;
    if (!atomic_compare_exchange_strong(&g_play, &before, 1)) return;
    applog_play(1);
    if (atomic_load(&g_play) != 1) applog_play(0);   /* the way out began meanwhile, on another thread */
#endif
}

int nx_log_in_play(void) { return atomic_load(&g_play) == 1; }

int nx_log_sync_due(uint64_t now, uint64_t last, uint64_t freq, int window)
{
    return window || now - last >= (nx_log_in_play() ? NX_LOG_PLAY_S : 1) * freq;
}

/* One line, one fwrite from one buffer (so two threads cannot interleave a line's text with another's tail, even
 * where the lock is not taken), the newline in the same buffer; a line over the buffer is cut and still ends in one. */
static void put_line(const char *fmt, va_list ap)
{
    char buf[1024];
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    if (n < 0) n = 0;
    if ((size_t)n > sizeof buf - 2) n = (int)sizeof buf - 2;   /* cut: room for the newline */
    if (n == 0 || buf[n - 1] != '\n') buf[n++] = '\n';
    mutexLock(&g_lock);
    FILE *f = atomic_load(&g_nx_log);   /* again under the lock: nx_log_close may have taken it meanwhile */
    if (f) {
        fwrite(buf, 1, (size_t)n, f);
        write_out(f);
    }
    mutexUnlock(&g_lock);
}

void nx_logf(const char *fmt, ...)
{
    if (!atomic_load(&g_nx_log)) return;
    va_list ap;
    va_start(ap, fmt);
    put_line(fmt, ap);
    va_end(ap);
    if (!nx_log_in_play()) sync_nx();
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
        if (sync) write_out(f);
        else g_left = 1;
    }
    mutexUnlock(&g_lock);
    if (sync && !nx_log_in_play()) sync_nx();
}

/* ff7.log's two streams (one file: stderr is dup2'd onto stdout's fd), written and fsynced. stderr first: nearly all of
 * ff7.log comes through it, so a sync's stdout lines follow the stderr lines before it. */
static void sync_stdio(void)
{
    fflush(stderr);
    fflush(stdout);
    if (g_ff7_fd >= 0) sync_grown(g_ff7_fd, &g_ff7_at);
}

void nx_log_sync_game(void)
{
    sync_stdio();
    if (!&app_log || !app_log) return;
    fflush(app_log);
    sync_grown(fileno(app_log), &g_app_at);
}

void nx_log_sync_all(void)
{
    mutexLock(&g_lock);
    FILE *f = atomic_load(&g_nx_log);
    if (f && g_left) write_out(f);
    mutexUnlock(&g_lock);
    sync_nx();
    nx_log_sync_game();
}

void nx_log_flush_debug(uint64_t now, uint64_t freq)
{
#ifdef __SWITCH2__
    static uint64_t last;
    if (!&g_ff7_trail_on || !g_ff7_trail_on || now - last < freq / 5) return;
    last = now;
    fflush(stderr);
    fflush(stdout);
#else
    (void)now, (void)freq;
#endif
}

void nx_log_flush_stdio_nowait(void)
{
    FILE *const streams[3] = { stderr, stdout, &app_log ? app_log : NULL };
    for (int i = 0; i < 3; i++) {
        if (!streams[i]) continue;
        if (ftrylockfile(streams[i]) != 0) continue;   /* another thread is inside it: not waited for */
        fflush(streams[i]);   /* the lock is recursive: fflush takes it again */
        funlockfile(streams[i]);
    }
    if (g_ff7_fd >= 0) fsync(g_ff7_fd);   /* not fileno(stdout): newlib's fileno takes the FILE's lock */
    if (atomic_load(&g_app_fd) >= 0) fsync(atomic_load(&g_app_fd));
}

/* The game NRO's exit decision (src/nx/nx_exit.c, M2-R32): how the process ends, logged while the log is still open.
 * A weak reference: the other NROs have none. */
extern void nx_exit_decide_at_log_close(void) __attribute__((weak));

/* a line of the close's own: written, not synced (the close syncs, and waits only so long for another thread's sync) */
static void close_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void close_line(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    put_line(fmt, ap);
    va_end(ap);
}

/* Closes the logs and removes the marker; safe to call twice, from two threads at once. Also the atexit handler (the
 * first registered, so the last to run). */
void nx_log_close(void)
{
    nx_log_play(0);
    if (nx_exit_decide_at_log_close) nx_exit_decide_at_log_close();
    if (atomic_load(&g_nx_log)) close_line("nx: exit (logs closed, marker removed)");
    /* a sync in progress and the lock, but never forever: a logger stuck in fsync must not stop the watchdog that ends the
     * process. After ~500 ms the file is left open (the process is ending), the marker still goes. */
    int synced = 0, locked = 0;
    for (int i = 0; i < 50; i++) {
        if (!synced) synced = mutexTryLock(&g_sync_lock);
        if (synced && (locked = mutexTryLock(&g_lock))) break;
        svcSleepThread(10 * 1000 * 1000);
    }
    FILE *f = atomic_exchange(&g_nx_log, NULL);   /* nx_logf is a no-op from here: the line below goes to the FILE */
    if (f) {
        if (locked) {
            sync_file(f);
            fclose(f);
        } else {
            /* the holder is stuck: write straight to the file (no lock) and leave it open */
            fprintf(f, "nx: log close: %s for 500 ms; the file is left open\n",
                    synced ? "the log lock was held" : "a sync of the log was in progress");
            sync_file(f);
        }
    }
    if (locked) mutexUnlock(&g_lock);
    if (synced) mutexUnlock(&g_sync_lock);
    sync_stdio();   /* ff7.log's buffered lines; newlib's exit flushes stdio again after the atexit handlers */
    if (atomic_exchange(&g_marker, 0)) unlink(NX_LOG_DIR "/running");
}

int64_t nx_log_prev_boot_time(void) { return g_prev_boot; }
int nx_log_prev_unclean(void) { return g_prev_unclean; }

int nx_log_prev_wrote_ff7log(void) { return g_prev_ff7log; }
int nx_log_prev_exception(void) { return g_prev_exception; }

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

/* nx.log is opened to append, so it grows for as long as the card is used: one over NX_LOG_KEEP is kept as nx.prev.log
 * and a new one begins. The nx.prev.log before goes only once that is done (Horizon's rename does not overwrite, so it steps
 * aside first). *mb gets the size. Returns 0: nothing to do, 1: kept, -1: it could not be renamed (errno; it grows on). */
static int keep_long_log(unsigned *mb)
{
    struct stat st;
    if (stat(NX_LOG_DIR "/nx.log", &st) != 0 || st.st_size <= (off_t)NX_LOG_KEEP) return 0;
    *mb = (unsigned)(st.st_size >> 20);
    static const char now[] = NX_LOG_DIR "/nx.log", prev[] = NX_LOG_DIR "/nx.prev.log", aside[] = NX_LOG_DIR "/nx.prev2.log";
    const int had = access(prev, F_OK) == 0;
    if (had) {
        unlink(aside);
        if (rename(prev, aside) != 0) return -1;
    }
    if (rename(now, prev) != 0) {
        const int e = errno;
        if (had) rename(aside, prev);
        errno = e;
        return -1;
    }
    unlink(aside);   /* also one that a start cut short here left */
    return 1;
}

/* whether the run before this one ended in the exception handler or an abort; before this start renames or writes nx.log */
static int prev_exception(void)
{
    static char tail[16 * 1024];   /* the threads that still ran may have logged a little after the handler's line */
    FILE *f = fopen(NX_LOG_DIR "/nx.log", "rb");
    if (!f) return 0;
    if (fseek(f, -(long)(sizeof tail - 1), SEEK_END) != 0) rewind(f);   /* shorter than that: all of it */
    const size_t n = fread(tail, 1, sizeof tail - 1, f);
    fclose(f);
    for (size_t i = 0; i < n; i++)
        if (!tail[i]) tail[i] = ' ';   /* a power cut can leave zeros */
    tail[n] = 0;
    return nx_log_tail_exception(tail);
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
        g_prev_exception = prev_exception();
    }
    /* A trail.txt after a clean end: of a run that ended without its teardown, which removes it (an abort off the main thread).
     * Set aside in one rename (Horizon's does not overwrite), or a later crash without the trail would keep it as its own
     * (nx_startup.c) */
    int trail = 0;
    if (!stale && access(NX_LOG_DIR "/trail.txt", F_OK) == 0) {
        unlink(NX_LOG_DIR "/trail.abort.txt");
        trail = rename(NX_LOG_DIR "/trail.txt", NX_LOG_DIR "/trail.abort.txt") == 0 ? 1 : -1;
    }
    const int trail_errno = errno;
    unsigned kept_mb = 0;
    const int kept = keep_long_log(&kept_mb);
    const int kept_errno = errno;
    FILE *f = fopen(NX_LOG_DIR "/nx.log", "a");
    if (f) g_nx_fd = fileno(f);
    g_nx_log = f;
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
    if (trail > 0) nx_logf("nx: a trail.txt of a run that ended without its teardown (an abort): kept as trail.abort.txt");
    if (trail < 0) nx_logf("nx: a trail.txt of a run that ended without its teardown could not be renamed (errno %d): left there", trail_errno);
    if (kept > 0) nx_logf("nx: nx.log had %u MB: the runs before this one are in nx.prev.log", kept_mb);
    if (kept < 0) nx_logf("nx: nx.log has %u MB and could not be renamed to nx.prev.log (errno %d): it goes on", kept_mb, kept_errno);
    return stale;
}

/* ff7.log's stdio buffers. Fully buffered, so a print on the game thread is a memory copy: unbuffered, each of
 * boosters.cpp's 10 s report lines was a write to the SD card from the game thread, and on Switch 1 one frame took
 * 70-90 ms every 10 s (docs/NX_NOTES.md "The 10 s hitch"). The main thread's pump writes them (nx_log_sync_all: once a
 * second, on Switch 1 every 5 s in play), the exit at nx_log_close; a crash the exception handler does not see can lose what came
 * since. 64 KB each: far more than 5 s of the usual output, so the printing thread writes only if a burst fills one. Two
 * buffers on one fd: between two syncs, stderr's lines come before stdout's (sync_stdio). */
static char g_stdout_buf[64 * 1024];
static char g_stderr_buf[64 * 1024];

#ifdef __SWITCH2__
#define IN_PLAY ""
#else
#define IN_PLAY ", in play every 5 s"
_Static_assert(NX_LOG_PLAY_S == 5, "the line above");
#endif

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
                "thread's sync every second" IN_PLAY, rc, (unsigned)(sizeof g_stderr_buf >> 10));
    else
        nx_logf("nx: stdout -> ff7.log; stderr dup2 FAILED (rc %d, errno %d): stderr is lost", rc, err);
}

int nx_log_stdio_redirected(void) { return g_redirected; }
