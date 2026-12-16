// FF7NX memory probe (ff7-recomp-nx, plan task 9): one launch on the Switch 2 answers what
// guest_mem_horizon.c needs to know. The engine wants a 2 GB guest window (host = base + va),
// reserved up front and backed on demand.
//
//   info     svcGetInfo: the address space, alias/heap/stack regions, memory sizes; a memory map
//   probe A  svcMapPhysicalMemory, 32 MB at a time up to 1 GB, into a reserved 2 GB window:
//            A1 the window virtmemFindAslr gives, A2 a window inside the alias region
//   probe B  the heap grown 32 MB at a time (svcSetHeapSize, after a binary search for the
//            largest heap the kernel accepts), each piece mapped into a stack-region window
//            (svcMapMemory)
//   probe C  a 4 GB-aligned 2 GB window: is H2G "truncate the host pointer to 32 bits" possible?
//   misc     envHasNextLoad, appletGetAppletType
//
// Every line goes to sdmc:/ff7-recomp-nx/logs/memspike-<program id>.txt (flushed and fsynced) and the screen.
// A line is written before each system call, so the last line of the file names the call that
// hung or crashed. Each probe stops at its first failure and releases what it mapped.
//
// The loader (hbloader in title takeover) hands the program nearly all of the application's
// memory as its heap, which leaves nothing for svcMapPhysicalMemory or for a larger heap.
// __libnx_initheap below gives most of it back to the kernel before the allocator starts (as
// nx2-flow's runtime does) and the heap is made whole again before the program returns to the
// loader. If that fails, the program ends its process instead of returning.
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <switch.h>

#ifdef __SWITCH2__
#define CONSOLE_NAME "switch2"
#else
#define CONSOLE_NAME "switch1"
#endif

#define MB ((u64)1 << 20)
#define GB ((u64)1 << 30)
#define STEP (32 * MB)            // one on-demand piece
#define TARGET GB                 // how far probes A and B go
#define WINDOW (2 * GB)           // the guest window
#define A_OFFSET ((u64)0x00400000)   // probe A maps from window + 4 MB, as the guest's low VAs are unused
#define HOST_HEAP (128 * MB)      // the program's own heap; the rest is given back to the kernel
#define HEAP_ALIGN ((u64)0x200000)  // svcSetHeapSize takes multiples of 2 MB
#define LOG_PATH_DIR1 "sdmc:/ff7-recomp-nx"
#define LOG_PATH_DIR2 "sdmc:/ff7-recomp-nx/logs"
#define LOG_PATH "sdmc:/ff7-recomp-nx/logs/memspike.txt"

static u64 align_up(u64 v, u64 a) { return (v + a - 1) & ~(a - 1); }
static u64 align_down(u64 v, u64 a) { return v & ~(a - 1); }

// ---------------------------------------------------------------------------------------------
// The heap, before anything runs. No log exists yet: what happens is kept and logged in main().
static struct {
    u64 total, used;          // TotalMemorySize / UsedMemorySize as the program started
    Result total_rc, used_rc;
    int override;             // the loader handed a heap
    u64 override_addr, override_size;
    u64 base;                 // heap region base (where the kernel heap starts)
    u64 was;                  // the kernel heap's size as handed over (0: nothing to give back)
    u64 host;                 // the kernel heap's size after shrinking it (ours)
    Result shrink_rc;
    int shrunk;               // the heap was made smaller and must be made whole before returning
} g_ih;

static u64 heap_end_from(u64 base)
{
    u64 end = base;
    for (;;) {
        MemoryInfo mi;
        u32 pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, end)) || (mi.type & 0xFF) != MemType_Heap) break;
        end = mi.addr + mi.size;
    }
    return end;
}

void __libnx_initheap(void)
{
    extern char *fake_heap_start, *fake_heap_end;
    u8 *addr = NULL;
    u64 size = 0;
    g_ih.total_rc = svcGetInfo(&g_ih.total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    g_ih.used_rc = svcGetInfo(&g_ih.used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    if (envHasHeapOverride()) {
        g_ih.override = 1;
        addr = envGetHeapOverrideAddr(), size = envGetHeapOverrideSize();
        g_ih.override_addr = (u64)addr, g_ih.override_size = size;
        u64 base = 0;
        if (size > 2 * HOST_HEAP && R_SUCCEEDED(svcGetInfo(&base, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0))) {
            const u64 end = heap_end_from(base);
            const u64 new_size = align_up((u64)addr + HOST_HEAP - base, HEAP_ALIGN), new_end = base + new_size;
            g_ih.base = base;
            // only when the handed heap lies inside the kernel heap and shrinking frees something
            if ((u64)addr >= base && (u64)addr + size <= end && end > new_end) {
                void *at = NULL;
                g_ih.was = end - base;
                g_ih.shrink_rc = svcSetHeapSize(&at, new_size);
                if (R_SUCCEEDED(g_ih.shrink_rc)) {
                    g_ih.shrunk = 1, g_ih.host = new_size;
                    size = new_end - (u64)addr;
                } else {
                    g_ih.was = 0;
                }
            }
        }
    } else {
        void *at = NULL;
        Result rc = svcSetHeapSize(&at, HOST_HEAP);
        if (R_FAILED(rc)) diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_HeapAllocFailed));
        addr = at, size = HOST_HEAP;
        g_ih.base = (u64)at, g_ih.host = HOST_HEAP;
    }
    fake_heap_start = (char *)addr, fake_heap_end = (char *)addr + size;
}

// ---------------------------------------------------------------------------------------------
// Log
static FILE *g_log;
static int g_console;
static u64 g_freq;

static void LOG(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void LOG(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (g_log) {
        fputs(buf, g_log);
        fputc('\n', g_log);
        fflush(g_log);
        fsync(fileno(g_log));
    }
    printf("%s\n", buf);
    if (g_console) consoleUpdate(NULL);
}

static u64 tick(void) { return armGetSystemTick(); }
static u64 us(u64 ticks) { return (u64)((unsigned __int128)ticks * 1000000u / g_freq); }

// "rc=0xdc01 (2001-0110)": the hex Result and the code the console shows for it
static const char *rcs(Result rc)
{
    static char b[4][40];
    static int k;
    char *s = b[k++ & 3];
    if (R_SUCCEEDED(rc)) snprintf(s, 40, "rc=0");
    else snprintf(s, 40, "rc=0x%x (%04u-%04u)", rc, 2000 + R_MODULE(rc), R_DESCRIPTION(rc));
    return s;
}

static int g_unreleased;  // something could not be released: the loader's heap is not to be trusted

// ---------------------------------------------------------------------------------------------
// Info
static struct {
    u64 aslr_base, aslr_size, alias_base, alias_size, alias_extra, heap_base, heap_size, stack_base, stack_size;
    u64 alias_usable;  // alias_size less the AliasRegionExtraSize tail, as virtmemSetup counts it
    u64 total, used, sysres_total, sysres_used;
} R;

static u64 get_info(const char *name, u32 id, int *ok)
{
    u64 v = 0;
    LOG("-> svcGetInfo(%s)", name);
    Result rc = svcGetInfo(&v, id, CUR_PROCESS_HANDLE, 0);
    if (R_SUCCEEDED(rc))
        LOG("   %-28s = 0x%011" PRIx64 " (%" PRIu64 " MB)", name, v, v / MB);
    else
        LOG("   %-28s failed: %s", name, rcs(rc));
    if (ok) *ok = R_SUCCEEDED(rc);
    return v;
}

static u64 used_now(void)
{
    u64 v = 0;
    LOG("-> svcGetInfo(UsedMemorySize)");
    Result rc = svcGetInfo(&v, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    if (R_FAILED(rc)) LOG("   failed: %s", rcs(rc));
    return v;
}

static void dump_info(void)
{
    LOG("== info");
    R.aslr_base = get_info("AslrRegionAddress", InfoType_AslrRegionAddress, NULL);
    R.aslr_size = get_info("AslrRegionSize", InfoType_AslrRegionSize, NULL);
    R.alias_base = get_info("AliasRegionAddress", InfoType_AliasRegionAddress, NULL);
    R.alias_size = get_info("AliasRegionSize", InfoType_AliasRegionSize, NULL);
    int extra_ok = 0;
    R.alias_extra = get_info("AliasRegionExtraSize", InfoType_AliasRegionExtraSize, &extra_ok);
    if (!extra_ok || R.alias_extra > R.alias_size) R.alias_extra = 0;
    R.alias_usable = R.alias_size - R.alias_extra;
    LOG("   usable alias region (without the extra-size tail, as virtmemSetup): 0x%011" PRIx64 "-0x%011" PRIx64 " (%" PRIu64 " MB)",
        R.alias_base, R.alias_base + R.alias_usable, R.alias_usable / MB);
    R.heap_base = get_info("HeapRegionAddress", InfoType_HeapRegionAddress, NULL);
    R.heap_size = get_info("HeapRegionSize", InfoType_HeapRegionSize, NULL);
    R.stack_base = get_info("StackRegionAddress", InfoType_StackRegionAddress, NULL);
    R.stack_size = get_info("StackRegionSize", InfoType_StackRegionSize, NULL);
#ifdef __SWITCH2__  // libounce-only info types
    get_info("ShadowStackRegionAddress", InfoType_ShadowStackRegionAddress, NULL);
    get_info("ShadowStackRegionSize", InfoType_ShadowStackRegionSize, NULL);
    get_info("AddressSpaceSize", InfoType_AddressSpaceSize, NULL);
#endif
    R.total = get_info("TotalMemorySize", InfoType_TotalMemorySize, NULL);
    R.used = get_info("UsedMemorySize", InfoType_UsedMemorySize, NULL);
    get_info("TotalNonSystemMemorySize", InfoType_TotalNonSystemMemorySize, NULL);
    get_info("UsedNonSystemMemorySize", InfoType_UsedNonSystemMemorySize, NULL);
    R.sysres_total = get_info("SystemResourceSizeTotal", InfoType_SystemResourceSizeTotal, NULL);
    R.sysres_used = get_info("SystemResourceSizeUsed", InfoType_SystemResourceSizeUsed, NULL);
    get_info("ProgramId", InfoType_ProgramId, NULL);
    get_info("IsApplication", InfoType_IsApplication, NULL);
    // design 6.6: the guest window is 2 GB, with a 2 GB guard after it, in a 4 GB-aligned range of the stack region
    {
        const u64 ss = align_up(R.stack_base, 4 * GB);
        const int holds = R.stack_size && ss + 2 * WINDOW <= R.stack_base + R.stack_size;
        LOG("spike: stack region 0x%" PRIx64 " size %" PRIu64 " MB", R.stack_base, R.stack_size / MB);
        LOG("spike: probe B %s hold the 2 GB window plus its 2 GB guard in the stack region", holds ? "could" : "could not");
    }
    LOG("   free for the kernel to give (Total - Used): %" PRIu64 " MB", R.total > R.used ? (R.total - R.used) / MB : 0);
#ifdef __SWITCH2__  // libounce's malloc heap
    LOG("   malloc heap (mimalloc): total %" PRIu64 " MB, free %" PRIu64 " MB", heapGetTotalSize() / MB, heapGetFreeSize() / MB);
#endif
}

// The process's memory map. One line per block; each block's end is where the next query is made,
// so the last line names the query in progress.
static void dump_memmap(void)
{
    LOG("== memory map (svcQueryMemory from 0; type: 0 unmapped, 3 code, 4 code data, 5 heap, 0xb stack-mapped, 0x10 inaccessible)");
    LOG("-> svcQueryMemory walk");
    u64 addr = 0;
    for (int n = 0; n < 256; n++) {
        MemoryInfo mi;
        u32 pi;
        Result rc = svcQueryMemory(&mi, &pi, addr);
        if (R_FAILED(rc)) {
            LOG("   query at 0x%" PRIx64 " failed: %s", addr, rcs(rc));
            return;
        }
        const u64 end = mi.addr + mi.size;
        LOG("   %011" PRIx64 "-%011" PRIx64 " %9" PRIu64 " MB type=0x%02x attr=%x perm=%x", mi.addr, end, mi.size / MB,
            mi.type & 0xFF, mi.attr, mi.perm);
        if (end <= addr) return;  // the last block reaches the top of the 64-bit space
        addr = end;
    }
    LOG("   (stopped after 256 blocks)");
}

// The first unmapped stretch of [rbase, rbase + rsize) that holds `size` bytes at `align`; 0 if none.
static u64 find_unmapped(const char *what, u64 rbase, u64 rsize, u64 size, u64 align)
{
    const u64 rend = rbase + rsize;
    u64 addr = rbase;
    LOG("-> svcQueryMemory walk over the %s region 0x%" PRIx64 "-0x%" PRIx64 " for %" PRIu64 " MB at 0x%" PRIx64 " alignment",
        what, rbase, rend, size / MB, align);
    for (int n = 0; n < 4096 && addr < rend; n++) {
        MemoryInfo mi;
        u32 pi;
        Result rc = svcQueryMemory(&mi, &pi, addr);
        if (R_FAILED(rc)) {
            LOG("   query at 0x%" PRIx64 " failed: %s", addr, rcs(rc));
            return 0;
        }
        const u64 bend = mi.addr + mi.size;
        if ((mi.type & 0xFF) == MemType_Unmapped) {
            const u64 lo = mi.addr > rbase ? mi.addr : rbase, hi = bend < rend && bend > mi.addr ? bend : rend;
            const u64 a = align_up(lo, align);
            if (a >= lo && a + size > a && a + size <= hi) {
                LOG("   found 0x%" PRIx64 " (after %d queries)", a, n + 1);
                return a;
            }
        }
        if (bend <= addr) break;
        addr = bend;
    }
    LOG("   none");
    return 0;
}

// The virtmem lock is held only around find/query + reservation; nothing is logged while it is
// held (logging goes through fs and the console, which must not wait on it).

// Reserves [base, base + size) if it is still unmapped (checked again under the lock).
static VirtmemReservation *reserve_at(u64 base, u64 size)
{
    VirtmemReservation *rv = NULL;
    MemoryInfo mi;
    u32 pi;
    virtmemLock();
    if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, base)) && (mi.type & 0xFF) == MemType_Unmapped &&
        (mi.addr + mi.size == 0 || mi.addr + mi.size >= base + size))
        rv = virtmemAddReservation((void *)base, size);
    virtmemUnlock();
    return rv;
}

// virtmemFindAslr / virtmemFindStack + reservation of what it found.
static VirtmemReservation *find_and_reserve(void *(*find)(size_t, size_t), u64 size, void **out)
{
    virtmemLock();
    void *p = find(size, 0);
    VirtmemReservation *rv = p ? virtmemAddReservation(p, size) : NULL;
    virtmemUnlock();
    *out = p;
    return rv;
}

static void unreserve(VirtmemReservation *rv, const char *what)
{
    if (!rv) return;
    LOG("-> virtmemRemoveReservation(%s)", what);
    virtmemLock();
    virtmemRemoveReservation(rv);
    virtmemUnlock();
}

// One u64 per 4 KB page, written then read back. Returns the ticks taken; *bad = mismatching pages.
static u64 touch(u64 at, u64 size, u64 *bad)
{
    const u64 t0 = tick();
    u64 b = 0;
    for (u64 o = 0; o < size; o += 0x1000) *(volatile u64 *)(at + o) = (at + o) ^ 0xF7F7A5A5C3C3E1E1ull;
    for (u64 o = 0; o < size; o += 0x1000)
        if (*(volatile u64 *)(at + o) != ((at + o) ^ 0xF7F7A5A5C3C3E1E1ull)) b++;
    *bad = b;
    return tick() - t0;
}

// ---------------------------------------------------------------------------------------------
// Probe A: svcMapPhysicalMemory in STEP pieces from base + off, up to `target` or the first failure;
// each piece touched; then all unmapped, newest first. Returns the bytes reached.
static u64 phys_steps(const char *tag, u64 base, u64 off, u64 target)
{
    const int n = (int)(target / STEP);
    int mapped = 0;
    u64 t_map = 0, t_touch = 0;
    for (int i = 0; i < n; i++) {
        const u64 at = base + off + (u64)i * STEP;
        LOG("%s %2d: -> svcMapPhysicalMemory(0x%" PRIx64 ", 32 MB)", tag, i + 1, at);
        u64 t0 = tick();
        Result rc = svcMapPhysicalMemory((void *)at, STEP);
        const u64 dt = tick() - t0;
        if (R_FAILED(rc)) {
            LOG("%s %2d: %s after %" PRIu64 " us: stop", tag, i + 1, rcs(rc), us(dt));
            break;
        }
        mapped++;
        t_map += dt;
        LOG("%s %2d: mapped in %" PRIu64 " us; touching", tag, i + 1, us(dt));
        u64 bad;
        const u64 tt = touch(at, STEP, &bad);
        t_touch += tt;
        LOG("%s %2d: touched in %" PRIu64 " us, %" PRIu64 " bad pages; %d MB in all", tag, i + 1, us(tt), bad, mapped * 32);
        if (bad) {
            LOG("%s: the pattern did not read back: stop", tag);
            break;
        }
    }
    if (mapped) {
        const u64 used = used_now();
        LOG("%s: reached %d MB in %d pieces: map %" PRIu64 " us in all, %" PRIu64 " us per 32 MB; touch %" PRIu64 " us per 32 MB; UsedMemorySize now %" PRIu64 " MB",
            tag, mapped * 32, mapped, us(t_map), us(t_map) / mapped, us(t_touch) / mapped, used / MB);
    } else {
        LOG("%s: reached 0 MB", tag);
    }
    u64 t_unmap = 0;
    for (int i = mapped - 1; i >= 0; i--) {
        const u64 at = base + off + (u64)i * STEP;
        LOG("%s %2d: -> svcUnmapPhysicalMemory(0x%" PRIx64 ", 32 MB)", tag, i + 1, at);
        u64 t0 = tick();
        Result rc = svcUnmapPhysicalMemory((void *)at, STEP);
        const u64 dt = tick() - t0;
        t_unmap += dt;
        if (R_FAILED(rc)) {
            LOG("%s %2d: unmap failed: %s: this piece stays mapped", tag, i + 1, rcs(rc));
            g_unreleased = 1;
        }
    }
    if (mapped) LOG("%s: unmapped in %" PRIu64 " us, %" PRIu64 " us per 32 MB", tag, us(t_unmap), us(t_unmap) / mapped);
    return (u64)mapped * STEP;
}

static u64 probe_a(void)
{
    LOG("== probe A: svcMapPhysicalMemory, 32 MB at a time up to 1 GB, into a reserved 2 GB window");
    if (!R.sysres_total)
        LOG("   (SystemResourceSizeTotal is 0: the kernel is expected to refuse svcMapPhysicalMemory for this title)");

    // A1: the window virtmemFindAslr gives (libounce's virtmem keeps those out of the alias region)
    LOG("A1: -> virtmemFindAslr(2 GB, 0) + virtmemAddReservation");
    void *p = NULL;
    VirtmemReservation *rv = find_and_reserve(virtmemFindAslr, WINDOW, &p);
    if (!p || !rv) {
        LOG("A1: no window (find %p, reservation %p)", p, (void *)rv);
    } else {
        const int in_alias = (u64)p >= R.alias_base && (u64)p + WINDOW <= R.alias_base + R.alias_usable;
        LOG("A1: window 0x%" PRIx64 "-0x%" PRIx64 ", %s the alias region", (u64)p, (u64)p + WINDOW, in_alias ? "inside" : "outside");
        phys_steps("A1", (u64)p, A_OFFSET, TARGET);
    }
    unreserve(rv, "A1");

    // A2: a window inside the alias region, found by walking it
    const u64 base = find_unmapped("alias", R.alias_base, R.alias_usable, WINDOW, HEAP_ALIGN);
    rv = NULL;
    if (base) {
        LOG("A2: -> svcQueryMemory recheck + virtmemAddReservation(0x%" PRIx64 ", 2 GB)", base);
        rv = reserve_at(base, WINDOW);
    }
    u64 reached = 0;
    if (!base || !rv) {
        LOG("A2: no window (base 0x%" PRIx64 ", reservation %p)", base, (void *)rv);
    } else {
        LOG("A2: window 0x%" PRIx64 "-0x%" PRIx64, base, base + WINDOW);
        reached = phys_steps("A2", base, A_OFFSET, TARGET);
    }
    unreserve(rv, "A2");
    LOG("A: %s", reached >= TARGET ? "a 1 GB on-demand window in the alias region works" : "no 1 GB alias window (see the lines above)");
    return reached;
}

// ---------------------------------------------------------------------------------------------
// Probe B
static void probe_b(void)
{
    LOG("== probe B: the heap grown 32 MB at a time (svcSetHeapSize), each piece mapped into the stack region (svcMapMemory)");
    const u64 hbase = R.heap_base;
    LOG("-> svcQueryMemory walk of the heap from 0x%" PRIx64, hbase);
    const u64 cur = heap_end_from(hbase) - hbase;
    LOG("B: the heap is %" PRIu64 " MB now (the region is %" PRIu64 " MB)", cur / MB, R.heap_size / MB);
    if (!cur || cur % HEAP_ALIGN) {
        LOG("B: unexpected heap size: skip");
        return;
    }

    // the largest heap the kernel accepts; each accepted size is undone at once
    u64 lo = cur, hi = align_down(R.heap_size, HEAP_ALIGN) + HEAP_ALIGN;  // lo accepted; hi refused (or past the region)
    while (hi - lo > HEAP_ALIGN) {
        u64 mid = align_down(lo + (hi - lo) / 2, HEAP_ALIGN);
        if (mid <= lo) mid = lo + HEAP_ALIGN;
        void *at = NULL;
        LOG("B search: -> svcSetHeapSize(%" PRIu64 " MB)", mid / MB);
        u64 t0 = tick();
        Result rc = svcSetHeapSize(&at, mid);
        const u64 dt = tick() - t0;
        if (R_FAILED(rc)) {
            LOG("B search: %" PRIu64 " MB refused: %s in %" PRIu64 " us", mid / MB, rcs(rc), us(dt));
            hi = mid;
            continue;
        }
        LOG("B search: %" PRIu64 " MB accepted in %" PRIu64 " us (at %p); -> svcSetHeapSize(%" PRIu64 " MB) to restore",
            mid / MB, us(dt), at, cur / MB);
        t0 = tick();
        rc = svcSetHeapSize(&at, cur);
        if (R_FAILED(rc)) {
            LOG("B search: restore failed: %s: stop", rcs(rc));
            g_unreleased = 1;
            return;
        }
        LOG("B search: restored in %" PRIu64 " us", us(tick() - t0));
        lo = mid;
    }
    LOG("B: largest heap accepted: %" PRIu64 " MB, %" PRIu64 " MB above the %" PRIu64 " MB in use", lo / MB, (lo - cur) / MB, cur / MB);
    const u64 room = lo - cur;
    const int n = (int)((room < TARGET ? room : TARGET) / STEP);
    if (!n) {
        LOG("B: no room to grow the heap by 32 MB: skip the mapping");
        return;
    }

    LOG("B: -> virtmemFindStack(1 GB, 0) + virtmemAddReservation");
    void *w = NULL;
    VirtmemReservation *rv = find_and_reserve(virtmemFindStack, TARGET, &w);
    if (!w || !rv) {
        LOG("B: no stack-region window (find %p, reservation %p)", w, (void *)rv);
        unreserve(rv, "B");
        return;
    }
    LOG("B: window 0x%" PRIx64 "-0x%" PRIx64, (u64)w, (u64)w + TARGET);

    int mapped = 0, grown = 0;
    const u64 heap_at = hbase;
    u64 t_grow = 0, t_map = 0, t_touch = 0;
    for (int i = 0; i < n; i++) {
        const u64 size = cur + (u64)(i + 1) * STEP;
        void *at = NULL;
        LOG("B %2d: -> svcSetHeapSize(%" PRIu64 " MB)", i + 1, size / MB);
        u64 t0 = tick();
        Result rc = svcSetHeapSize(&at, size);
        u64 dg = tick() - t0;
        if (R_FAILED(rc)) {
            LOG("B %2d: %s after %" PRIu64 " us: stop", i + 1, rcs(rc), us(dg));
            break;
        }
        grown = 1;
        if ((u64)at != heap_at) {
            LOG("B %2d: the heap is at %p, not 0x%" PRIx64 ": stop", i + 1, at, heap_at);
            break;
        }
        const u64 src = heap_at + cur + (u64)i * STEP, dst = (u64)w + (u64)i * STEP;
        LOG("B %2d: grown in %" PRIu64 " us; -> svcMapMemory(0x%" PRIx64 " <- 0x%" PRIx64 ", 32 MB)", i + 1, us(dg), dst, src);
        t0 = tick();
        rc = svcMapMemory((void *)dst, (void *)src, STEP);
        const u64 dm = tick() - t0;
        if (R_FAILED(rc)) {
            LOG("B %2d: %s after %" PRIu64 " us: stop", i + 1, rcs(rc), us(dm));
            break;
        }
        mapped++;
        t_grow += dg, t_map += dm;
        LOG("B %2d: mapped in %" PRIu64 " us; touching", i + 1, us(dm));
        u64 bad;
        const u64 tt = touch(dst, STEP, &bad);
        t_touch += tt;
        LOG("B %2d: touched in %" PRIu64 " us, %" PRIu64 " bad pages; %d MB in all", i + 1, us(tt), bad, mapped * 32);
        if (bad) {
            LOG("B: the pattern did not read back: stop");
            break;
        }
    }
    if (mapped) {
        const u64 used = used_now();
        LOG("B: reached %d MB in %d pieces: grow %" PRIu64 " us + map %" PRIu64 " us per 32 MB; touch %" PRIu64 " us per 32 MB; UsedMemorySize now %" PRIu64 " MB",
            mapped * 32, mapped, us(t_grow) / mapped, us(t_map) / mapped, us(t_touch) / mapped, used / MB);
    } else {
        LOG("B: reached 0 MB");
    }
    u64 t_unmap = 0;
    for (int i = mapped - 1; i >= 0; i--) {
        const u64 src = heap_at + cur + (u64)i * STEP, dst = (u64)w + (u64)i * STEP;
        LOG("B %2d: -> svcUnmapMemory(0x%" PRIx64 " <- 0x%" PRIx64 ", 32 MB)", i + 1, dst, src);
        u64 t0 = tick();
        Result rc = svcUnmapMemory((void *)dst, (void *)src, STEP);
        t_unmap += tick() - t0;
        if (R_FAILED(rc)) {
            LOG("B %2d: unmap failed: %s: this piece stays mapped", i + 1, rcs(rc));
            g_unreleased = 1;
        }
    }
    if (mapped) LOG("B: unmapped in %" PRIu64 " us, %" PRIu64 " us per 32 MB", us(t_unmap), us(t_unmap) / mapped);
    if (grown) {
        void *at = NULL;
        LOG("B: -> svcSetHeapSize(%" PRIu64 " MB) to restore", cur / MB);
        u64 t0 = tick();
        Result rc = svcSetHeapSize(&at, cur);
        if (R_FAILED(rc)) {
            LOG("B: restore failed: %s", rcs(rc));
            g_unreleased = 1;
        } else {
            LOG("B: restored in %" PRIu64 " us", us(tick() - t0));
        }
    }
    unreserve(rv, "B");
}

// ---------------------------------------------------------------------------------------------
// Probe C
static void probe_c(u64 a_reached)
{
    LOG("== probe C: a 4 GB-aligned 2 GB window (H2G by truncating a host pointer to 32 bits)");
    const u64 G4 = 4 * GB;

    // C1: as the plan says, virtmemFindAslr(4 GB) and align up (that slice is outside the alias region)
    for (int attempt = 1; attempt <= 8; attempt++) {
        LOG("C1 #%d: -> virtmemFindAslr(4 GB, 0)", attempt);
        virtmemLock();
        void *p = virtmemFindAslr(G4, 0);
        virtmemUnlock();
        if (!p) {
            LOG("C1: no 4 GB slice in the ASLR region");
            break;
        }
        const u64 a = align_up((u64)p, G4);
        if (a + WINDOW > (u64)p + G4) {
            LOG("C1 #%d: slice %p aligns up to 0x%" PRIx64 ", too near its end: again", attempt, p, a);
            continue;
        }
        LOG("C1 #%d: -> svcQueryMemory recheck + virtmemAddReservation(0x%" PRIx64 ", 2 GB)", attempt, a);
        VirtmemReservation *rv = reserve_at(a, WINDOW);
        LOG("C1: %s 0x%" PRIx64 "-0x%" PRIx64 " in the ASLR region (slice %p); low 32 bits of the base: 0x%08x",
            rv ? "reserved" : "could not reserve", a, a + WINDOW, p, (u32)a);
        LOG("C1: (address space only: svcMapPhysicalMemory takes only the alias region, A1 shows whether that holds here, and svcMapMemory only the stack region)");
        unreserve(rv, "C1");
        break;
    }

    // C2: in the alias region, where probe A's memory can go
    const u64 base = find_unmapped("alias", R.alias_base, R.alias_usable, WINDOW, G4);
    VirtmemReservation *rv = NULL;
    if (base) {
        LOG("C2: -> svcQueryMemory recheck + virtmemAddReservation(0x%" PRIx64 ", 2 GB)", base);
        rv = reserve_at(base, WINDOW);
    }
    if (!base || !rv) {
        LOG("C2: no 4 GB-aligned 2 GB window in the alias region: H2G by truncation is NOT possible there");
    } else {
        LOG("C2: window 0x%" PRIx64 "-0x%" PRIx64 ", low 32 bits 0x%08x: H2G by truncation is possible in the alias region", base,
            base + WINDOW, (u32)base);
        if (a_reached >= STEP) {
            LOG("C2: one 32 MB piece at window + 4 MB, to show it backs like A2");
            phys_steps("C2", base, A_OFFSET, STEP);
        }
    }
    unreserve(rv, "C2");

    // C3: arithmetic only: could the heap or stack region hold such a window?
    const u64 hs = align_up(R.heap_base, G4), ss = align_up(R.stack_base, G4);
    LOG("C3: heap region 0x%" PRIx64 "-0x%" PRIx64 ": %s a 4 GB-aligned 2 GB range", R.heap_base, R.heap_base + R.heap_size,
        hs + WINDOW <= R.heap_base + R.heap_size ? "holds" : "cannot hold");
    LOG("C3: stack region 0x%" PRIx64 "-0x%" PRIx64 ": %s a 4 GB-aligned 2 GB range", R.stack_base, R.stack_base + R.stack_size,
        ss + WINDOW <= R.stack_base + R.stack_size ? "holds" : "cannot hold");
}

// ---------------------------------------------------------------------------------------------
static const char *applet_name(AppletType t)
{
    switch (t) {
    case AppletType_None: return "None";
    case AppletType_Default: return "Default";
    case AppletType_Application: return "Application";
    case AppletType_SystemApplet: return "SystemApplet";
    case AppletType_LibraryApplet: return "LibraryApplet (applet mode)";
    case AppletType_OverlayApplet: return "OverlayApplet";
    case AppletType_SystemApplication: return "SystemApplication";
    default: return "?";
    }
}

int main(int argc, char **argv)
{
    (void)argc, (void)argv;
    g_freq = armGetSystemTickFreq();
    // (no log or screen yet: the errors are kept and logged once the console is up)
    int mkdir_err1 = 0, mkdir_err2 = 0;
    if (mkdir(LOG_PATH_DIR1, 0777) && errno != EEXIST) mkdir_err1 = errno;
    if (mkdir(LOG_PATH_DIR2, 0777) && errno != EEXIST) mkdir_err2 = errno;
    // One log per donor title (memspike-<program id>.txt), so several titles can be probed in one sitting
    u64 program_id = 0;
    Result pid_rc = svcGetInfo(&program_id, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
    char log_path[96];
    if (R_SUCCEEDED(pid_rc))
        snprintf(log_path, sizeof log_path, LOG_PATH_DIR2 "/memspike-%016" PRIx64 ".txt", program_id);
    else
        snprintf(log_path, sizeof log_path, "%s", LOG_PATH);
    g_log = fopen(log_path, "w");
    LOG("memspike start (built " __DATE__ " " __TIME__ ")%s", g_log ? "" : " -- the log file could not be opened: screen only");
    LOG("-> consoleInit");
    consoleInit(NULL);
    g_console = 1;
    LOG("FF7NX memory probe: log at %s", log_path);
    if (R_FAILED(pid_rc)) LOG("svcGetInfo(ProgramId) failed (%s): one shared log name", rcs(pid_rc));
    LOG("spike: console %s", CONSOLE_NAME);
    LOG("tick frequency %" PRIu64 " Hz", g_freq);
    if (mkdir_err1) LOG("mkdir " LOG_PATH_DIR1 ": %s", strerror(mkdir_err1));
    if (mkdir_err2) LOG("mkdir " LOG_PATH_DIR2 ": %s", strerror(mkdir_err2));

    LOG("== heap at start (__libnx_initheap)");
    LOG("   TotalMemorySize %" PRIu64 " MB (%s), UsedMemorySize %" PRIu64 " MB (%s)", g_ih.total / MB, rcs(g_ih.total_rc),
        g_ih.used / MB, rcs(g_ih.used_rc));
    if (g_ih.override)
        LOG("   the loader handed a heap: 0x%" PRIx64 ", %" PRIu64 " MB", g_ih.override_addr, g_ih.override_size / MB);
    else
        LOG("   no heap from the loader: the program took %" PRIu64 " MB itself at 0x%" PRIx64, g_ih.host / MB, g_ih.base);
    if (g_ih.shrunk)
        LOG("   kernel heap at 0x%" PRIx64 " made %" PRIu64 " MB (was %" PRIu64 " MB): %" PRIu64 " MB given back to the kernel",
            g_ih.base, g_ih.host / MB, g_ih.was / MB, (g_ih.was - g_ih.host) / MB);
    else if (g_ih.override)
        LOG("   the kernel heap was not made smaller (%s; heap region at 0x%" PRIx64 ")", rcs(g_ih.shrink_rc), g_ih.base);

    dump_info();
    dump_memmap();
    const u64 a_reached = probe_a();
    probe_b();
    probe_c(a_reached);

    LOG("== launcher");
    LOG("   envHasNextLoad: %s", envHasNextLoad() ? "yes (\"Quit to launcher\" can relaunch this program)" : "no");
    const AppletType at = appletGetAppletType();
    LOG("   appletGetAppletType: %d (%s)", (int)at, applet_name(at));
    LOG("   envHasHeapOverride: %s", envHasHeapOverride() ? "yes" : "no");

    // the loader's heap made whole again, for the program it starts next
    int heap_whole = 1;
    if (g_ih.shrunk) {
        void *p = NULL;
        LOG("== -> svcSetHeapSize(%" PRIu64 " MB): the loader's heap made whole again", g_ih.was / MB);
        u64 t0 = tick();
        Result rc = svcSetHeapSize(&p, g_ih.was);
        if (R_FAILED(rc)) {
            heap_whole = 0;
            LOG("   failed: %s", rcs(rc));
        } else {
            LOG("   done in %" PRIu64 " us", us(tick() - t0));
        }
    }
    if (g_unreleased) LOG("WARNING: something above could not be released (search for \"failed\")");
    // Anything left mapped or locked, or a heap not made whole, and the homebrew menu would be started
    // on a broken heap: the process ends instead of returning to the loader.
    const int exit_process = !heap_whole || g_unreleased;
    LOG("memspike done");
    if (!exit_process)
        LOG("press + to exit");
    else
        LOG("%s: + closes the program (svcExitProcess), not back to the homebrew menu",
            !heap_whole ? "the loader's heap could not be made whole" : "something could not be released");

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(NULL);
    }
    if (g_log) fclose(g_log);
    g_log = NULL;
    consoleExit(NULL);
    if (exit_process) svcExitProcess();
    return 0;
}
