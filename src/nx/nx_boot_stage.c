/* nx_boot_stage.c - logs/boot_stage.txt, the stages each load and exit of the game NRO reached (nx_boot_stage.h). */
#include "nx_boot_stage.h"
#include "nx_heap_priv.h"
#include "nx_log.h"
#include "nx_pure.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <switch.h>

#define STAGE_PATH NX_LOG_DIR "/" NX_BOOT_STAGE_FILE
#define STAGE_FS_PATH "/ff7-recomp-nx/logs/" NX_BOOT_STAGE_FILE   /* the same file, as the fs service names it */

static uint64_t now_ms(void) { return armGetSystemTick() * 1000 / armGetSystemTickFreq(); }

/* The exit's own fs session (userAppExit to the last stage), so the stages after fsExit are kept: a session of its own
 * on fsp-srv, outside libnx's service guards. libounce's _serviceGuardCloseAll closes every guarded service still open
 * (its fs one included, whatever its count), so a file opened through libnx's fs calls would go dead there. Raw IPC as
 * libnx's fs.c does it: fsp-srv 1 SetCurrentProcess, 18 OpenSdCardFileSystem; IFileSystem 8 OpenFile; IFile 1 Write,
 * 4 GetSize. The session is not a domain, so each object is a handle of its own and closing them needs nothing else. */
static Service g_xsrv, g_xfs, g_xfile;
static s64 g_xoff;
static int g_xopen;

static Result xfile_write(const void *buf, u64 size)
{
    const struct { u32 option; u32 pad; s64 offset; u64 size; } in = {FsWriteOption_Flush, 0, g_xoff, size};
    const Result rc = serviceDispatchIn(&g_xfile, 1, in,
        .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_In | SfBufferAttr_HipcMapTransferAllowsNonSecure},
        .buffers = {{buf, size}});
    if (R_SUCCEEDED(rc)) g_xoff += (s64)size;
    return rc;
}

void nx_boot_stage(const char *stage)
{
    char line[256];
    if (nx_boot_stage_format(line, sizeof line, now_ms(), stage) != 0) return;
    const size_t len = strlen(line);
    if (g_xopen) {
        xfile_write(line, len);
        return;
    }
    const int fd = open(STAGE_PATH, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd < 0) return;
    if (write(fd, line, len) == (ssize_t)len) fsync(fd);
    close(fd);
}

static void exit_file_open(void)
{
    if (g_xopen || R_FAILED(smGetService(&g_xsrv, "fsp-srv"))) return;
    const u64 pid_placeholder = 0;   /* the kernel fills in the pid */
    Result rc = serviceDispatchIn(&g_xsrv, 1, pid_placeholder, .in_send_pid = true);
    if (R_SUCCEEDED(rc)) rc = serviceDispatch(&g_xsrv, 18, .out_num_objects = 1, .out_objects = &g_xfs);
    if (R_FAILED(rc)) {
        serviceClose(&g_xsrv);
        return;
    }
    static char path[FS_MAX_PATH];
    snprintf(path, sizeof path, "%s", STAGE_FS_PATH);
    const u32 mode = FsOpenMode_Write | FsOpenMode_Append;
    rc = serviceDispatchIn(&g_xfs, 8, mode,
                           .buffer_attrs = {SfBufferAttr_HipcPointer | SfBufferAttr_In | SfBufferAttr_FixedSize},
                           .buffers = {{path, FS_MAX_PATH}}, .out_num_objects = 1, .out_objects = &g_xfile);
    if (R_SUCCEEDED(rc)) {
        rc = serviceDispatchOut(&g_xfile, 4, g_xoff);
        if (R_FAILED(rc)) serviceClose(&g_xfile);
    }
    if (R_FAILED(rc)) {
        serviceClose(&g_xfs);
        serviceClose(&g_xsrv);
        return;
    }
    g_xopen = 1;
}

static void exit_file_close(void)
{
    if (!g_xopen) return;
    g_xopen = 0;
    serviceClose(&g_xfile);
    serviceClose(&g_xfs);
    serviceClose(&g_xsrv);
}

/* ---- a load ---- */

/* libounce's __appInit calls __nx_win_init right after sdmc is mounted and the cwd set: the earliest point this load
 * can write to the card. The directories may not exist on a first start. */
extern void __real___nx_win_init(void);
void __wrap___nx_win_init(void)
{
    mkdir(NX_DIR, 0777);
    mkdir(NX_LOG_DIR, 0777);
    char s[96];
    snprintf(s, sizeof s, "load: sdmc mounted (in __appInit; %" PRIu64 " ms after __libnx_initheap)",
             g_nx_ih.start_tick ? (armGetSystemTick() - g_nx_ih.start_tick) * 1000 / armGetSystemTickFreq() : 0);
    nx_boot_stage(s);
    __real___nx_win_init();
}

/* libnx's weak hook, the last thing __appInit does (sm, applet, hid, time, fs and the window are up) */
void userAppInit(void)
{
    char s[224];
    const char *args = envHasArgv() ? (const char *)envGetArgv() : "";
    snprintf(s, sizeof s, "load: userAppInit (libnx's start-up done), argv: %.150s", args ? args : "");
    nx_boot_stage(s);
}

/* the first of the static initialisers this NRO adds (libounce's malloc set-up is 101; nx_main.c's refuse_early 200;
 * FFNx's guest window and the C++ statics come after) */
__attribute__((constructor(102))) static void stage_static_init(void) { nx_boot_stage("load: static initialisation begins"); }

void nx_boot_stage_main(int argc, char **argv)
{
    char s[224];
    int at = snprintf(s, sizeof s, "load: main (static initialisation done), argc %d:", argc);
    for (int i = 0; i < argc && argv && at > 0 && (size_t)at < sizeof s; i++)
        at += snprintf(s + at, sizeof s - at, " %s", argv[i] ? argv[i] : "(null)");
    nx_boot_stage(s);
}

static char g_before[256];

const char *nx_boot_trail_before_this_load(void) { return g_before; }

void nx_boot_trail_log(void)
{
    static char text[16384];
    size_t got = 0;
    FILE *f = fopen(STAGE_PATH, "r");
    if (!f) {
        nx_logf("nx: boot trail: %s not found (errno %d)", STAGE_PATH, errno);
        return;
    }
    /* the tail when it is larger than the buffer: the latest stages matter */
    if (fseek(f, 0, SEEK_END) == 0) {
        const long size = ftell(f);
        if (size > (long)sizeof text - 1) fseek(f, size - (long)(sizeof text - 1), SEEK_SET);
        else fseek(f, 0, SEEK_SET);
    }
    got = fread(text, 1, sizeof text - 1, f);
    text[got] = 0;
    fclose(f);
    unsigned lines = 0;
    for (const char *p = text; *p; p++) lines += *p == '\n';
    nx_logf("nx: boot trail (%s, %u line(s), oldest first; this load began at t=%" PRIu64 "):", STAGE_PATH, lines,
            g_nx_ih.start_tick * 1000 / armGetSystemTickFreq());
    for (char *p = text; *p;) {
        char *end = strchr(p, '\n');
        if (end) *end = 0;
        if (*p) nx_logf("nx: boot trail: %s", p);
        if (!end) break;
        *end = '\n';
        p = end + 1;
    }
    if (nx_boot_trail_last_before(text, g_nx_ih.start_tick * 1000 / armGetSystemTickFreq(), g_before, sizeof g_before))
        nx_logf("nx: boot trail: the last stage before this load: %s", g_before);
    else
        nx_logf("nx: boot trail: no stage from before this load");
    /* emptied: the next start sees only what came after this one */
    FILE *w = fopen(STAGE_PATH, "w");
    if (w) fclose(w);
}

/* ---- the exit (old NRO), after the atexit handlers: nx.log is closed ---- */

static atomic_int g_gpu_early, g_win_early;
static unsigned g_settle_ms;

void nx_boot_set_exit_settle_ms(unsigned ms) { g_settle_ms = ms; }

/* nx_services.c (the borealis launcher): releases the launcher's exit lock. A weak reference: the stub has none. */
extern void nx_launcher_libnx_exit(void) __attribute__((weak));

/* libnx's weak hook, the first thing __appExit does. Game and launcher mode alike: the stages, and in launcher mode the
 * exit lock's release (nx_services.c, ruling M4b-R4/R5 as amended). */
void userAppExit(void)
{
    nx_boot_stage("exit: libnx's exit begins (userAppExit; the atexit handlers are done)");
    if (nx_launcher_libnx_exit) {
        nx_launcher_libnx_exit();
        nx_boot_stage("exit: the launcher's userAppExit part done (exit lock released if it was held)");
    }
    exit_file_open();
}

extern void __real___nx_gpu_exit(void);
void __wrap___nx_gpu_exit(void)
{
    if (atomic_load(&g_gpu_early)) {
        nx_boot_stage("exit: __nx_gpu_exit skipped (run early by the launcher)");
        return;
    }
    nx_boot_stage("exit: __nx_gpu_exit begins (Mesa NVK's native GPU device)");
    __real___nx_gpu_exit();
    nx_boot_stage("exit: __nx_gpu_exit done");
}

extern void __real___nx_win_exit(void);
void __wrap___nx_win_exit(void)
{
    if (atomic_load(&g_win_early)) {
        nx_boot_stage("exit: __nx_win_exit skipped (run early by the launcher)");
        return;
    }
    nx_boot_stage("exit: __nx_win_exit begins (the default window, vi2 layer)");
    __real___nx_win_exit();
    nx_boot_stage("exit: __nx_win_exit done");
}

extern void __real_appletExit(void);
void __wrap_appletExit(void)
{
    nx_boot_stage("exit: appletExit begins (fs, time and hid closed)");
    __real_appletExit();
    nx_boot_stage("exit: appletExit done");
}

extern void __real__serviceGuardCloseAll(void);
void __wrap__serviceGuardCloseAll(void)
{
    nx_boot_stage("exit: _serviceGuardCloseAll begins (sm closed)");
    __real__serviceGuardCloseAll();
    nx_boot_stage("exit: _serviceGuardCloseAll done");
}

/* the last call before __nx_exit hands the process back to hbloader */
extern void __real__threadReleaseExited(void);
void __wrap__threadReleaseExited(void)
{
    __real__threadReleaseExited();
    if (g_settle_ms) {
        char s[64];
        snprintf(s, sizeof s, "exit: settle pause %u ms (FF7NX_L_SETTLE_MS)", g_settle_ms);
        nx_boot_stage(s);
        svcSleepThread((int64_t)g_settle_ms * 1000000);
    }
    nx_boot_stage("exit: back to hbloader next (__nx_exit)");
    exit_file_close();
}

void nx_boot_gpu_exit_early(void)
{
    const u64 t0 = armGetSystemTick();
    nx_logf("nx: launcher A/B: __nx_gpu_exit now (FF7NX_L_GPUEXIT=early; Mesa's messages go to launcher.log)");
    nx_boot_stage("launcher: __nx_gpu_exit early begins");
    atomic_store(&g_gpu_early, 1);
    __real___nx_gpu_exit();
    nx_boot_stage("launcher: __nx_gpu_exit early done; __nx_win_exit early begins");
    nx_logf("nx: launcher A/B: __nx_gpu_exit returned after %" PRIu64 " ms; __nx_win_exit now",
            (armGetSystemTick() - t0) * 1000 / armGetSystemTickFreq());
    atomic_store(&g_win_early, 1);
    __real___nx_win_exit();
    nx_boot_stage("launcher: __nx_win_exit early done");
    nx_logf("nx: launcher A/B: __nx_win_exit returned (%" PRIu64 " ms in all)",
            (armGetSystemTick() - t0) * 1000 / armGetSystemTickFreq());
}
