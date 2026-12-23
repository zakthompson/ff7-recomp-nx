/* The OpenGL driver's buffer pool (FF7_GL_BOCACHE, S1c Task 32): src/nx/libdrm_nouveau/source/nouveau.c and
 * src/nx/nx_gl_bocache.c against stand-ins for libnx's nv calls (tests/nx/nv_host) and a small GPU.
 *
 * The GPU here does nothing until it is told to (gpu_run) or waited for. A submission is a list of copies and looks; it runs
 * whole, then its number is reached. What the GPU writes stays in its level 2 cache and reaches memory only at the head of the
 * next submission, over whatever the CPU has written there since: the worst a real one may do. An address that is not mapped
 * when it is used is a fault. The small driver on top does what Mesa 20.1 and pushbuf.c do: a buffer in a command buffer is
 * held by it, gets its fence when it is sent, and an upload's staging buffer is let go when a later send finds the copy done.
 * usage: test_gl_bocache [threads]   (threads: only the threads' part, for the thread sanitizer) */
#include "nouveau.h"
#include "nouveau_drm.h"
#include "private.h"
#include "nx_gl_bocache.h"
#include "ff7_perf.h"
#include "nx_heap.h"
#include "nx_log.h"
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned g_checks, g_bad;
static void check(int ok, int line, const char *what)   /* from any thread */
{
    __atomic_fetch_add(&g_checks, 1, __ATOMIC_RELAXED);
    if (!ok && __atomic_fetch_add(&g_bad, 1, __ATOMIC_RELAXED) < 20) printf("FAILED line %d: %s\n", line, what);
}
#define CHECK(x) check((x) != 0, __LINE__, #x)

/* ---- the lock ---- */
static __thread int t_held;   /* the pool's lock is held by this thread: no call may be made under it */
void mutexLock(Mutex *m) { while (__atomic_exchange_n(m, 1u, __ATOMIC_ACQUIRE)) sched_yield(); t_held++; }
void mutexUnlock(Mutex *m) { t_held--; __atomic_store_n(m, 0u, __ATOMIC_RELEASE); }

/* ---- the heap ---- */
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;   /* the stand-ins' own tables */
#define LOCK() (CHECK(!t_held), pthread_mutex_lock(&g_mu))
#define UNLOCK() pthread_mutex_unlock(&g_mu)
static int g_blocks, g_refuse_mem;   /* g_refuse_mem: so many memaligns fail */
void *t_memalign(size_t align, size_t size)
{
    void *p = NULL;
    LOCK();
    if (g_refuse_mem) g_refuse_mem--;
    else if (posix_memalign(&p, align, size)) p = NULL;
    if (p) { g_blocks++; memset(p, 0xEE, size); }   /* the heap's memory is not clean */
    UNLOCK();
    return p;
}
void t_free(void *p) { free(p); }
static uint64_t g_heap_free = 1400ull << 20;
static int g_heap_asked;
uint64_t nx_heap_free_at_least(uint64_t enough) { (void)enough; CHECK(!t_held); __atomic_fetch_add(&g_heap_asked, 1, __ATOMIC_RELAXED); return g_heap_free; }

/* ---- the log and the probes ---- */
static char g_log[8192];
void nx_logf(const char *fmt, ...)
{
    CHECK(!t_held);
    LOCK();
    const size_t at = strlen(g_log);
    va_list ap;
    va_start(ap, fmt);
    if (at + 600 < sizeof g_log) { vsnprintf(g_log + at, 598, fmt, ap); strcat(g_log, "\n"); }
    va_end(ap);
    UNLOCK();
}
static int log_count(const char *what)
{
    int n = 0;
    for (const char *p = g_log; (p = strstr(p, what)); p++) n++;
    return n;
}
static int g_perf[FF7R_PERF_BO_KINDS];
uint64_t ff7r_perf_bo_begin(void) { return 1; }
void ff7r_perf_bo(int kind, uint64_t t0, uint64_t bytes) { CHECK(t0 == 1); (void)bytes; __atomic_fetch_add(&g_perf[kind], 1, __ATOMIC_RELAXED); }

/* ---- the nv service ---- */
typedef struct { u8 *at; u32 len; u8 *data; } dirty_t;                           /* the GPU's level 2 cache: written, not in memory yet */
static dirty_t g_l2[64];
static int g_l2_n;
#define BOS 20000
typedef struct { void *cpu; u32 size; int uncached; u32 refs; } map_t;           /* by handle */
typedef struct { u32 handle; int live; } va_t;                                   /* by address / 1 GB, so no two are near */
static map_t g_map[BOS];
static va_t g_va[BOS * 4];
static u32 g_nmap = 1, g_nva = 1;
static int g_live_maps, g_live_vas, g_uncached, g_as_open, g_refuse_map, g_ioctls, g_waits, g_polls, g_opened;
static char g_calls[256];                                                        /* one letter a call */
static void call(char c) { g_ioctls++; const size_t n = strlen(g_calls); if (n + 1 < sizeof g_calls) g_calls[n] = c, g_calls[n + 1] = 0; }

Result nvInitialize(void) { g_opened++; return 0; }
void nvExit(void) { g_opened--; }
Result nvFenceInit(void) { g_opened++; return 0; }
void nvFenceExit(void) { g_opened--; }
Result nvMapInit(void) { g_opened++; return 0; }
void nvMapExit(void) { g_opened--; CHECK(g_live_maps == 0); }
Result nvGpuInit(void) { g_opened++; return 0; }
void nvGpuExit(void) { g_opened--; }
const nvioctl_gpu_characteristics *nvGpuGetCharacteristics(void) { static const nvioctl_gpu_characteristics c = { 0x120, 0x20000 }; return &c; }
Result nvAddressSpaceCreate(NvAddressSpace *a, u32 page_size) { a->has_init = true; a->page_size = page_size; g_as_open = 1; return 0; }
void nvAddressSpaceClose(NvAddressSpace *a)
{
    CHECK(g_as_open && g_live_vas == 0 && g_uncached == 0);   /* every buffer went before the address space */
    a->has_init = false;
    g_as_open = 0;
}
Result nvMapCreate(NvMap *m, void *cpu, u32 size, u32 align, NvKind kind, bool cacheable)
{
    LOCK();
    call('C');
    CHECK(size && !(size & 0xfff) && align >= 0x1000 && !cacheable);
    if (g_refuse_map) { g_refuse_map--; UNLOCK(); return 0x35c; }
    u32 h = g_nmap;
    if (g_nmap < BOS - 1) g_nmap++;
    else for (h = 1; g_map[h].refs; h++) { }
    g_map[h] = (map_t){ cpu, size, 1, 1 };
    g_live_maps++, g_uncached++;
    *m = (NvMap){ h, h + 100000, size, cpu, kind, true, false };
    UNLOCK();
    return 0;
}
Result nvMapLoadRemote(NvMap *m, u32 id)
{
    LOCK();
    call('L');
    const u32 h = id - 100000;
    g_map[h].refs++;
    *m = (NvMap){ h, id, g_map[h].size, NULL, NvKind_Generic_16BX2, true, false };
    UNLOCK();
    return 0;
}
void nvMapClose(NvMap *m)
{
    if (!m->has_init) return;
    LOCK();
    call('X');
    CHECK(g_map[m->handle].refs > 0);
    if (m->cpu_addr) { CHECK(g_map[m->handle].uncached); g_map[m->handle].uncached = 0; g_uncached--; }
    if (!--g_map[m->handle].refs) g_live_maps--;
    m->has_init = false;
    UNLOCK();
}
Result nvAddressSpaceMap(NvAddressSpace *a, u32 handle, bool gpu_cacheable, NvKind kind, iova_t *out)
{
    LOCK();
    call('M');
    (void)gpu_cacheable, (void)kind;
    CHECK(a->has_init);
    u32 v = g_nva;
    if (g_nva < BOS * 4 - 1) g_nva++;
    else for (v = 1; g_va[v].live; v++) { }
    g_va[v] = (va_t){ handle, 1 };
    g_live_vas++;
    *out = (u64)v << 30;
    UNLOCK();
    return 0;
}
Result nvAddressSpaceUnmap(NvAddressSpace *a, iova_t iova)
{
    LOCK();
    call('U');
    CHECK(a->has_init && g_va[iova >> 30].live);
    /* the kernel writes the cache back and empties it here: the library's own way is safe */
    const map_t *m = &g_map[g_va[iova >> 30].handle];
    for (int i = 0; i < g_l2_n; i++)
        if (g_l2[i].at >= (u8 *)m->cpu && g_l2[i].at < (u8 *)m->cpu + m->size) { memcpy(g_l2[i].at, g_l2[i].data, g_l2[i].len); g_l2[i].at = NULL; }
    g_va[iova >> 30].live = 0;
    g_live_vas--;
    UNLOCK();
    return 0;
}

/* ---- the GPU ---- */
#define CHANNEL 7u
enum { OP_COPY, OP_LOOK, OP_FILL };
typedef struct { int kind; u64 dst, src; u32 len; u8 want; } op_t;      /* LOOK: src holds len bytes of want; FILL: dst with want */
typedef struct { op_t op[64]; int n; u32 value; } sub_t;
static sub_t *g_sub[4096];                                              /* sent and not run: a ring */
static u32 g_sub_first, g_sub_n;
static u32 g_hw, g_sent;                                                /* the counter; the last number given out */
static int g_faults, g_wrong;

static u8 *gpu_at(u64 iova, u32 len)
{
    const va_t *v = &g_va[iova >> 30];
    if (!v->live || (iova & 0x3fffffff) + len > g_map[v->handle].size) { g_faults++; return NULL; }
    return (u8 *)g_map[v->handle].cpu + (iova & 0x3fffffff);
}
static void l2_flush(void)
{
    for (int i = 0; i < g_l2_n; i++) { if (g_l2[i].at) memcpy(g_l2[i].at, g_l2[i].data, g_l2[i].len); free(g_l2[i].data); }
    g_l2_n = 0;
}
static u8 l2_byte(const u8 *p)   /* what the GPU sees at p */
{
    u8 b = *p;
    for (int i = 0; i < g_l2_n; i++) if (g_l2[i].at && p >= g_l2[i].at && p < g_l2[i].at + g_l2[i].len) b = g_l2[i].data[p - g_l2[i].at];
    return b;
}
static void l2_write(u8 *at, u32 len, u8 *data)
{
    if (g_l2_n == 64) l2_flush();
    g_l2[g_l2_n++] = (dirty_t){ at, len, data };
}
static void gpu_run_one(void)
{
    sub_t *s = g_sub[g_sub_first];
    g_sub_first = (g_sub_first + 1) % 4096, g_sub_n--;
    l2_flush();
    for (int i = 0; i < s->n; i++) {
        const op_t *o = &s->op[i];
        if (o->kind == OP_LOOK) {
            const u8 *p = gpu_at(o->src, o->len);
            for (u32 k = 0; p && k < o->len; k += k < 64 ? 1 : 61) if (l2_byte(p + k) != o->want) { g_wrong++; break; }
            continue;
        }
        const u8 *src = o->kind == OP_COPY ? gpu_at(o->src, o->len) : NULL;
        u8 *dst = gpu_at(o->dst, o->len);
        if (!dst || (o->kind == OP_COPY && !src)) continue;
        u8 *d = malloc(o->len);
        for (u32 k = 0; k < o->len; k++) d[k] = src ? l2_byte(src + k) : o->want;
        l2_write(dst, o->len, d);
    }
    g_hw = s->value;
    free(s);
}
static void gpu_run(int n) { pthread_mutex_lock(&g_mu); while (n-- > 0 && g_sub_n) gpu_run_one(); pthread_mutex_unlock(&g_mu); }
static int g_early;                /* so many waits return at once, as over libnx's shared event when it is still signalled */
Result nvFenceWait(NvFence *f, s32 timeout_us)
{
    LOCK();
    call('W');
    g_waits++;
    CHECK(timeout_us < 0 && (f->id == CHANNEL || f->id == CHANNEL + 1));   /* the library's waits only */
    CHECK((s32)(g_sent - f->value) >= 0);            /* a number nobody has sent is waited for: for ever */
    if (g_early) g_early--;
    else while ((s32)(g_hw - f->value) < 0 && g_sub_n) gpu_run_one();
    UNLOCK();
    return 0;
}
/* the counter moves when a submission has run whole (gpu_run_one), never before */
static int g_refuse_read;          /* so many readings fail */
static u32 g_ahead;                /* not 0: what is read is past the last submission by so much */
u32 nvFenceGetFd(void) { CHECK(g_opened == 4); return 77; }
Result nvioctlNvhostCtrl_SyncptRead(u32 fd, u32 id, u32 *out)
{
    LOCK();
    call('r');
    g_polls++;
    CHECK(fd == 77 && id == CHANNEL);
    const Result r = g_refuse_read ? 0x35c : 0;
    if (r) g_refuse_read--;
    else *out = g_ahead ? g_sent + g_ahead : g_hw;
    UNLOCK();
    return r;
}

/* ---- the driver on top ---- */
static struct nouveau_drm *g_drm;
static struct nouveau_device *g_dev;
static struct nouveau_client *g_cli;
static struct { struct nouveau_bo *bo[128]; int n; sub_t *s; struct nouveau_bo *late[64]; int nlate; } g_push;
static struct { struct nouveau_bo *bo; u32 value; } g_work[4096];   /* staging buffers waiting for their copy */
static int g_nwork;
void cli_map_free(struct nouveau_client *c) { (void)c; }
static void kick(void);
struct nouveau_pushbuf *cli_push_get(struct nouveau_client *c, struct nouveau_bo *bo)
{
    if (c) for (int i = 0; i < g_push.n; i++) if (g_push.bo[i] == bo) { static struct nouveau_pushbuf p; p.channel = (void *)&p; return &p; }
    return NULL;
}
int nouveau_pushbuf_kick(struct nouveau_pushbuf *p, struct nouveau_object *chan) { (void)p, (void)chan; kick(); return 0; }

static void use(struct nouveau_bo *bo)
{
    for (int i = 0; i < g_push.n; i++) if (g_push.bo[i] == bo) return;
    struct nouveau_bo *ref = NULL;
    nouveau_bo_ref(bo, &ref);
    g_push.bo[g_push.n++] = ref;
}
static void op(op_t o)
{
    if (!g_push.s) g_push.s = calloc(1, sizeof(sub_t));
    g_push.s->op[g_push.s->n++] = o;
    if (g_push.s->n == 64 || g_push.n > 120) kick();
}
static u32 g_channel = CHANNEL;
static struct nouveau_bo *g_cmd;   /* pushbuf.c's own buffer: every submission holds it */
static void kick(void)
{
    use(g_cmd);
    if (!g_push.s) g_push.s = calloc(1, sizeof(sub_t));
    /* Mesa's kick_notify, before the send: the copies found done let their buffers go */
    int k = 0;
    for (int i = 0; i < g_nwork; i++) {
        if ((s32)(__atomic_load_n(&g_hw, __ATOMIC_RELAXED) - g_work[i].value) >= 0) nouveau_bo_ref(NULL, &g_work[i].bo);
        else g_work[k++] = g_work[i];
    }
    g_nwork = k;
    pthread_mutex_lock(&g_mu);
    if (g_sub_n >= 4000) gpu_run_one();
    g_push.s->value = ++g_sent;
    g_sub[(g_sub_first + g_sub_n++) % 4096] = g_push.s;
    pthread_mutex_unlock(&g_mu);
    g_push.s = NULL;
    for (int i = 0; i < g_push.nlate; i++) { g_work[g_nwork].bo = g_push.late[i]; g_work[g_nwork++].value = g_sent; }
    g_push.nlate = 0;
    const int n = g_push.n;
    g_push.n = 0;
    for (int i = 0; i < n; i++) {
        struct nouveau_bo_priv *p = nouveau_bo(g_push.bo[i]);
        p->fence = (NvFence){ g_channel, g_sent };
        p->access |= NOUVEAU_BO_RDWR;
    }
    for (int i = 0; i < n; i++) nouveau_bo_ref(NULL, &g_push.bo[i]);
}
/* how nvc0 asks: a texture's storage, a transfer's staging buffer */
#define TEX (NOUVEAU_BO_GART | NOUVEAU_BO_NOSNOOP)
#define STG (NOUVEAU_BO_GART | NOUVEAU_BO_MAP)
static struct nouveau_bo *make(u32 flags, u64 size, int kind)   /* kind -1: no layout */
{
    static const union nouveau_bo_config none;
    union nouveau_bo_config c;
    memset(&c, 0, sizeof c);
    static __thread u32 tile;
    c.nvc0.memtype = (u32)kind, c.nvc0.tile_mode = tile = (tile + 0x10) & 0x70;   /* another one each time */
    struct nouveau_bo *bo = NULL;
    const int r = nouveau_bo_new(g_dev, flags, kind < 0 ? 0 : 4096, size, kind < 0 ? NULL : &c, &bo);
    if (!r) CHECK(bo->map == NULL && bo->flags == flags && bo->size == ((size + 0xfff) & ~0xfffull) && bo->device == g_dev &&
                  !memcmp(&bo->config, kind < 0 ? &none : &c, sizeof c) && nouveau_bo(bo)->access == 0 &&
                  nouveau_bo(bo)->refcnt.atomic == 1 && nouveau_bo(bo)->fence.id == UINT32_MAX);
    return r ? NULL : bo;
}
static struct nouveau_bo *tex(u64 size) { return make(TEX, size, 0xfe); }
static struct nouveau_bo *stg(u64 size) { return make(STG, size, -1); }
static void drop(struct nouveau_bo *bo) { nouveau_bo_ref(NULL, &bo); }
static void upload(struct nouveau_bo *t, u8 v)
{
    struct nouveau_bo *s = stg(t->size);
    CHECK(nouveau_bo_map(s, NOUVEAU_BO_WR, g_cli) == 0 && s->map);
    memset(s->map, v, s->size);
    use(s), use(t);
    g_push.late[g_push.nlate++] = s;
    op((op_t){ OP_COPY, t->offset, s->offset, (u32)t->size, 0 });
}
static void look(struct nouveau_bo *t, u8 v) { use(t); op((op_t){ OP_LOOK, 0, t->offset, (u32)t->size, v }); }

static int g_live0, g_strange;   /* g_strange: this test makes the counter fail, or reads it from another thread than the sender's */
#define LIVE (g_live_vas - g_live0)   /* the buffers there are, the command buffer's own not counted */
static void open_dev(int knob)
{
    nx_gl_bocache = knob;
    CHECK(nouveau_drm_new(0, &g_drm) == 0 && nouveau_device_new(&g_drm->client, 0, NULL, 0, &g_dev) == 0 && nouveau_client_new(g_dev, &g_cli) == 0);
    CHECK((g_cmd = make(NOUVEAU_BO_GART, 512 * 1024, -1)) != NULL);
    g_live0 = g_live_vas;
    g_log[0] = 0, g_calls[0] = 0;
    memset(g_perf, 0, sizeof g_perf);
    g_waits = g_polls = g_ioctls = g_heap_asked = 0;
}
static void close_dev(void)
{
    kick();
    gpu_run(1 << 30);
    kick();   /* the last staging buffers */
    gpu_run(1 << 30);
    CHECK(g_nwork == 0);
    drop(g_cmd);
    nouveau_client_del(&g_cli);
    nouveau_device_del(&g_dev);
    nouveau_drm_del(&g_drm);
    CHECK(g_live_maps == 0 && g_live_vas == 0 && g_uncached == 0 && !g_as_open && g_opened == 0);
    CHECK(g_faults == 0 && g_wrong == 0);
    CHECK(g_strange || !log_count("the GPU's counter"));
    l2_flush();
}
#define HITS g_perf[FF7R_PERF_BO_HIT]
#define MADE g_perf[FF7R_PERF_BO_MISS]

/* ---- the tests ---- */
static void test_off(void)
{
    open_dev(0);
    struct nouveau_bo *t = tex(8192);
    upload(t, 1);
    kick(), gpu_run(1), kick(), gpu_run(1);
    drop(t);
    /* the library's calls, in its order: make, make; the staging buffer's wait, unmap, close; the texture's */
    CHECK(!strcmp(g_calls, "CMCMWUXWUX"));
    drop(stg(4096)), drop(stg(4096));
    CHECK(!strcmp(g_calls, "CMCMWUXWUX" "CMUX" "CMUX") && HITS == 0 && MADE == 4 && g_perf[FF7R_PERF_BO_DEL] == 4);
    close_dev();
    CHECK(g_log[0] == 0 && g_heap_asked == 0);
}

static void test_when(void)
{
    open_dev(1);
    struct nouveau_bo *a = stg(4096), *b, *t = tex(4096);
    const u64 at = a->offset;
    CHECK(nouveau_bo_map(a, NOUVEAU_BO_WR, g_cli) == 0);
    use(a), use(t);
    op((op_t){ OP_COPY, t->offset, a->offset, 4096, 0 });
    drop(a);                                     /* the command buffer still holds it */
    b = stg(4096);
    CHECK(b->offset != at);
    drop(b), drop(stg(4096));                    /* never used: they wait for a submission too, for nothing has been sent */
    kick();                                      /* N sent */
    CHECK(HITS == 0);
    g_polls = 0;
    a = stg(4096);
    CHECK(a->offset != at && g_polls == 0);      /* N + 1 is not under way: nobody is asked */
    gpu_run(1);
    b = stg(4096);
    CHECK(b->offset != at && g_polls == 0);      /* N has passed: not enough, the cache is not written back yet */
    kick();                                      /* N + 1 sent */
    struct nouveau_bo *c = stg(4096);
    CHECK(c->offset != at && g_polls == 1);      /* asked once, not passed */
    gpu_run(1);
    struct nouveau_bo *d = stg(4096);
    CHECK(d->offset == at && g_polls == 2 && g_waits == 0 && HITS == 1);
    drop(a), drop(b), drop(c), drop(d), drop(t);
    close_dev();
    CHECK(log_count("the driver closes") == 1);
}

/* the oldest first, another size, kind or flag never, one question for a whole submission */
static void test_match(void)
{
    open_dev(1);
    struct nouveau_bo *s[6];
    u64 at[6];
    kick(), gpu_run(1);
    for (int i = 0; i < 6; i++) { s[i] = stg(4096); at[i] = s[i]->offset; use(s[i]); }
    for (int i = 0; i < 6; i++) drop(s[i]);
    kick(), kick(), gpu_run(2);
    g_polls = 0;
    struct nouveau_bo *o[5] = { stg(8192), tex(4096), make(TEX, 4096, 0), make(NOUVEAU_BO_GART, 4096, -1), make(STG | NOUVEAU_BO_COHERENT, 4096, -1) };
    CHECK(HITS == 0 && g_polls == 0);
    for (int i = 0; i < 5; i++) drop(o[i]);
    for (int i = 0; i < 6; i++) { s[i] = stg(100 + i); CHECK(s[i]->offset == at[i]); }
    CHECK(HITS == 6 && g_polls == 1);
    for (int i = 0; i < 6; i++) drop(s[i]);
    close_dev();
}

/* only the counter says what has passed */
static struct nouveau_bo *pending(u64 *at)   /* one that has to wait for the submission sent last */
{
    struct nouveau_bo *a = stg(4096);
    *at = a->offset;
    use(a), kick();
    return a;
}
static void test_counter(void)
{
    open_dev(1);
    kick(), gpu_run(1);
    u64 at;
    struct nouveau_bo *a = pending(&at), *b = stg(8192), *c, *d;
    use(b), kick();
    drop(a);
    g_early = 1;
    CHECK(nouveau_bo_wait(b, NOUVEAU_BO_WR, g_cli) == 0 && !g_early);   /* the library believes it; the GPU has not begun */
    c = stg(4096);
    CHECK(c->offset != at && g_polls == 1);
    gpu_run(1);
    d = stg(4096);
    CHECK(d->offset != at && g_polls == 2);      /* one submission early */
    drop(c), c = d;
    gpu_run(1);
    d = stg(4096);
    CHECK(d->offset == at && g_polls == 3);
    drop(b), drop(c), drop(d), kick(), kick(), gpu_run(2), drop(stg(4096));
    /* a reading that fails, and one that cannot be: no buffer, one line each; then it goes on */
    g_strange = 1;
    for (int i = 0; i < 2; i++) {
        a = pending(&at), kick(), gpu_run(2), drop(a);
        const int before = HITS;
        if (i) g_ahead = 3;
        else g_refuse_read = 2;
        struct nouveau_bo *n[8];
        for (int k = 0; k < 8; k++) n[k] = NULL;
        for (int k = 0; k < 2; k++) { n[k] = make(STG, 12288, -1); use(n[k]); }
        kick(), kick();
        for (int k = 0; k < 2; k++) drop(n[k]);
        g_refuse_read = i ? 0 : 2;
        for (int k = 0; k < 2; k++) n[k] = stg(12288);
        CHECK(HITS == before);
        g_ahead = i ? 0u - g_sent - 1u : 0;      /* 0xffffffff, a driver that is off */
        n[2] = i ? stg(12288) : NULL;
        CHECK(HITS == before);
        g_ahead = 0, gpu_run(4);
        n[3] = stg(12288), n[4] = stg(12288);
        CHECK(HITS == before + 2);
        for (int k = 0; k < 8; k++) if (n[k]) drop(n[k]);
        kick(), kick(), gpu_run(4);
        nouveau_bo_ref(NULL, &(struct nouveau_bo *){ make(STG, 12288, -1) });
        for (int k = 0; k < 8; k++) n[k] = stg(12288);   /* none left for the second round */
        for (int k = 0; k < 8; k++) { nouveau_bo_get_syncpoint(n[k], NULL); drop(n[k]); }
    }
    CHECK(log_count("could not be read (0x35c)") == 1 && log_count("not believed (said once)") == 1);
    close_dev();
    g_strange = 0;
}

/* what a new buffer shows: zeros in a texture, no map, whatever the old one was */
static void test_contents(void)
{
    open_dev(1);
    struct nouveau_bo *t = tex(65536);
    const u64 at = t->offset;
    look(t, 0);                                  /* new: zeros */
    upload(t, 0x5a), look(t, 0x5a);
    kick();
    drop(t);
    kick(), gpu_run(2);
    t = tex(65536);
    CHECK(t->offset == at && HITS >= 1);
    look(t, 0);
    kick(), kick(), gpu_run(2);
    CHECK(g_wrong == 0);
    drop(t);
    /* a read: the GPU fills the staging buffer, the CPU waits for it and looks; its fence is gone then, not its last use */
    struct nouveau_bo *s = stg(4096);
    const u64 sat = s->offset;
    use(s), op((op_t){ OP_FILL, s->offset, 0, 4096, 0x77 });
    CHECK(nouveau_bo_map(s, NOUVEAU_BO_RD, g_cli) == 0 && g_waits >= 1 && nouveau_bo(s)->fence.id == UINT32_MAX);
    drop(s);
    struct nouveau_bo *n = stg(4096);
    CHECK(n->offset != sat);                     /* the GPU's cache may still hold what it wrote */
    kick(), gpu_run(1);
    s = stg(4096);
    CHECK(s->offset == sat && s->map == NULL);
    drop(s), drop(n);
    close_dev();
}

static void test_foreign(void)
{
    open_dev(1);
    kick(), gpu_run(1);
    struct nouveau_bo *own = tex(4096), *in = NULL;
    u32 name = 0;
    const int live = LIVE;
    CHECK(nouveau_bo_name_get(own, &name) == 0 && nouveau_bo_name_ref(g_dev, name, &in) == 0 && in->handle == own->handle);
    use(in), use(own), kick(), kick(), gpu_run(2);
    drop(in), drop(own);
    CHECK(LIVE == live - 1);               /* imported, exported: both gone at once */
    struct nouveau_bo *w = tex(4096);
    CHECK(HITS == 0);
    unsigned v;
    nouveau_bo_get_syncpoint(w, &v);             /* the window asks for a surface's fence */
    drop(w);
    struct nouveau_bo *m = tex(4096);
    CHECK(HITS == 0 && nouveau_bo_map(m, NOUVEAU_BO_RD, g_cli) == 0);
    drop(m);                                     /* a texture the CPU mapped */
    CHECK(LIVE == live - 1);
    /* the window's surfaces, compressible kinds, another alignment, the driver's own: not even without a reason to go */
    drop(make(TEX | NOUVEAU_BO_CONTIG, 4096, 0xfe)), drop(make(TEX, 4096, 0xe6)), drop(make(TEX, 4096, 0xf4)), drop(make(TEX, 4096, 0x17));
    drop(make(NOUVEAU_BO_GART, 4096, -1)), drop(make(STG | NOUVEAU_BO_COHERENT, 4096, -1));
    struct nouveau_bo *z = NULL;
    CHECK(nouveau_bo_new(g_dev, STG, 0x20000, 4096, NULL, &z) == 0);
    drop(z);
    CHECK(LIVE == live - 1);
    close_dev();
}

static void test_rules(void)
{
    /* the same size in both classes, in one bucket or two: never one for the other */
    for (u64 pages = 1; pages < 1000; pages++) {
        nx_boc p = { .on = 1 };
        nx_boc_node s = { .key = { pages << 12, 4096, STG, 0 }, .cls = NX_BOC_STAGING }, *out;
        const nx_boc_key t = { pages << 12, 4096, TEX, 0xfe }, a = { pages << 12, 8192, STG, 0 };
        int ask;
        nx_boc_submitted(&p, 1, 1);
        CHECK(nx_boc_put(&p, &s, 1, 1, 1, &out));
        nx_boc_submitted(&p, 1, 2), nx_boc_passed(&p, 2);
        CHECK(!nx_boc_take(&p, &t, &ask) && !nx_boc_take(&p, &a, &ask) && nx_boc_take(&p, &s.key, &ask) == &s);
    }
    /* two that wait: the counter is asked, and the one it frees goes out, the older in the pool or not; another channel's number is not taken */
    nx_boc p = { .on = 1 };
    nx_boc_node a = { .key = { 4096, 4096, STG, 0 }, .cls = NX_BOC_STAGING }, b = a, c = a, d = a, *out;
    int ask;
    nx_boc_submitted(&p, 1, 9);
    CHECK(nx_boc_put(&p, &a, 1, 1, 6, &out) && nx_boc_put(&p, &b, 1, 1, 4, &out) && nx_boc_put(&p, &c, 1, 1, 7, &out));
    CHECK(!nx_boc_put(&p, &d, 1, 2, 4, &out) && p.count[NX_BOC_STAGING] == 3 && !nx_boc_put(&p, &a, 1, 1, 6, &out));
    CHECK(!nx_boc_take(&p, &a.key, &ask) && ask);
    nx_boc_passed(&p, 5);
    CHECK(nx_boc_take(&p, &a.key, &ask) == &b);
    out = nx_boc_take_all(&p);
    CHECK(out == &a && a.next == &c && !c.next && !p.bytes[NX_BOC_STAGING] && !p.count[NX_BOC_STAGING] && !a.pooled);
}

/* the numbers wrap at 2^32 */
static void test_wrap(void)
{
    g_hw = g_sent = 0xfffffffau;
    open_dev(1);
    struct nouveau_bo *t = tex(4096);
    for (int i = 0; i < 40; i++) { upload(t, (u8)i), look(t, (u8)i); kick(); if (i > 2) gpu_run(1); }
    CHECK(HITS > 25 && g_waits == 0 && g_sent < 100);
    drop(t);
    close_dev();
    /* and by the pure rules, around the wrap and far from it */
    static const u32 base[] = { 0, 5, 0x7ffffffeu, 0xfffffffdu, 0xfffffffeu, 0xffffffffu };
    for (unsigned b = 0; b < 6; b++) {
        nx_boc p = { .on = 1 };
        nx_boc_node n = { .key = { 4096, 4096, STG, 0 }, .cls = NX_BOC_STAGING }, *out;
        int ask;
        const u32 N = base[b];
        nx_boc_submitted(&p, 1, N);
        CHECK(nx_boc_put(&p, &n, 1, 1, N, &out) && !out);
        CHECK(!nx_boc_take(&p, &n.key, &ask) && !ask);
        nx_boc_passed(&p, N - 1), nx_boc_passed(&p, N);
        CHECK(!nx_boc_take(&p, &n.key, &ask) && !ask && nx_boc_is_passed(&p, N) && !nx_boc_is_passed(&p, N + 1));
        nx_boc_submitted(&p, 1, N + 1);
        CHECK(!nx_boc_take(&p, &n.key, &ask) && ask);
        CHECK(!nx_boc_passed(&p, N + 2) && !nx_boc_passed(&p, N + 0x7fffffffu) && !nx_boc_is_passed(&p, N + 1));   /* past the last one */
        CHECK(nx_boc_passed(&p, N + 1) && nx_boc_passed(&p, N));   /* an old answer changes nothing */
        CHECK(nx_boc_take(&p, &n.key, &ask) == &n && p.bytes[NX_BOC_STAGING] == 0);
        /* no number: as if the next submission used it */
        CHECK(nx_boc_put(&p, &n, 0, 0, 0, &out));
        nx_boc_submitted(&p, 1, N + 2), nx_boc_passed(&p, N + 2);
        CHECK(!nx_boc_take(&p, &n.key, &ask) && !ask);
        nx_boc_submitted(&p, 1, N + 3), nx_boc_passed(&p, N + 3);
        CHECK(nx_boc_take(&p, &n.key, &ask) == &n);
    }
    test_rules();
    nx_boc p = { .on = 1 };
    nx_boc_node n = { .key = { 4096, 4096, STG, 0 }, .cls = NX_BOC_STAGING }, *out;
    CHECK(!nx_boc_put(&p, &n, 0, 0, 0, &out) && !nx_boc_put(&p, &n, 1, 1, 5, &out));   /* no submission seen yet */
}

static void test_caps(void)
{
    open_dev(1);
    kick(), gpu_run(1);
    struct nouveau_bo *s[20], *t[20];
    u64 first = 0;
    for (int i = 0; i < 20; i++) { s[i] = stg(1 << 20), t[i] = tex(2 << 20); if (i == 4) first = s[i]->offset; }
    const int live = LIVE;
    for (int i = 0; i < 16; i++) drop(s[i]), drop(t[i]);
    CHECK(LIVE == live && !log_count("the pool is full"));                       /* 16 MB and 32 MB: just full */
    for (int i = 16; i < 20; i++) drop(s[i]), drop(t[i]);
    CHECK(LIVE == live - 8);                                             /* one out for one in */
    CHECK(log_count("the pool is full of upload buffers (16 MB or 256 of them): the oldest go (said once)") == 1 && log_count("full of textures (32 MB") == 1);
    kick(), kick(), gpu_run(2);
    struct nouveau_bo *o = stg(1 << 20);
    CHECK(o->offset == first);                                                 /* the four oldest went */
    drop(o);
    struct nouveau_bo *big = stg(17 << 20);
    const int l2 = LIVE;
    drop(big);                                                                 /* bigger than the cap: not for all of the others */
    CHECK(LIVE == l2 - 1);
    close_dev();
    /* 256 of each, however small: the nv service holds a handle and a mapping for every one */
    open_dev(1);
    kick(), gpu_run(1);
    static struct nouveau_bo *n[300];
    for (int i = 0; i < 300; i++) { n[i] = stg(4096); if (i == 44) first = n[i]->offset; }
    for (int i = 0; i < 256; i++) drop(n[i]);
    CHECK(LIVE == 300 && !log_count("the pool is full"));
    for (int i = 256; i < 300; i++) drop(n[i]);
    CHECK(LIVE == 256 && log_count("the pool is full") == 1);
    kick(), kick(), gpu_run(2);
    n[0] = stg(4096);
    CHECK(n[0]->offset == first);
    drop(n[0]);
    close_dev();
}

static void test_memory(void)
{
    open_dev(1);
    kick(), gpu_run(1);
    drop(stg(4096)), drop(tex(4096));
    CHECK(LIVE == 2 && g_heap_asked == 1);
    /* the game fills the heap; nothing is made or deleted, frames go by */
    g_heap_free = NX_BOC_RESERVE;
    for (unsigned i = 0; i < NX_BOC_LOOK_SUBMITS; i++) { struct nouveau_bo *f = make(NOUVEAU_BO_GART, 4096, -1); use(f), kick(), gpu_run(1), drop(f); }
    CHECK(LIVE == 2 && g_heap_asked == 2);                               /* the reserve to the byte: enough */
    g_heap_free = NX_BOC_RESERVE - 1;
    for (unsigned i = 0; i < NX_BOC_LOOK_SUBMITS; i++) { struct nouveau_bo *f = make(NOUVEAU_BO_GART, 4096, -1); use(f), kick(), gpu_run(1), drop(f); }
    CHECK(LIVE == 0 && log_count("the pool gives way: 639 MB") == 1);
    drop(stg(4096));
    CHECK(LIVE == 0);
    /* back only with room to spare, seen after so many bytes of new buffers too */
    g_heap_free = NX_BOC_BACK - 1;
    drop(stg(16 << 20)), drop(stg(4096));
    CHECK(LIVE == 0);
    g_heap_free = NX_BOC_BACK;
    struct nouveau_bo *b = stg(16 << 20);
    drop(b), drop(stg(4096));
    CHECK(LIVE >= 1);
    g_heap_free = 0;
    drop(stg(16 << 20));
    CHECK(LIVE == 0 && log_count("gives way:") == 1);                    /* said once */
    g_heap_free = 1400ull << 20;
    drop(stg(16 << 20)), drop(stg(4096));
    /* a refusal: the pool's buffers may be what is missing */
    CHECK(LIVE > 0);
    g_refuse_mem = 1;
    struct nouveau_bo *x = tex(1 << 20);
    CHECK(x && LIVE == 1 && log_count("a buffer of 1024 KB could not be made") == 1 && log_count("then it could (said once)") == 1);
    drop(stg(4096));
    g_refuse_map = 1;
    struct nouveau_bo *y = tex(1 << 20);
    CHECK(y != NULL);
    g_refuse_map = 2, drop(stg(4096));
    CHECK(tex(1 << 20) == NULL);                                               /* still none: the library's answer */
    g_refuse_map = 1;
    CHECK(log_count("(error ") == 1);                                          /* said, with what it is and the room */
    CHECK(tex(1 << 20) == NULL && g_refuse_map == 0);                          /* an empty pool: asked once, as the library */
    CHECK(log_count("(error ") == 1);                                          /* said once */
    drop(x), drop(y);
    close_dev();
}

/* a buffer that cannot be made is said, whatever the pool holds and with the pool off: the picture lacks what it was for */
static void test_none(void)
{
    for (int knob = 0; knob < 2; knob++) {
        open_dev(knob);
        g_heap_free = 7ull << 20;
        g_refuse_mem = 1;
        CHECK(tex(3 << 20) == NULL && !g_refuse_mem);
        CHECK(log_count("a buffer of 3072 KB could not be made (error ") == 1 && log_count("7 MB of the heap are free") == 1);
        g_refuse_map = 1;
        CHECK(tex(1 << 20) == NULL && log_count("could not be made") == 1);   /* the first */
        g_heap_free = 1400ull << 20;
        close_dev();
    }
}

static void test_channel(void)
{
    open_dev(1);
    kick(), gpu_run(1);
    struct nouveau_bo *a = stg(4096), *b = stg(4096);
    use(a), kick();
    drop(a);
    CHECK(LIVE == 2);
    g_channel = CHANNEL + 1;
    use(b), kick();
    g_channel = CHANNEL;
    CHECK(LIVE == 1 && log_count("a second GPU channel is in use: the pool is off") == 1);
    drop(b);
    CHECK(LIVE == 0);
    for (int i = 0; i < 4; i++) { b = stg(4096); use(b), drop(b), kick(), gpu_run(1); }
    CHECK(HITS == 0 && LIVE == 0);
    close_dev();
}

/* loads and frames at random: every texture shows what was put into it, or zeros */
static u32 g_seed;
static u32 rnd(u32 n) { g_seed = g_seed * 1103515245u + 12345u; return (g_seed >> 8) % n; }
static void test_random(u32 seed)
{
    static const u32 sizes[] = { 4096, 4096, 4096, 8192, 65536, 24576 };
    struct { struct nouveau_bo *bo; u8 v; } t[24] = { { 0 } };
    g_seed = seed;
    g_hw = g_sent = rnd(2) ? 0u - rnd(400) : rnd(1000);
    open_dev(1);
    for (int step = 0; step < 6000; step++) {
        const u32 i = rnd(24);
        switch (rnd(8)) {
        case 0: case 1:
            if (t[i].bo) drop(t[i].bo);
            t[i].bo = tex(sizes[rnd(6)]), t[i].v = 0;
            break;
        case 2: case 3: case 4: if (t[i].bo) { t[i].v = (u8)(1 + rnd(255)); upload(t[i].bo, t[i].v); } break;
        case 5: if (t[i].bo) look(t[i].bo, t[i].v); break;
        case 6: kick(); break;
        default: gpu_run((int)rnd(4)); break;
        }
        if (rnd(400) == 0) g_heap_free = rnd(2) ? 1ull << 30 : 1ull << 28;
    }
    for (int i = 0; i < 24; i++) if (t[i].bo) { look(t[i].bo, t[i].v); drop(t[i].bo); }
    g_heap_free = 1400ull << 20;
    CHECK(HITS > 500);
    close_dev();
}

/* threads: each owns what it was given, and nobody else writes there; one of them sends */
static int g_stop;
static void *worker(void *arg)
{
    const u8 me = (u8)(uintptr_t)arg;
    u32 s = me * 7919u;
    struct nouveau_bo *own[8] = { 0 };
    for (int step = 0; step < 4000; step++) {
        s = s * 1103515245u + 12345u;
        const int i = (s >> 9) & 7;
        if (own[i]) {
            const u8 *m = nouveau_bo(own[i])->map_addr;
            for (u32 k = 0; k < 4096; k += 511) CHECK(m[k] == (u8)(me * 16 + i));
            nouveau_bo_ref(NULL, &own[i]);
        } else {
            own[i] = stg(4096 << ((s >> 13) & 1));
            CHECK(own[i] && nouveau_bo_map(own[i], NOUVEAU_BO_WR, NULL) == 0);
            memset(own[i]->map, me * 16 + i, 4096);
        }
    }
    for (int i = 0; i < 8; i++) if (own[i]) nouveau_bo_ref(NULL, &own[i]);
    return NULL;
}
static void *sender(void *arg)
{
    (void)arg;
    while (!__atomic_load_n(&g_stop, __ATOMIC_ACQUIRE)) {
        struct nouveau_bo *f = make(NOUVEAU_BO_GART, 4096, -1);
        use(f), kick(), gpu_run(1), drop(f);
    }
    return NULL;
}
static void test_threads(void)
{
    g_strange = 1;   /* a worker may read a submission's end before the sender has told the pool of it */
    open_dev(1);
    kick(), gpu_run(1);
    pthread_t th[5];
    g_stop = 0;
    pthread_create(&th[4], NULL, sender, NULL);
    for (uintptr_t i = 0; i < 4; i++) pthread_create(&th[i], NULL, worker, (void *)(i + 1));
    for (int i = 0; i < 4; i++) pthread_join(th[i], NULL);
    __atomic_store_n(&g_stop, 1, __ATOMIC_RELEASE);
    pthread_join(th[4], NULL);
    CHECK(HITS > 1000 && !log_count("could not be read"));
    close_dev();
    g_strange = 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "threads")) {
        for (int i = 0; i < 5; i++) test_threads();
        printf("test_gl_bocache threads: %s (%u checks)\n", g_bad ? "FAILED" : "ok", g_checks);
        return g_bad != 0;
    }
    test_off();
    test_when();
    test_match();
    test_counter();
    test_contents();
    test_foreign();
    test_caps();
    test_memory();
    test_none();
    test_channel();
    for (u32 s = 1; s <= 30; s++) test_random(s);
    test_wrap();
    test_threads();
    printf("test_gl_bocache: %s (%u checks)\n", g_bad ? "FAILED" : "ok", g_checks);
    return g_bad != 0;
}
