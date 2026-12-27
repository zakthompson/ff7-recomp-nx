/* nx_cardtime.c - see nx_cardtime.h. */
#include "nx_cardtime.h"
#include "mods.h"
#include "nx_log.h"
#include "nx_perf_sys.h"
#include <inttypes.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/iosupport.h>
#include <switch.h>

#define FILE_N   64                  /* of a file's name: its end */
#define FILES    96                  /* open files whose name is kept */
#define SLOTS    16                  /* threads */

enum { OPEN, READ, WRITE, CLOSE, STAT, SYNC };
static const char *const k_kind[] = { "open", "read", "write", "close", "stat", "fsync" };

static const devoptab_t *g_real;     /* libnx's entry */
static devoptab_t g_timed;           /* the copy */
static int g_at;                     /* its place in the table */
static atomic_int g_running;

/* the names of the files open now: at is the device's own structure of the file */
static struct { _Atomic(void *) at; char name[FILE_N]; } g_file[FILES];
#define TAKEN ((void *)1)            /* being filled in */

/* a thread's numbers of a window: written by that thread alone, read by the main thread; seq is odd while they change */
enum { V_WINDOW, V_N, V_MAX, V_KIND, V_FILE, V_WORDS = V_FILE + FILE_N / 8 };
typedef struct { atomic_uint seq; _Atomic uint64_t v[V_WORDS]; } bank_t;
static struct { _Atomic uint64_t tid; atomic_uint handle; bank_t b[2]; } g_slot[SLOTS];
static atomic_uint g_slots, g_window = 1;
static atomic_uint g_others;         /* calls of threads past the slots */
static __thread int t_slot;          /* 0 none yet, else the slot + 1 */

/* the end of a path, without the card's folder */
static void name_of(char out[FILE_N], const char *path)
{
    static const char dir[] = NX_DIR "/";
    if (!strncmp(path, dir, sizeof dir - 1)) path += sizeof dir - 1;
    const size_t n = strlen(path);
    if (n >= FILE_N) path += n - (FILE_N - 1);
    memset(out, 0, FILE_N);
    memcpy(out, path, strlen(path));
}

static int file_find(void *at)
{
    for (int i = 0; i < FILES; i++) if (atomic_load_explicit(&g_file[i].at, memory_order_acquire) == at) return i;
    return -1;
}

static void file_opened(void *at, const char *path)
{
    for (int i = 0; i < FILES; i++) {
        void *none = NULL;
        if (!atomic_compare_exchange_strong(&g_file[i].at, &none, TAKEN)) continue;
        name_of(g_file[i].name, path);
        atomic_store_explicit(&g_file[i].at, at, memory_order_release);
        return;
    }
}

/* a call of the calling thread has ended; name: FILE_N bytes, or NULL: the file at's */
static void done(int kind, uint64_t t0, void *at, const char *name)
{
    const uint64_t took = armGetSystemTick() - t0;
    if (!t_slot) {
        const unsigned s = atomic_fetch_add(&g_slots, 1);
        t_slot = s < SLOTS ? (int)s + 1 : -1;
        if (t_slot > 0) {
            u64 tid = 0;
            svcGetThreadId(&tid, CUR_THREAD_HANDLE);
            atomic_store(&g_slot[s].tid, tid);
            atomic_store(&g_slot[s].handle, threadGetCurHandle());
        }
    }
    if (t_slot < 0) { atomic_fetch_add(&g_others, 1); return; }
    const uint64_t w = atomic_load(&g_window);
    bank_t *b = &g_slot[t_slot - 1].b[w & 1];
#define GET(i) atomic_load_explicit(&b->v[i], memory_order_relaxed)
#define PUT(i, x) atomic_store_explicit(&b->v[i], (x), memory_order_relaxed)
    const unsigned q = atomic_load_explicit(&b->seq, memory_order_relaxed);
    atomic_store_explicit(&b->seq, q + 1, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
    const int first = GET(V_WINDOW) != w;
    PUT(V_WINDOW, w);
    PUT(V_N, first ? 1 : GET(V_N) + 1);
    if (first || took > GET(V_MAX)) {
        uint64_t f[FILE_N / 8] = { 0 };
        const int i = name ? -1 : file_find(at);
        if (name || i >= 0) memcpy(f, name ? name : g_file[i].name, FILE_N);
        PUT(V_MAX, took);
        PUT(V_KIND, (uint64_t)kind);
        for (int k = 0; k < FILE_N / 8; k++) PUT(V_FILE + k, f[k]);
    }
    atomic_store_explicit(&b->seq, q + 2, memory_order_release);
}

static int t_open(struct _reent *r, void *at, const char *path, int flags, int mode)
{
    char name[FILE_N];
    name_of(name, path);
    const uint64_t t0 = armGetSystemTick();
    const int rc = g_real->open_r(r, at, path, flags, mode);
    done(OPEN, t0, at, name);
    if (rc != -1) file_opened(at, path);
    return rc;
}

static int t_close(struct _reent *r, void *at)
{
    /* the name goes first: once the file is closed, its structure may be another one's */
    char name[FILE_N] = "";
    const int i = file_find(at);
    if (i >= 0) {
        memcpy(name, g_file[i].name, FILE_N);
        atomic_store(&g_file[i].at, NULL);
    }
    const uint64_t t0 = armGetSystemTick();
    const int rc = g_real->close_r(r, at);
    done(CLOSE, t0, at, name);
    return rc;
}

static ssize_t t_read(struct _reent *r, void *at, char *p, size_t n)
{
    const uint64_t t0 = armGetSystemTick();
    const ssize_t rc = g_real->read_r(r, at, p, n);
    done(READ, t0, at, NULL);
    return rc;
}

static ssize_t t_write(struct _reent *r, void *at, const char *p, size_t n)
{
    const uint64_t t0 = armGetSystemTick();
    const ssize_t rc = g_real->write_r(r, at, p, n);
    done(WRITE, t0, at, NULL);
    return rc;
}

static int t_stat(struct _reent *r, const char *path, struct stat *st)
{
    char name[FILE_N];
    name_of(name, path);
    const uint64_t t0 = armGetSystemTick();
    const int rc = g_real->stat_r(r, path, st);
    done(STAT, t0, NULL, name);
    return rc;
}

static int t_fsync(struct _reent *r, void *at)
{
    const uint64_t t0 = armGetSystemTick();
    const int rc = g_real->fsync_r(r, at);
    done(SYNC, t0, at, NULL);
    return rc;
}

void nx_cardtime_start(void)
{
    if (g_real) return;   /* once a run */
    g_at = FindDevice("sdmc:");
    const devoptab_t *d = g_at < 0 ? NULL : devoptab_list[g_at];
    if (!d || !d->name || strcmp(d->name, "sdmc") || !d->open_r || !d->close_r || !d->read_r || !d->write_r || !d->stat_r || !d->fsync_r) {
        nx_logf("nx: perf: card: the card's entry in the device table was not found (%d): its calls are not timed", g_at);
        return;
    }
    g_real = d;
    g_timed = *d;   /* its name and its data too: every other call goes to libnx as before */
    g_timed.open_r = t_open;
    g_timed.close_r = t_close;
    g_timed.read_r = t_read;
    g_timed.write_r = t_write;
    g_timed.stat_r = t_stat;
    g_timed.fsync_r = t_fsync;
    __atomic_store_n(&devoptab_list[g_at], &g_timed, __ATOMIC_RELEASE);
    atomic_store(&g_running, 1);
}

void nx_cardtime_stop(void)
{
    if (atomic_exchange(&g_running, 0)) __atomic_store_n(&devoptab_list[g_at], g_real, __ATOMIC_RELEASE);
}

/* the bank of window w of slot s into v; 0: nothing in it */
static int bank_read(int s, unsigned w, uint64_t v[V_WORDS])
{
    bank_t *b = &g_slot[s].b[w & 1];
    for (int tries = 0; tries < 1000; tries++) {
        const unsigned q = atomic_load_explicit(&b->seq, memory_order_acquire);
        if (q & 1) { svcSleepThread(0); continue; }
        for (int i = 0; i < V_WORDS; i++) v[i] = atomic_load_explicit(&b->v[i], memory_order_relaxed);
        atomic_thread_fence(memory_order_acquire);
        if (atomic_load_explicit(&b->seq, memory_order_relaxed) == q) return q && v[V_WINDOW] == w;
    }
    return 0;
}

/* what the window had of mod files read from their archives in place ("" and 0: nothing): requests of the iro: device's own, which
 * newlib's table does not see */
static int mods_text(char *buf, size_t n)
{
    static ff7_mods_in_place_use was;
    ff7_mods_in_place_use u;
    ff7_mods_in_place_stats(&u);
    const unsigned long long opens = u.opens - was.opens, reads = u.reads - was.reads, bytes = u.bytes - was.bytes, ns = u.ns - was.ns;
    was = u;
    buf[0] = 0;
    return opens || reads ? snprintf(buf, n, "mods in place, not among the calls: %llu opens, %llu reads %.1f MB %.1f ms", opens, reads,
                                     bytes / 1048576.0, ns / 1e6) : 0;
}

int nx_cardtime_text(char *buf, size_t n)
{
    static const char *const role[] = { "game", "render", "main", "mixer" };
    if (!g_real || !n) return 0;
    buf[0] = 0;
    char mods[128];
    const size_t m = (size_t)mods_text(mods, sizeof mods), keep = m ? m + 16 : 0;   /* its room, with what goes before it */
    if (keep >= n) return 0;
    n -= keep;
    const unsigned w = atomic_fetch_add(&g_window, 1), slots = atomic_load(&g_slots);
    size_t at = 0;
    for (int s = 0; s < (int)(slots < SLOTS ? slots : SLOTS); s++) {
        uint64_t v[V_WORDS];
        if (!bank_read(s, w, v)) continue;
        char file[FILE_N], who[32], part[160];
        memcpy(file, &v[V_FILE], FILE_N);
        file[FILE_N - 1] = 0;
        const int k = nx_perf_sys_role(atomic_load(&g_slot[s].handle));
        if (k >= 0 && k < 4) snprintf(who, sizeof who, "%s", role[k]);
        else snprintf(who, sizeof who, "id %" PRIu64, atomic_load(&g_slot[s].tid));
        const int r = snprintf(part, sizeof part, "%s%s %u calls, longest %s %.1f ms %s", at ? " | " : "nx: perf: card: ", who, (unsigned)v[V_N],
                               k_kind[v[V_KIND] % 6], armTicksToNs(v[V_MAX]) / 1e6, file[0] ? file : "?");
        if (r < 0 || at + (size_t)r + 1 > n) break;
        memcpy(buf + at, part, (size_t)r + 1);
        at += (size_t)r;
    }
    const unsigned o = atomic_exchange(&g_others, 0);
    if (o && at + 48 < n) at += (size_t)snprintf(buf + at, n - at, "%s%u calls of further threads", at ? " | " : "nx: perf: card: ", o);
    if (m) at += (size_t)snprintf(buf + at, n + keep - at, "%s%s", at ? " | " : "nx: perf: card: ", mods);
    return (int)at;
}
