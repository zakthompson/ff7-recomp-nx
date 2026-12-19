/* src/nx/nx_log.c built for the host (tests/nx/nx_log_host/switch.h stands in for libnx): ff7.log's stdio is buffered,
 * so a line printed on the game thread is a memory copy, not a write to the SD card (the Switch 1 10 s hitch,
 * docs/NX_NOTES.md "The 10 s hitch"). The main thread's 1 s nx_log_sync_game writes it, stderr's lines before
 * stdout's; nx_log_close (the last atexit handler) writes what is left; the exception handler's flush never waits for
 * a stream another thread holds. Run in a fresh folder under build/test_nx_pure ("sdmc:" is a plain folder there).
 * Its own output goes to the terminal's stdout, saved before the redirect. */
#include "nx_log.h"
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* nx_log.c's weak references, which the game NRO resolves (FFNx's FFNx.log, nx_exit.c's exit decision) */
FILE *app_log = NULL;
void nx_exit_decide_at_log_close(void) {}

static int g_out = -1;   /* the terminal */

static void say(const char *fmt, ...)
{
    char text[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    if (write(g_out, text, strlen(text)) < 0) _exit(2);
}

#define CHECK(c) do { if (!(c)) { say("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

/* ff7.log (or nx.log) as the SD card has it now (what reached the file, not what a FILE still buffers) */
static char g_disk[256 * 1024];
static const char *disk_of(const char *path)
{
    g_disk[0] = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return g_disk;
    const size_t n = fread(g_disk, 1, sizeof g_disk - 1, f);
    g_disk[n] = 0;
    fclose(f);
    return g_disk;
}
static const char *disk(void) { return disk_of(NX_LOG_DIR "/ff7.log"); }

static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_c = PTHREAD_COND_INITIALIZER;
static int g_step;   /* 1: the holder has stderr locked; 2: it may let go */

static void wait_step(int s)
{
    pthread_mutex_lock(&g_m);
    while (g_step < s) pthread_cond_wait(&g_c, &g_m);
    pthread_mutex_unlock(&g_m);
}

static void set_step(int s)
{
    pthread_mutex_lock(&g_m);
    g_step = s;
    pthread_cond_broadcast(&g_c);
    pthread_mutex_unlock(&g_m);
}

/* another thread inside both streams (a print, or the main thread's flush) */
static void *hold_both(void *arg)
{
    (void)arg;
    flockfile(stderr);
    flockfile(stdout);
    set_step(1);
    wait_step(2);
    funlockfile(stdout);
    funlockfile(stderr);
    return NULL;
}

/* the no-wait flush blocked on a stream's lock (fileno locks on newlib, and on some hosts) */
static void blocked(int sig)
{
    (void)sig;
    static const char msg[] = "FAIL: nx_log_flush_stdio_nowait waited for a stream another thread holds\n";
    if (write(g_out, msg, sizeof msg - 1) < 0) _exit(3);
    _exit(1);
}

int main(int argc, char **argv)
{
    g_out = dup(STDOUT_FILENO);
    if (g_out < 0 || argc != 2 || chdir(argv[1]) != 0 || mkdir("sdmc:", 0755) != 0) {
        fprintf(stderr, "usage: test_nx_log_stdio <empty folder>\n");
        return 1;
    }
    nx_log_init();
    nx_log_redirect_stdio();
    CHECK(nx_log_stdio_redirected());

    /* a game-thread line (boosters' 10 s report) is not written to the file by the thread that prints it */
    fprintf(stderr, "[boosters] keeping speed: 3 of 600 frames not drawn in the last 10 s, game at 100%% speed\n");
    CHECK(strstr(disk(), "keeping speed") == NULL);
    printf("stdout line one\n");
    CHECK(strstr(disk(), "stdout line one") == NULL);

    /* a burst well past a second's worth (48 KB) still stays in memory: the buffers are large */
    for (int i = 0; i < 1000; i++) fprintf(stderr, "[burst] line %04d .................................\n", i);
    CHECK(strstr(disk(), "[burst]") == NULL);

    /* the main thread's 1 s sync writes both: stderr's lines, then stdout's */
    nx_log_sync_game();
    const char *d = disk();
    const char *e = strstr(d, "keeping speed"), *b = strstr(d, "[burst] line 0999"), *o = strstr(d, "stdout line one");
    CHECK(e && b && o);
    CHECK(e < b && b < o);

    /* the exception handler's flush (nx_initheap.c): writes what it can take at once ... */
    fprintf(stderr, "before the fault\n");
    nx_log_flush_stdio_nowait();
    CHECK(strstr(disk(), "before the fault") != NULL);

    /* ... and does not wait for a stream another thread is inside: neither stream's lock, nor for the fsync */
    fprintf(stderr, "held line\n");
    printf("held stdout line\n");
    pthread_t th;
    CHECK(pthread_create(&th, NULL, hold_both, NULL) == 0);
    wait_step(1);
    signal(SIGALRM, blocked);
    alarm(5);
    nx_log_flush_stdio_nowait();   /* returns: both skipped */
    alarm(0);
    CHECK(strstr(disk(), "held line") == NULL && strstr(disk(), "held stdout line") == NULL);
    set_step(2);
    CHECK(pthread_join(th, NULL) == 0);

    /* nx_log_lines (S1c perf2 fix round 1): a block of lines in two pieces (a ring's wrap, cut mid-line), written as
     * one; unsynced it may wait in the FILE, and the next synced line writes it ahead of that line; a block missing
     * its last newline gets one */
    nx_log_lines("nx: perf: hitch one\nnx: perf: hit", 33, "ch two\n", 7, 0);
    nx_logf("nx: synced after");
    d = disk_of(NX_LOG_DIR "/nx.log");
    const char *h1 = strstr(d, "nx: perf: hitch one\nnx: perf: hitch two\n"), *sa = strstr(d, "nx: synced after\n");
    CHECK(h1 && sa && h1 < sa);
    nx_log_lines("window line\nlast without newline", 32, NULL, 0, 1);
    CHECK(strstr(disk_of(NX_LOG_DIR "/nx.log"), "window line\nlast without newline\n") != NULL);

    /* a clean exit: nx_log_close (the last atexit handler) writes what is left of both */
    printf("stdout last\n");
    fprintf(stderr, "stderr last\n");
    nx_log_close();
    d = disk();
    CHECK(strstr(d, "held line") && strstr(d, "held stdout line") && strstr(d, "stdout last") && strstr(d, "stderr last"));

    say("test_nx_log_stdio: ok\n");
    return 0;
}
