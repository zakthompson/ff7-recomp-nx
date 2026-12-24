/* src/nx/nx_log.c built for the host (tests/nx/nx_log_host/switch.h stands in for libnx): ff7.log's stdio is buffered,
 * so a line printed on the game thread is a memory copy, not a write to the SD card (the Switch 1 10 s hitch,
 * docs/NX_NOTES.md "The 10 s hitch"). The main thread's 1 s nx_log_sync_game writes it, stderr's lines before
 * stdout's; nx_log_close (the last atexit handler) writes what is left; the exception handler's flush never waits for
 * a stream another thread holds. In play (S1c Task 27) the card's sync is the pump's, every 5 s and only for a file with
 * something new; a line of nx.log is written at once all the same, no line waits for another thread's sync, the close waits
 * for a sync in progress, and FFNx.log is a memory copy until the sync or the crash path writes it. Run in a fresh folder under build/test_nx_pure ("sdmc:" is a plain folder there).
 * Its own output goes to the terminal's stdout, saved before the redirect. */
#define NX_LOG_HOST_TEST 1
#include <switch.h>
#include "nx_log.h"
#include <errno.h>
#include <fcntl.h>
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
int ff7r_applog_in_play = 0;
int g_ff7_trail_on = 0;   /* src/host/ff7_trail.c's */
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

/* nx_log.c's fsyncs: counted by file, and one of nx.log's held up while g_hold is set */
static atomic_int g_syncs[3], g_hold, g_holding;   /* nx.log, ff7.log, FFNx.log */
static const char *const g_names[3] = { NX_LOG_DIR "/nx.log", NX_LOG_DIR "/ff7.log", "FFNx.log" };

int test_fsync(int fd)
{
    struct stat a, b;
    if (fstat(fd, &a) != 0) return -1;
    for (int i = 0; i < 3; i++) {
        if (stat(g_names[i], &b) != 0 || a.st_ino != b.st_ino) continue;
        atomic_fetch_add(&g_syncs[i], 1);
        while (i == 0 && atomic_load(&g_hold)) { atomic_store(&g_holding, 1); usleep(1000); }
        atomic_store(&g_holding, 0);
    }
    return fsync(fd);
}

static const char *g_refused = "";   /* nx_log.c's rename of this file is refused */
int test_rename(const char *from, const char *to)
{
    if (!strcmp(from, g_refused)) { errno = EACCES; return -1; }
    if (access(to, F_OK) == 0) { errno = EEXIST; return -1; }
    return rename(from, to);
}

static int syncs(int i) { return atomic_exchange(&g_syncs[i], 0); }
static void no_syncs(void) { for (int i = 0; i < 3; i++) syncs(i); }

/* FFNx's debug_print (patches/ffnx/nx-0037) */
static void ffnx_line(const char *text)
{
    fwrite(text, 1, strlen(text), app_log);
    if (!ff7r_applog_in_play) fflush(app_log);
}

/* Switch 2 (the same file built with __SWITCH2__): no exception handler writes what waits, so play changes nothing there */
#ifdef __SWITCH2__
static int play_checks(void)
{
    CHECK((app_log = fopen("FFNx.log", "wb")) != NULL);
    nx_log_sync_all();
    no_syncs();
    nx_log_play(1);
    CHECK(!nx_log_in_play() && ff7r_applog_in_play == 0);
    nx_logf("a line in play");
    CHECK(syncs(0) == 1);
    nx_log_lines("a window\n", 9, NULL, 0, 1);
    CHECK(syncs(0) == 1);
    ffnx_line("[00000002] in play\n");
    CHECK(strstr(disk_of("FFNx.log"), "in play") != NULL);
    CHECK(!nx_log_sync_due(999, 0, 1000, 0) && nx_log_sync_due(1000, 0, 1000, 0));
    fprintf(stderr, "ff7 in play\n");
    nx_log_sync_all();
    CHECK(syncs(1) == 1 && syncs(2) == 1 && !syncs(0) && strstr(disk(), "ff7 in play"));
    nx_log_sync_all();
    CHECK(!syncs(0) && !syncs(1) && !syncs(2));   /* nothing new: no sync, there too */
    nx_log_close();
    return 0;
}
#else
static void *sync_thread(void *arg) { (void)arg; nx_log_sync_all(); return NULL; }
static void *line_thread(void *arg) { (void)arg; nx_logf("before the close"); return NULL; }
static atomic_int g_closed;
static void *close_thread(void *arg) { (void)arg; nx_log_close(); atomic_store(&g_closed, 1); return NULL; }

/* the play rule: what is synced, and when */
static int play_checks(void)
{
    static char buf[64 * 1024];
    const char *d;
    CHECK((app_log = fopen("FFNx.log", "wb")) != NULL);
    setvbuf(app_log, buf, _IOFBF, sizeof buf);

    /* outside play every line of nx.log is synced as it comes, as before; a sync with nothing new does nothing */
    nx_log_sync_all();
    no_syncs();
    nx_logf("boot line");
    CHECK(syncs(0) == 1);
    nx_log_sync_all();
    nx_log_sync_game();
    CHECK(!syncs(0) && !syncs(1) && !syncs(2));
    ffnx_line("[00000001] boot\n");
    CHECK(strstr(disk_of("FFNx.log"), "boot") != NULL);

    /* in play: written at once (a crash of the process keeps it), synced by the pump's sync, once, and only that file */
    nx_log_sync_all();
    no_syncs();
    /* the pump's clock: every second before play, every 5 s in it, at once after a window's lines */
    CHECK(!nx_log_in_play() && !nx_log_sync_due(999, 0, 1000, 0) && nx_log_sync_due(1000, 0, 1000, 0) && nx_log_sync_due(1, 0, 1000, 1));
    nx_log_play(1);
    CHECK(ff7r_applog_in_play == 1 && nx_log_in_play());
    CHECK(!nx_log_sync_due(4999, 0, 1000, 0) && nx_log_sync_due(5000, 0, 1000, 0) && nx_log_sync_due(1, 0, 1000, 1));
    for (int i = 0; i < 50; i++) nx_logf("play line %d", i);
    nx_log_lines("a window\n", 9, NULL, 0, 1);
    CHECK(!syncs(0) && strstr(disk_of(NX_LOG_DIR "/nx.log"), "play line 49\na window\n"));
    nx_log_sync_all();
    CHECK(syncs(0) == 1 && !syncs(1) && !syncs(2));
    nx_log_sync_all();
    CHECK(!syncs(0) && !syncs(1) && !syncs(2));
    /* lines left in the FILE (the hitch lines) are new too */
    nx_log_lines("left\n", 5, NULL, 0, 0);
    nx_log_sync_all();
    CHECK(syncs(0) == 1 && strstr(disk_of(NX_LOG_DIR "/nx.log"), "left\n"));

    /* FFNx's line stays off the card in play until the sync; ff7.log's as ever; each is synced alone */
    ffnx_line("[00000002] in play\n");
    CHECK(!strstr(disk_of("FFNx.log"), "in play"));
    nx_log_sync_all();
    CHECK(strstr(disk_of("FFNx.log"), "in play") && syncs(2) == 1 && !syncs(0) && !syncs(1));
    fprintf(stderr, "ff7 in play\n");
    nx_log_sync_all();
    CHECK(strstr(disk(), "ff7 in play") && syncs(1) == 1 && !syncs(0) && !syncs(2));
    /* a burst past the buffer reached the file without a sync: that is something new as well */
    for (int i = 0; i < 2000; i++) fprintf(stderr, "[burst in play] line %04d .........................\n", i);
    fflush(stderr);
    nx_log_sync_all();
    CHECK(syncs(1) == 1);

    /* the crash path writes FFNx.log too, and does not wait for a thread inside it */
    ffnx_line("[00000003] before the crash\n");
    nx_log_flush_stdio_nowait();
    CHECK(strstr(disk_of("FFNx.log"), "before the crash") != NULL);

    /* a line of nx.log does not wait for a sync in progress, in play */
    pthread_t a, b;
    nx_logf("to sync");
    atomic_store(&g_hold, 1);
    CHECK(pthread_create(&a, NULL, sync_thread, NULL) == 0);
    while (!atomic_load(&g_holding)) usleep(1000);
    signal(SIGALRM, SIG_DFL);
    alarm(5);
    nx_logf("during the sync");
    alarm(0);
    CHECK(strstr(disk_of(NX_LOG_DIR "/nx.log"), "during the sync\n") != NULL);
    atomic_store(&g_hold, 0);
    pthread_join(a, NULL);
    no_syncs();
    nx_log_sync_all();
    CHECK(syncs(0) == 1);   /* the line that came during the sync is still new */

    /* the end of play: the next line takes what play left with it */
    nx_logf("last of play");
    CHECK(!syncs(0));
    nx_log_play(0);
    CHECK(ff7r_applog_in_play == 0 && !nx_log_in_play());
    CHECK(!nx_log_sync_due(999, 0, 1000, 0) && nx_log_sync_due(1000, 0, 1000, 0));   /* the teardown: every second again */
    nx_logf("first after play");
    CHECK(syncs(0) == 1);
    nx_log_play(1);   /* a pump that had just seen the first frame: too late */
    nx_logf("second after play");
    CHECK(ff7r_applog_in_play == 0 && syncs(0) == 1);

    /* the close waits for a sync in progress (it would close the file under it) */
    atomic_store(&g_hold, 1);
    CHECK(pthread_create(&a, NULL, line_thread, NULL) == 0);
    while (!atomic_load(&g_holding)) usleep(1000);
    CHECK(pthread_create(&b, NULL, close_thread, NULL) == 0);
    usleep(100 * 1000);
    CHECK(!atomic_load(&g_closed));
    atomic_store(&g_hold, 0);
    pthread_join(a, NULL);
    pthread_join(b, NULL);
    d = disk_of(NX_LOG_DIR "/nx.log");
    CHECK(strstr(d, "before the close\n") && strstr(d, "nx: exit (logs closed, marker removed)\n") && !strstr(d, "left open"));

    return 0;
}
#endif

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

/* a start with an nx.log of `size` bytes from the runs before, and an older nx.prev.log */
static long long size_of(const char *path) { struct stat s; return stat(path, &s) == 0 ? (long long)s.st_size : -1; }
/* refuse: 1: the card refuses nx.log's rename; 2: the folder refuses every change; 3: a start before was cut short between the renames */
static int long_log(long long size, int refuse)
{
    CHECK(mkdir(NX_DIR, 0755) == 0 && mkdir(NX_LOG_DIR, 0755) == 0);
    FILE *f = fopen(NX_LOG_DIR "/nx.prev.log", "wb");
    CHECK(f && fputs("the oldest", f) >= 0 && fclose(f) == 0);
    f = fopen(NX_LOG_DIR "/nx.log", "wb");
    CHECK(f && ftruncate(fileno(f), size) == 0 && fclose(f) == 0);
    if (refuse == 1) g_refused = NX_LOG_DIR "/nx.log";
    if (refuse == 2) CHECK(chmod(NX_LOG_DIR, 0555) == 0);
    if (refuse == 3) CHECK(rename(NX_LOG_DIR "/nx.prev.log", NX_LOG_DIR "/nx.prev2.log") == 0);
    nx_log_init();
    nx_logf("nx: a line of this run");
    CHECK(chmod(NX_LOG_DIR, 0755) == 0);
    if (refuse == 1 || refuse == 2) {   /* nothing is lost: both files are there, the long one goes on, and it is said */
        CHECK(!strcmp(disk_of(NX_LOG_DIR "/nx.prev.log"), "the oldest") && size_of(NX_LOG_DIR "/nx.prev2.log") < 0);
        FILE *g = fopen(NX_LOG_DIR "/nx.log", "rb");
        char t[1024] = "";
        CHECK(g && fseek(g, (long)size, SEEK_SET) == 0 && fread(t, 1, sizeof t - 1, g) > 0 && fclose(g) == 0);
        CHECK(strstr(t, "==== nx boot ====") == t && strstr(t, "nx: nx.log has 5 MB and could not be renamed to nx.prev.log (errno 13): it goes on\n"));
        CHECK(strstr(t, "nx: a line of this run\n"));
    } else if (size > (4 << 20)) {
        CHECK(size_of(NX_LOG_DIR "/nx.prev2.log") < 0);
        CHECK(size_of(NX_LOG_DIR "/nx.prev.log") == size);   /* nothing lost of the runs before; the oldest gave way */
        const char *d = disk_of(NX_LOG_DIR "/nx.log");
        const char *boot = strstr(d, "==== nx boot ===="), *said = strstr(d, "nx: nx.log had 5 MB: the runs before this one are in nx.prev.log\n");
        CHECK(boot == d && said > boot && strstr(said, "nx: a line of this run\n"));
    } else {
        CHECK(!strcmp(disk_of(NX_LOG_DIR "/nx.prev.log"), "the oldest") && size_of(NX_LOG_DIR "/nx.log") > size);
    }
    say("test_nx_log_stdio: a log of %lld bytes, case %d: ok\n", size, refuse);
    return 0;
}

/* the trail's file, left on the card by an earlier run */
static int leave_trail(void)
{
    mkdir(NX_DIR, 0755);
    mkdir(NX_LOG_DIR, 0755);
    FILE *f = fopen(NX_LOG_DIR "/trail.txt", "wb");
    return f && fputs("trail #9\n", f) >= 0 && fclose(f) == 0;
}
static int trail_there(void) { return access(NX_LOG_DIR "/trail.txt", F_OK) == 0; }

/* Debug mode's flush: every 200 ms on Switch 2, with the trail on; never on Switch 1 */
static int debug_flush_checks(void)
{
    fprintf(stderr, "[watchdog] a last line\n");
    printf("a last stdout line\n");
    no_syncs();
    nx_log_flush_debug(100000, 1000);
    CHECK(strstr(disk(), "a last line") == NULL);   /* the trail is off */
    g_ff7_trail_on = 1;
    nx_log_flush_debug(200000, 1000);
#ifdef __SWITCH2__
    const char *d = disk(), *e = strstr(d, "a last line"), *o = strstr(d, "a last stdout line");
    CHECK(e && o && e < o);
    fprintf(stderr, "[watchdog] the next line\n");
    nx_log_flush_debug(200199, 1000);
    CHECK(strstr(disk(), "the next line") == NULL);
    nx_log_flush_debug(200200, 1000);
    CHECK(strstr(disk(), "the next line") != NULL);
#else
    CHECK(strstr(disk(), "a last line") == NULL);
#endif
    CHECK(!syncs(0) && !syncs(1) && !syncs(2));   /* written, not synced */
    g_ff7_trail_on = 0;
    return 0;
}

/* a start after a run that left its marker: what the marker and nx.log's end say of it. crash: the exception handler's line is in
 * the last run; size: bytes of nx.log before that run */
static int after_a_run(int crash, long long size)
{
    CHECK(leave_trail());
    FILE *f = fopen(NX_LOG_DIR "/nx.log", "wb");
    CHECK(f && ftruncate(fileno(f), size) == 0 && fseek(f, 0, SEEK_END) == 0);
    fputs("==== nx boot ==== (clock 1)\nnx: EXCEPTION desc 0x101 of an older run\n==== nx boot ==== (clock 2)\nnx: mode game (--play)\n", f);
    if (crash) fputs("nx: EXCEPTION desc 0x101 pc 0x10\n", f);
    CHECK(fclose(f) == 0);
    f = fopen(NX_LOG_DIR "/running", "wb");
    CHECK(f && fputs(crash ? "running 77\nff7.log\n" : "running 77\n", f) >= 0 && fclose(f) == 0);
    CHECK(nx_log_init() == 1);
    CHECK(trail_there());   /* that run's: nx_startup keeps it */
    CHECK(access(NX_LOG_DIR "/trail.abort.txt", F_OK) != 0 && !strstr(disk_of(NX_LOG_DIR "/nx.log"), "trail.abort.txt"));
    CHECK(nx_log_prev_unclean() && nx_log_prev_boot_time() == 77);
    CHECK(nx_log_prev_wrote_ff7log() == crash);
    CHECK(nx_log_prev_exception() == crash);
    CHECK(!strstr(disk_of(NX_LOG_DIR "/running"), "ff7.log"));   /* this run's marker, before the redirect */
    nx_log_redirect_stdio();
    const char *m = disk_of(NX_LOG_DIR "/running");
    CHECK(!strncmp(m, "running ", 8) && strstr(m, "\nff7.log\n"));
    nx_log_close();
    CHECK(size_of(NX_LOG_DIR "/running") < 0);
    say("test_nx_log_stdio: after a run that %s, its nx.log at %lld bytes: ok\n", crash ? "crashed" : "was closed", size);
    return 0;
}

int main(int argc, char **argv)
{
    g_out = dup(STDOUT_FILENO);
    if (g_out < 0 || (argc < 2 || argc > 4) || chdir(argv[1]) != 0 || mkdir("sdmc:", 0755) != 0) {
        fprintf(stderr, "usage: test_nx_log_stdio <empty folder> [bytes of the nx.log before [case] | after|crash <bytes>]\n");
        return 1;
    }
    if (argc > 3 && !strcmp(argv[2], "after")) return after_a_run(0, atoll(argv[3]));
    if (argc > 3 && !strcmp(argv[2], "crash")) return after_a_run(1, atoll(argv[3]));
    if (argc > 2) return long_log(atoll(argv[2]), argc > 3 ? atoi(argv[3]) : 0);
    CHECK(leave_trail());
    FILE *old = fopen(NX_LOG_DIR "/trail.abort.txt", "wb");   /* one set aside before: replaced */
    CHECK(old && fputs("older\n", old) >= 0 && fclose(old) == 0);
    nx_log_init();
    CHECK(!trail_there());   /* the last run ended cleanly: a later crash's start must not keep it as its own */
    CHECK(!strcmp(disk_of(NX_LOG_DIR "/trail.abort.txt"), "trail #9\n"));
    CHECK(strstr(disk_of(NX_LOG_DIR "/nx.log"), "kept as trail.abort.txt"));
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

    if (debug_flush_checks()) return 1;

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
    if (play_checks()) return 1;   /* it ends with nx_log_close */
    d = disk();
    CHECK(strstr(d, "held line") && strstr(d, "held stdout line") && strstr(d, "stdout last") && strstr(d, "stderr last"));

    say("test_nx_log_stdio: ok\n");
    return 0;
}
