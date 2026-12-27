/* src/nx/nx_cardtime.c on the host (tests/nx/freeze_host for libnx and the device table): a made-up card whose calls take a set time.
 * What each thread's calls took per window, the file of the longest, names that go with the file and not with its structure, the
 * mods' files read in place (made-up numbers), the table put back, and threads at work while the main thread reads (tools/test_nx_pure.sh runs that with the thread sanitizer). */
#include "mods.h"
#include "nx_cardtime.h"
#include "nx_perf_sys.h"
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <switch.h>
#include <sys/iosupport.h>

static int g_checks;
static char g_log[4096], g_text[1500];
#define CHECK(c) do { g_checks++; if (!(c)) { printf("FAIL %s:%d: %s\n[%s]\n%s", __FILE__, __LINE__, #c, g_text, g_log); return 1; } } while (0)
#define MS(n) ((uint64_t)(n) * 19200)

static __thread uint64_t t_now;      /* each thread its own clock: a call moves only the caller's */
static __thread uint32_t t_handle;
static __thread uint64_t t_takes;
u64 armGetSystemTick(void) { return t_now; }
Handle threadGetCurHandle(void) { return t_handle; }
Result svcGetThreadId(u64 *id, Handle h) { (void)h; *id = 100 + t_handle; return 0; }
void svcSleepThread(int64_t ns) { (void)ns; }
static ff7_mods_in_place_use g_use;
void ff7_mods_in_place_stats(ff7_mods_in_place_use *u) { *u = g_use; }
int nx_perf_sys_role(uint32_t h) { return h == 1 ? 2 : h == 2 ? 0 : h == 3 ? 3 : -1; }
void nx_logf(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vsnprintf(g_log + strlen(g_log), 1000, fmt, ap); va_end(ap); strcat(g_log, "\n"); }

static int c_open(struct _reent *r, void *at, const char *p, int f, int m) { (void)r; (void)at; (void)f; (void)m; t_now += t_takes; return strstr(p, "missing") ? -1 : 0; }
static int c_close(struct _reent *r, void *at) { (void)r; (void)at; t_now += t_takes; return 0; }
static ssize_t c_write(struct _reent *r, void *at, const char *p, size_t n) { (void)r; (void)at; (void)p; t_now += t_takes; return (ssize_t)n; }
static ssize_t c_read(struct _reent *r, void *at, char *p, size_t n) { (void)at; (void)p; t_now += t_takes; r->_errno = 5; return (ssize_t)n - 1; }
static int c_stat(struct _reent *r, const char *p, struct stat *st) { (void)r; (void)p; (void)st; t_now += t_takes; return 0; }
static int c_sync(struct _reent *r, void *at) { (void)r; (void)at; t_now += t_takes; return -7; }
static off_t c_seek(struct _reent *r, void *at, off_t o, int w) { (void)r; (void)at; (void)w; return o; }
static int g_data;
static const devoptab_t g_other = { .name = "romfs" };
static const devoptab_t g_card = { "sdmc", 64, c_open, c_close, c_write, c_read, c_seek, c_stat, c_sync, &g_data };
const devoptab_t *devoptab_list[4] = { &g_other, NULL, &g_card, NULL };
static int g_find = 2;
int FindDevice(const char *name) { return strcmp(name, "sdmc:") ? -1 : g_find; }

static struct _reent g_r;
static const devoptab_t *dev(void) { return __atomic_load_n(&devoptab_list[2], __ATOMIC_ACQUIRE); }
static void op(uint64_t t) { t_takes = t; }
static const char *text(void) { nx_cardtime_text(g_text, sizeof g_text); return g_text; }

static atomic_int g_go = 1;
static void *worker(void *arg)
{
    t_handle = (uint32_t)(uintptr_t)arg;
    struct _reent r;
    int file;
    char path[64];
    snprintf(path, sizeof path, "sdmc:/ff7-recomp-nx/game/%u", t_handle);
    op(MS(t_handle));
    for (int i = 0; i < 20000 || atomic_load(&g_go); i++) {
        dev()->open_r(&r, &file, path, 0, 0);
        dev()->read_r(&r, &file, NULL, 9);
        dev()->close_r(&r, &file);
    }
    return NULL;
}

int main(int argc, char **argv)
{
    int a, b;
    t_handle = 1;
    if (argc > 1 && !strcmp(argv[1], "threads")) {
        nx_cardtime_start();
        pthread_t th[4];
        for (int i = 0; i < 4; i++) pthread_create(&th[i], NULL, worker, (void *)(uintptr_t)(i + 2));
        int seen = 0;
        for (int k = 0; k < 400; k++) {
            const char *t = text();
            for (const char *p = t; (p = strstr(p, "longest ")); p++) {   /* a thread's own time and file, never another's */
                char kind[8], file[70];
                double ms;
                seen++;
                CHECK(sscanf(p, "longest %7s %lf ms %69s", kind, &ms, file) == 3 && !strncmp(file, "game/", 5) && atoi(file + 5) == (int)ms);
            }
            if (k == 200) nx_cardtime_stop();   /* in the middle of their calls */
        }
        atomic_store(&g_go, 0);
        for (int i = 0; i < 4; i++) pthread_join(th[i], NULL);
        CHECK(seen > 0 && devoptab_list[2] == &g_card);
        printf("test_nx_cardtime threads: ok\n");
        return 0;
    }
    CHECK(!*text());
    g_find = -1;
    nx_cardtime_start();
    CHECK(strstr(g_log, "was not found (-1): its calls are not timed") && devoptab_list[2] == &g_card);
    g_find = 2;
    nx_cardtime_start();
    CHECK(dev() != &g_card && !strcmp(dev()->name, "sdmc") && dev()->structSize == 64 && dev()->deviceData == &g_data && dev()->seek_r == c_seek);
    CHECK(!*text());   /* a window without a call has no line */
    /* results and errno are the card's */
    op(MS(3));
    CHECK(dev()->open_r(&g_r, &a, "sdmc:/ff7-recomp-nx/game/data/field/flevel.lgp", 0, 0) == 0 && dev()->open_r(&g_r, &b, "missing.txt", 0, 0) == -1);
    op(MS(12));
    CHECK(dev()->read_r(&g_r, &a, NULL, 10) == 9 && g_r._errno == 5);
    op(MS(2));
    CHECK(dev()->write_r(&g_r, &a, NULL, 10) == 10 && dev()->fsync_r(&g_r, &a) == -7);
    CHECK(!strcmp(text(), "nx: perf: card: main 5 calls, longest read 12.0 ms game/data/field/flevel.lgp"));
    CHECK(!*text());
    /* each call's own kind and file; stat and the failed open by the name asked for */
    op(MS(40));
    dev()->stat_r(&g_r, "sdmc:/ff7-recomp-nx/modcache/x/6286.ogg", NULL);
    CHECK(!strcmp(text(), "nx: perf: card: main 1 calls, longest stat 40.0 ms modcache/x/6286.ogg"));
    op(MS(5));
    dev()->open_r(&g_r, &b, "missing.txt", 0, 0);
    CHECK(strstr(text(), "longest open 5.0 ms missing.txt"));
    dev()->fsync_r(&g_r, &a);
    CHECK(strstr(text(), "longest fsync 5.0 ms game/data/field/flevel.lgp"));
    /* the structure of a closed file is another file's next */
    dev()->close_r(&g_r, &a);
    CHECK(strstr(text(), "longest close 5.0 ms game/data/field/flevel.lgp"));
    dev()->read_r(&g_r, &a, NULL, 1);
    CHECK(strstr(text(), "longest read 5.0 ms ?"));   /* opened before the timer, or past the table: no name */
    char deep[200];
    snprintf(deep, sizeof deep, "sdmc:/%0120d/end.lgp", 1);
    dev()->open_r(&g_r, &a, deep, 0, 0);
    dev()->read_r(&g_r, &a, NULL, 1);
    CHECK(strlen(strstr(text(), " ms ") + 4) == 63 && strstr(g_text, "1/end.lgp"));   /* a long name: its end */
    dev()->close_r(&g_r, &a);
    text();
    /* more open files than names are kept: no harm */
    static int many[200];
    for (int i = 0; i < 200; i++) dev()->open_r(&g_r, &many[i], "f", 0, 0);
    for (int i = 0; i < 200; i++) dev()->close_r(&g_r, &many[i]);
    CHECK(strstr(text(), "main 400 calls"));
    /* the mods' files read in place: since the last window, whatever the threads did, and said to be no calls of theirs */
    CHECK(!*text());
    g_use = (ff7_mods_in_place_use){ 531, 540, 3u << 19, 12340000 };
    CHECK(!strcmp(text(), "nx: perf: card: mods in place, not among the calls: 531 opens, 540 reads 1.5 MB 12.3 ms"));
    CHECK(!*text());
    g_use.opens++;   /* an open alone does not reach the card */
    dev()->stat_r(&g_r, "f", NULL);
    CHECK(!strcmp(text(), "nx: perf: card: main 1 calls, longest stat 5.0 ms f | mods in place, not among the calls: 1 opens, 0 reads 0.0 MB 0.0 ms"));
    /* a thread without a role by its id, and those past the table counted */
    for (uint32_t h = 50; h < 70; h++) {
        pthread_t th;
        atomic_store(&g_go, 0);
        pthread_create(&th, NULL, worker, (void *)(uintptr_t)h);
        pthread_join(th, NULL);
    }
    g_use.reads += 7;
    CHECK(strstr(text(), "id 150 60000 calls, longest open 50.0 ms game/50 | ") && strstr(g_text, " | 300000 calls of further threads"));
    CHECK(strstr(g_text, " | mods in place, not among the calls: 0 opens, 7 reads 0.0 MB 0.0 ms"));
    /* too little room: the threads are cut, not this */
    for (uint32_t i = 0; i < 2; i++) {
        char small[160];
        g_use.reads++;
        dev()->stat_r(&g_r, i ? deep : "f", NULL);
        CHECK(nx_cardtime_text(small, sizeof small) == (int)strlen(small) && strstr(small, "calls: 0 opens, 1 reads 0.0 MB 0.0 ms") && !strstr(small, "main") == (i == 1));
    }
    nx_cardtime_stop();
    CHECK(devoptab_list[2] == &g_card);
    nx_cardtime_stop();
    printf("test_nx_cardtime: %d checks passed\n", g_checks);
    return 0;
}
