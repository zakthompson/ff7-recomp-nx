/* nx_services.c - the launcher's system services (nx_services.h, ruling M4b-R4 as amended): borealis' switch_wrapper.c
 * userAppInit/userAppExit, opened in launcher mode only. The socket set-up is the wrapper's Application branch without
 * its Switch 2 UDP receive-buffer probe (that is for Moonlight's video stream). Only what opened is closed. The exit
 * lock is released last of all, by userAppExit (below), as switch_wrapper.c does. */
#include "nx_services.h"
#include "nx_exit.h"
#include "nx_heap_priv.h"
#include "nx_log.h"
#include "nx_pure.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include <switch.h>

/* 1 once appletLockExit succeeded (launcher mode only); userAppExit releases the lock then */
static atomic_int g_exit_locked;
/* FF7NX_L_EXITLOCK=0 (env.txt, M4b fix round 4's A/B): no exit lock at all */
static int g_exit_lock_wanted = 1;

void nx_launcher_services_set_exit_lock(int on) { g_exit_lock_wanted = on; }

static Result open_exit_lock(void)
{
    if (!g_exit_lock_wanted) return 0;   /* not taken: g_exit_locked stays 0, so nothing is released either */
    const Result rc = appletLockExit();
    if (R_SUCCEEDED(rc)) atomic_store(&g_exit_locked, 1);
    return rc;
}
/* not released here: userAppExit does it, after the clean exit's logging (ruling M4b-R4/R5 as amended) */
static void close_exit_lock(void) {}
/* The socket service's transfer memory (bsdInitialize's, Perm_None) is the first heap the launcher lends: the watch
 * records it, so the Play check can wait for bsd to let go of it after nx_launcher_services_close_sockets. */
static Result open_sockets(void)
{
    SocketInitConfig cfg = *socketGetDefaultInitConfig();
    cfg.num_bsd_sessions = 12;   /* the default is 3 */
    cfg.sb_efficiency = 8;       /* the default is 4 */
    nx_launcher_lease_watch_begin();
    const Result rc = socketInitialize(&cfg);
    nx_launcher_lease_watch_end("socket");
    return rc;
}
static Result open_romfs(void) { return romfsInit(); }
static void close_romfs(void) { romfsExit(); }
static Result open_pl(void) { return plInitialize(PlServiceType_User); }
static Result open_nifm(void) { return nifmInitialize(NifmServiceType_User); }

typedef struct {
    const char *name;
    Result (*open)(void);
    void (*close)(void);
} service;

/* userAppInit's order; closed in reverse (the exit lock is released later still, by userAppExit) */
static const service k_services[] = {
    { "appletLockExit", open_exit_lock, close_exit_lock },
    { "socket", open_sockets, socketExit },
    { "romfs", open_romfs, close_romfs },
    { "hidsys", hidsysInitialize, hidsysExit },
    { "inss", inssInitialize, inssExit },
    { "pl", open_pl, plExit },
    { "setsys", setsysInitialize, setsysExit },
    { "set", setInitialize, setExit },
    { "psm", psmInitialize, psmExit },
    { "nifm", open_nifm, nifmExit },
    { "lbl", lblInitialize, lblExit },
};
#define N_SERVICES (sizeof k_services / sizeof k_services[0])

static int g_opened[N_SERVICES];

void nx_launcher_services_init(void)
{
    int failed = 0;
    for (unsigned i = 0; i < N_SERVICES; i++) {
        const Result rc = k_services[i].open();
        g_opened[i] = R_SUCCEEDED(rc);
        if (!g_opened[i]) {
            failed++;
            nx_logf("nx: launcher services: %s failed (rc 0x%x)", k_services[i].name, (unsigned)rc);
        }
    }
    nx_logf("nx: launcher services: opened (%d failed)", failed);
}

void nx_launcher_services_close_sockets(void)
{
    for (unsigned i = 0; i < N_SERVICES; i++) {
        if (k_services[i].close != socketExit) continue;
        if (!g_opened[i]) {
            nx_logf("nx: launcher services: socket not open: nothing to close at Play");
            return;
        }
        socketExit();
        g_opened[i] = 0;
        nx_logf("nx: launcher services: socket closed at Play (the rest close after borealis)");
        return;
    }
}

int nx_launcher_services_sockets_open(void)
{
    for (unsigned i = 0; i < N_SERVICES; i++)
        if (k_services[i].close == socketExit) return g_opened[i];
    return 0;
}

int nx_launcher_services_reopen_sockets(void)
{
    for (unsigned i = 0; i < N_SERVICES; i++) {
        if (k_services[i].close != socketExit) continue;
        if (g_opened[i]) return 1;   /* never closed (a refusal before the fail-safe closed it): nothing to do */
        const Result rc = open_sockets();
        g_opened[i] = R_SUCCEEDED(rc);
        if (g_opened[i]) nx_logf("nx: launcher services: socket opened again after a refused Play (the downloads go on)");
        else nx_logf("nx: launcher services: socket could not be opened again after a refused Play (rc 0x%x): the "
                     "downloads wait for the next start", (unsigned)rc);
        return g_opened[i];
    }
    return 0;
}

void nx_launcher_services_exit(void)
{
    for (unsigned i = N_SERVICES; i-- > 0;) {
        if (!g_opened[i]) continue;
        k_services[i].close();
        g_opened[i] = 0;
    }
    nx_logf("nx: launcher services: closed (the exit lock is released at the process exit)");
}

/* ---- the heap the launcher lent out (M4b fix rounds 5 and 6) ---- */

#define STACKS_MAX 128   /* registered threads' stacks taken out of a scan (the launcher makes a few dozen) */
#define PIECES_MAX 64    /* lent pieces one scan keeps (the watch's before/after sets) */
#define TRACK_MAX 32     /* leases the Play check waits for */

typedef struct {
    nx_range r[PIECES_MAX];
    unsigned n;
    int more;   /* pieces past PIECES_MAX were left out */
} lease_set;

typedef struct {
    unsigned blocks;         /* blocks of any lease kind */
    unsigned waiting;        /* ... of them lent or IPC-mapped beyond the threads' stacks */
    unsigned stack_only;     /* ... lent only because they are thread stacks (never waited for) */
    u64 bytes_waiting;       /* the lent or IPC-mapped bytes beyond the stacks */
    u64 bytes_stacks;        /* the stack bytes taken out of lent blocks */
} lease_scan;

/* The malloc arena: the loader's heap override (which the next load of this NRO reuses at the same addresses),
 * clipped to the shrunk kernel heap. 0 when the loader gave no override. */
static int arena(u64 *from, u64 *to)
{
    if (!g_nx_ih.override || !g_nx_ih.override_size) return 0;
    *from = g_nx_ih.override_addr;
    *to = *from + g_nx_ih.override_size;
    if (g_nx_ih.shrunk && g_nx_ih.base + g_nx_ih.host < *to) *to = g_nx_ih.base + g_nx_ih.host;   /* the rest is given back */
    return 1;
}

extern char __tls_start[], __tls_end[];   /* the linker's: threadCreate and threadClose size the mirror with them */

/* The registered threads' stacks (nx_exit.c's registry: made, not yet closed): the heap libounce's threadCreate
 * mirrored with svcMapMemory, locked (MemAttr_IsBorrowed, no access) until threadClose. The size is threadCreate's
 * own: it maps (TLS rounded to 16 + 0x123f + s) & ~0xfff (thread.o +0xb4..+0xc4) and keeps stack_sz = s - 0x30
 * (+0x160, +0x188), so (TLS16 + stack_sz + 0x126f) & ~0xfff, the size threadClose unmaps (+0x30..+0x50). A stack is
 * left out only when its mirror is there to see: the block at the mirror is MappedMemory and covers the whole size
 * (svcQueryMemory merges neighbours, so the block may be larger, never smaller). Else (*guessed counts them) the
 * stack stays in the scan as a lease: a false alarm, never a hidden lease. */
static unsigned thread_stacks(nx_range *out, unsigned max, unsigned *guessed)
{
    static nx_thread_stack st[STACKS_MAX];
    int more = 0;
    const int n = nx_exit_thread_stacks(st, STACKS_MAX, &more);
    const u64 tls = ((u64)(__tls_end - __tls_start) + 0xF) & ~0xFull;
    unsigned k = 0;
    *guessed = 0;
    for (int i = 0; i < n && k < max; i++) {
        if (!st[i].mem) continue;
        const u64 size = (tls + st[i].size + 0x126F) & ~0xFFFull;
        MemoryInfo mi;
        u32 pi;
        if (!st[i].mirror || R_FAILED(svcQueryMemory(&mi, &pi, st[i].mirror)) ||
            (mi.type & 0xff) != MemType_MappedMemory || mi.addr > st[i].mirror ||
            mi.addr + mi.size < st[i].mirror + size) {
            (*guessed)++;
            continue;
        }
        out[k].addr = st[i].mem;
        out[k].size = size;
        k++;
    }
    return k;
}

/* Adds ranges to a set; one that does not fit sets more. */
static void set_add(lease_set *set, const nx_range *r, size_t n)
{
    for (size_t j = 0; set && j < n; j++) {
        if (set->n >= PIECES_MAX) {
            set->more = 1;
            return;
        }
        set->r[set->n++] = r[j];
    }
}

/* One pass over [from, to): svcQueryMemory block by block (at most 4096), the threads' stacks taken out of each lent
 * or IPC-mapped block. log_blocks: each block of a lease kind is logged (the first 16). pieces (may be NULL): the
 * lent or IPC-mapped parts beyond the stacks. devices (may be NULL): the device-mapped blocks that are neither
 * (nothing waits for them; the lease watch names the new ones). Both clipped to [from, to). */
static lease_scan scan_leases(u64 from, u64 to, const nx_range *stacks, unsigned nst, int log_blocks, lease_set *pieces,
                              lease_set *devices)
{
    static nx_range part[PIECES_MAX];
    lease_scan s = {0, 0, 0, 0, 0};
    unsigned logged = 0;
    if (pieces) pieces->n = 0, pieces->more = 0;
    if (devices) devices->n = 0, devices->more = 0;
    u64 at = from;
    for (unsigned n = 0; at < to && n < 4096; n++) {
        MemoryInfo mi;
        u32 pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, at))) break;
        const unsigned k = nx_lease_kinds(mi.type & 0xff, mi.attr, mi.perm);
        if (k) {
            s.blocks++;
            u64 left = 0;
            char st[64] = "";
            size_t parts = 0;
            const u64 a = mi.addr > from ? mi.addr : from, e = mi.addr + mi.size, b = e < to ? e : to;
            if (!nx_lease_must_wait(k) && (k & NX_LEASE_DEVICE) && devices) {
                const nx_range r = {a, b - a};
                set_add(devices, &r, 1);
            }
            if (nx_lease_must_wait(k)) {
                parts = nx_range_residual(a, b - a, stacks, nst, part, PIECES_MAX, &left);
                if (left) {
                    s.waiting++;
                    s.bytes_waiting += left;
                    if (pieces) {
                        set_add(pieces, part, parts < PIECES_MAX ? parts : PIECES_MAX);
                        if (parts > PIECES_MAX) pieces->more = 1;
                    }
                } else
                    s.stack_only++;
                s.bytes_stacks += (b - a) - left;
                if (!left)
                    snprintf(st, sizeof st, ", thread stack(s): not waited for");
                else if (left < b - a)
                    snprintf(st, sizeof st, ", %llu KB of it thread stacks", (unsigned long long)(((b - a) - left) >> 10));
            }
            if (log_blocks && logged < 16) {
                char name[48];
                nx_logf("nx: launcher exit: heap block 0x%llx +0x%llx (%llu KB): %s (type 0x%x attr 0x%x perm 0x%x, "
                        "ipc refs %u, device refs %u%s)", (unsigned long long)mi.addr, (unsigned long long)mi.size,
                        (unsigned long long)(mi.size >> 10), nx_lease_name(k, name, sizeof name), (unsigned)mi.type,
                        (unsigned)mi.attr, (unsigned)mi.perm, (unsigned)mi.ipc_refcount, (unsigned)mi.device_refcount, st);
                logged++;
            }
        }
        const u64 next = mi.addr + mi.size;
        if (next <= at) break;
        at = next;
    }
    return s;
}

/* One pass with the stacks read now (threads may end, or be made, while the launcher waits). */
static lease_scan scan_now(u64 from, u64 to, int log_blocks, lease_set *pieces, lease_set *devices, unsigned *guessed)
{
    static nx_range stacks[STACKS_MAX];
    unsigned g = 0;
    const unsigned nst = thread_stacks(stacks, STACKS_MAX, &g);
    if (guessed) *guessed = g;
    return scan_leases(from, to, stacks, nst, log_blocks, pieces, devices);
}

static u64 ms_since(u64 t0) { return (armGetSystemTick() - t0) * 1000 / armGetSystemTickFreq(); }

unsigned nx_launcher_heap_leases(unsigned wait_ms, int *checked)
{
    u64 from, to;
    if (checked) *checked = 0;
    if (!arena(&from, &to)) {
        nx_logf("nx: launcher exit: heap leases not checked (no heap override from the loader)");
        return 0;
    }
    if (checked) *checked = 1;
    const u64 t0 = armGetSystemTick();
    unsigned guessed = 0;
    const lease_scan first = scan_now(from, to, 1, NULL, NULL, &guessed);
    lease_scan s = first;
    u64 ms = 0;
    unsigned passes = 1;
    while (s.waiting && ms < wait_ms) {
        svcSleepThread(10 * 1000000ull);
        s = scan_now(from, to, 0, NULL, NULL, NULL);
        passes++;
        ms = ms_since(t0);
    }
    char stacks[192] = "";
    if (first.bytes_stacks || guessed)
        snprintf(stacks, sizeof stacks, "; thread stacks left out: %llu KB (%u block(s) only stacks); %u stack(s) whose "
                 "mirror was not seen counted as leases", (unsigned long long)(first.bytes_stacks >> 10),
                 first.stack_only, guessed);
    if (!first.blocks)
        nx_logf("nx: launcher exit: heap leases: none in the arena [0x%llx, 0x%llx)", (unsigned long long)from,
                (unsigned long long)to);
    else if (!s.waiting)
        nx_logf("nx: launcher exit: heap leases: %u block(s) of a lease kind, %u lent or IPC-mapped (%llu KB)%s%llu ms, "
                "%u pass(es)%s", first.blocks, first.waiting, (unsigned long long)(first.bytes_waiting >> 10),
                first.waiting ? ", all given back after " : ", nothing to wait for; ", (unsigned long long)ms, passes,
                stacks);
    else {
        nx_logf("nx: launcher exit: heap leases: STILL LENT after %llu ms (%u pass(es)): %u block(s), %llu KB; the next "
                "load reuses these addresses%s", (unsigned long long)ms, passes, s.waiting,
                (unsigned long long)(s.bytes_waiting >> 10), stacks);
        scan_now(from, to, 1, NULL, NULL, NULL);
    }
    return s.waiting;
}

unsigned nx_launcher_heap_leases_now(void)
{
    u64 from, to;
    if (!arena(&from, &to)) return 0;
    return scan_now(from, to, 0, NULL, NULL, NULL).waiting;
}

/* ---- the lease watch and the Play check (M4b fix round 6) ---- */

static lease_set g_before;            /* the lent pieces when the outermost watch began */
static lease_set g_before_dev;        /* the device-mapped ones then (logged when new, never waited for) */
static int g_watch_depth;             /* watches nest: the outermost one counts */
static nx_range g_tracked[TRACK_MAX]; /* what a service was seen to take: the Play check waits for these */
static const char *g_tracked_what[TRACK_MAX];
static unsigned g_ntracked;
static int g_track_full;

void nx_launcher_lease_watch_begin(void)
{
    if (g_watch_depth++) return;
    u64 from, to;
    g_before.n = 0;
    g_before.more = 0;
    g_before_dev.n = 0;
    g_before_dev.more = 0;
    if (arena(&from, &to)) scan_now(from, to, 0, &g_before, &g_before_dev, NULL);
}

void nx_launcher_lease_watch_end(const char *what)
{
    if (g_watch_depth <= 0 || --g_watch_depth) return;
    u64 from, to;
    if (!arena(&from, &to)) return;
    static lease_set after, after_dev;
    static nx_range part[PIECES_MAX];
    scan_now(from, to, 0, &after, &after_dev, NULL);
    if (g_before.more || after.more || g_before_dev.more || after_dev.more)
        nx_logf("nx: launcher: lease watch (%s): more than %d lent or device-mapped pieces in the arena: some may be "
                "missed or taken for new", what, PIECES_MAX);
    for (unsigned i = 0; i < after.n; i++) {
        u64 bytes = 0;
        const size_t parts =
            nx_range_residual(after.r[i].addr, after.r[i].size, g_before.r, g_before.n, part, PIECES_MAX, &bytes);
        if (parts > PIECES_MAX)
            nx_logf("nx: launcher: lease watch (%s): 0x%llx +0x%llx is new in %zu pieces; the %zu past %d are not watched",
                    what, (unsigned long long)after.r[i].addr, (unsigned long long)after.r[i].size, parts,
                    parts - PIECES_MAX, PIECES_MAX);
        for (size_t j = 0; j < parts && j < PIECES_MAX; j++) {
            if (g_ntracked >= TRACK_MAX) {
                if (!g_track_full) nx_logf("nx: launcher: lease watch: more than %d leases: the rest are not watched",
                                           TRACK_MAX);
                g_track_full = 1;
                break;
            }
            g_tracked[g_ntracked] = part[j];
            g_tracked_what[g_ntracked] = what;
            g_ntracked++;
            nx_logf("nx: launcher: lease watch: %s holds 0x%llx +0x%llx (%llu KB): the Play check waits for it", what,
                    (unsigned long long)part[j].addr, (unsigned long long)part[j].size,
                    (unsigned long long)(part[j].size >> 10));
        }
    }
    /* Device-mapped heap new in the watch (audren's mempool, if the audio service maps it for the DSP): named so a
     * run that shows it lingering can say whose it is; the Play check does not wait for it. */
    for (unsigned i = 0; i < after_dev.n; i++) {
        u64 bytes = 0;
        const size_t parts = nx_range_residual(after_dev.r[i].addr, after_dev.r[i].size, g_before_dev.r, g_before_dev.n,
                                               part, PIECES_MAX, &bytes);
        for (size_t j = 0; j < parts && j < PIECES_MAX; j++)
            nx_logf("nx: launcher: lease watch: %s device-maps 0x%llx +0x%llx (%llu KB): logged only, not waited for",
                    what, (unsigned long long)part[j].addr, (unsigned long long)part[j].size,
                    (unsigned long long)(part[j].size >> 10));
        if (parts > PIECES_MAX)
            nx_logf("nx: launcher: lease watch (%s): %zu more device-mapped pieces not logged", what,
                    parts - PIECES_MAX);
    }
}

/* How many watched leases are still lent or IPC-mapped now, beyond the threads' stacks (a watched range whose memory
 * is now a new thread's stack is not held); their bytes; the first one held. One pass over the arena. */
static unsigned char g_held_by[TRACK_MAX];   /* watched_held's last pass: which watched leases were still held */

static unsigned watched_held(u64 from, u64 to, u64 *bytes, int *first)
{
    static nx_range stacks[STACKS_MAX];
    unsigned char *held_by = g_held_by;
    unsigned guessed = 0;
    const unsigned nst = thread_stacks(stacks, STACKS_MAX, &guessed);
    memset(g_held_by, 0, sizeof g_held_by);
    u64 at = from;
    for (unsigned n = 0; at < to && n < 4096; n++) {
        MemoryInfo mi;
        u32 pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, at))) break;
        if (nx_lease_must_wait(nx_lease_kinds(mi.type & 0xff, mi.attr, mi.perm))) {
            for (unsigned i = 0; i < g_ntracked; i++) {
                const u64 a = g_tracked[i].addr > mi.addr ? g_tracked[i].addr : mi.addr;
                const u64 e1 = g_tracked[i].addr + g_tracked[i].size, e2 = mi.addr + mi.size;
                const u64 b = e1 < e2 ? e1 : e2;
                u64 left = 0;
                if (a < b) nx_range_residual(a, b - a, stacks, nst, NULL, 0, &left);
                if (left) held_by[i] = 1;
            }
        }
        const u64 next = mi.addr + mi.size;
        if (next <= at) break;
        at = next;
    }
    unsigned held = 0;
    *bytes = 0;
    *first = -1;
    for (unsigned i = 0; i < g_ntracked; i++) {
        if (!held_by[i]) continue;
        held++;
        *bytes += g_tracked[i].size;
        if (*first < 0) *first = (int)i;
    }
    return held;
}

int nx_launcher_play_leases(unsigned wait_ms, unsigned *still, unsigned long long *bytes_out)
{
    u64 from, to, bytes = 0;
    *still = 0;
    *bytes_out = 0;
    if (!arena(&from, &to)) {
        nx_logf("nx: launcher: Play check: not checked (no heap override from the loader)");
        return 0;
    }
    if (!g_ntracked) {
        nx_logf("nx: launcher: Play check: no service was seen taking heap (sockets, audren, the keyboard): nothing to "
                "wait for");
        return 1;
    }
    const u64 t0 = armGetSystemTick();
    int first = -1;
    unsigned held = watched_held(from, to, &bytes, &first);
    const unsigned held0 = held;
    unsigned passes = 1;
    u64 ms = 0;
    while (held && ms < wait_ms) {
        svcSleepThread(10 * 1000000ull);
        held = watched_held(from, to, &bytes, &first);
        passes++;
        ms = ms_since(t0);
    }
    if (!held)
        nx_logf("nx: launcher: Play check: %u watched lease(s), %u still held at first, all given back after %llu ms "
                "(%u pass(es))", g_ntracked, held0, (unsigned long long)ms, passes);
    else
        nx_logf("nx: launcher: Play check: STILL HELD after %llu ms (%u pass(es)): %u of %u watched lease(s), %llu KB; "
                "the first: %s 0x%llx +0x%llx", (unsigned long long)ms, passes, held, g_ntracked,
                (unsigned long long)(bytes >> 10), g_tracked_what[first], (unsigned long long)g_tracked[first].addr,
                (unsigned long long)g_tracked[first].size);
    *still = held;
    *bytes_out = bytes;
    return 1;
}

int nx_launcher_socket_lease_held(void)
{
    u64 from, to, bytes = 0;
    int first = -1;
    if (!arena(&from, &to)) return -1;
    if (!watched_held(from, to, &bytes, &first)) return 0;
    for (unsigned i = 0; i < g_ntracked; i++)
        if (g_held_by[i] && g_tracked_what[i] && strcmp(g_tracked_what[i], "socket") == 0) return 1;
    return 0;
}

/* libnx's weak hook (__libnx_exit -> __appExit): after the atexit handlers, so after nx_exit.c's thread count,
 * nx_log_close and the clean-exit marker's removal; before libnx closes its own services. Releases the exit lock the
 * launcher took: a pending exit request (HOME -> Close) then proceeds with the process already shut down cleanly. Game
 * mode never takes the lock, so there it does nothing. Never reached on the svcExitProcess paths, which end the
 * process themselves. */
void userAppExit(void)
{
    if (atomic_exchange(&g_exit_locked, 0)) appletUnlockExit();
}
