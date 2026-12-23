#include "nx_launch.h"
#include "nx_heap.h"
#include "nx_log.h"
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <switch.h>

/* What the launch check looks at. Usable from static initialisation on: the applet type is known once libnx's
 * __appInit has run (before any constructor), and the rest are svcGetInfo and the loader's environment. */
static Result gather(nx_launch_info *li)
{
    li->applet_type = (int)appletGetAppletType();
    u64 sysres = 0;
    const Result rc = svcGetInfo(&sysres, InfoType_SystemResourceSizeTotal, CUR_PROCESS_HANDLE, 0);
    li->sys_resource = R_SUCCEEDED(rc) ? sysres : 0;
    li->heap_override = nx_heap_override_size();
    return rc;
}

const char *nx_launch_refusal_now(void)
{
    nx_launch_info li = {0, 0, 0};
    gather(&li);
    return nx_launch_refusal(&li, nx_heap_problem());
}

const char *nx_launch_check(void)
{
    nx_launch_info li = {0, 0, 0};
    const Result rc = gather(&li);
    nx_logf("nx: launch check: applet type %d, SystemResourceSizeTotal %" PRIu64 " MB (rc 0x%x), heap override %" PRIu64 " MB",
            li.applet_type, li.sys_resource / NX_MB, (unsigned)rc, li.heap_override / NX_MB);
    return nx_launch_problem(&li);
}

/* Not an application (the error applet would trigger a fatalerr): the message on the console, A, B or Plus to leave.
 * stdout must still be the console, so the launch check runs before nx_log_redirect_stdio. */
static void show_on_console(const char *msg)
{
    consoleInit(NULL);
    printf("ff7-recomp-nx\n\n%s\n\nPress A, B or + to exit.\n", msg);
    consoleUpdate(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    /* padInitialize zeroes the old state, so a button still held from the hbmenu launch would count as pressed on
     * the first update: take that one before the loop, and dismiss only on a button newly pressed after it. */
    padUpdate(&pad);
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & (HidNpadButton_A | HidNpadButton_B | HidNpadButton_Plus)) break;
        consoleUpdate(NULL);
    }
    consoleExit(NULL);
}

int nx_on_main_thread(void)
{
    return threadGetCurHandle() == envGetMainThreadHandle();
}

/* The game NRO's nx_exit.c: the park watchdog waits while the dialog is up. A weak reference: the other NROs have none. */
extern void nx_exit_hold_watchdog(int on) __attribute__((weak));

/* The message shown: the error applet as an application; otherwise on the console from the main thread, the log alone
 * from another. */
static void show_fatal(const char *msg)
{
    if (appletGetAppletType() == AppletType_Application) {
        ErrorApplicationConfig c;
        /* the dialog shows msg itself: not hidden behind "Details" */
        if (R_SUCCEEDED(errorApplicationCreate(&c, msg, msg))) {
            const Result rc = errorApplicationShow(&c);
            nx_logf("nx: error applet shown (rc 0x%x)", (unsigned)rc);
        } else {
            nx_logf("nx: error applet could not be created; the message is in the log only");
        }
    } else if (!nx_on_main_thread()) {
        /* the console's loop pumps appletMainLoop, which only the main thread does (M2-R25) */
        nx_logf("nx: not an application and not the main thread: the message is in the log only");
    } else {
        if (nx_log_stdio_redirected()) nx_logf("nx: stdout was already redirected: the console message may not show");
        show_on_console(msg);
        nx_logf("nx: console message dismissed");
    }
}

/* The game NRO's nx_freeze.c (FF7_PERF's freeze watcher): it ends before anything else. Weak: the other NROs have none. */
extern void nx_freeze_stop(const char *why) __attribute__((weak));

_Noreturn void nx_fatal(const char *msg)
{
    nx_log_play(0);
    if (nx_freeze_stop) nx_freeze_stop("a fatal message");
    nx_logf("nx: FATAL: %s", msg);
    nx_log_sync_game();   /* ff7.log's buffered lines: the pump's sync does not run while the dialog is up */
    /* a parked thread's exit-hung watchdog (nx_exit.c) must not end the process under the dialog */
    if (nx_exit_hold_watchdog && nx_on_main_thread()) nx_exit_hold_watchdog(1);
    show_fatal(msg);
    if (nx_exit_hold_watchdog && nx_on_main_thread()) nx_exit_hold_watchdog(0);
    /* atexit: heap restored, then logs closed and marker removed (M2-R6). Off the main thread, the game NRO's
     * __wrap_exit hands the exit to the main thread and parks this one (M2-R30). */
    exit(1);
}

_Noreturn void nx_fatal_before_main(const char *what)
{
    /* a launch that cannot work is the likelier cause, and its text says what to do */
    const char *refusal = nx_launch_refusal_now();
    char msg[512];
    if (refusal)
        snprintf(msg, sizeof msg, "%s", refusal);
    else
        snprintf(msg, sizeof msg, "ff7-recomp-nx could not start: %s. Details: sdmc:/ff7-recomp-nx/logs/nx.log.", what);
    nx_logf("nx: FATAL before main: %s", msg);
    show_fatal(msg);
    /* _exit, not exit: static initialisation was cut short, so no destructor of its may run. On the game NRO it is
     * __wrap__exit, which releases the guest window and restores the loader's heap before returning to the loader. */
    _exit(1);
}

/* ---- a static_fatal after main (M2-R39) ---- */

static atomic_int g_main_started;
static atomic_int g_fatal_state;   /* 0 none, 1 a thread is writing the message, 2 ready */
static char g_fatal_msg[256];

void nx_launch_set_main_started(void) { atomic_store(&g_main_started, 1); }

const char *nx_fatal_handoff_message(void)
{
    return atomic_load_explicit(&g_fatal_state, memory_order_acquire) == 2 ? g_fatal_msg : NULL;
}

_Noreturn void nx_fatal_static(const char *what)
{
    const int route = nx_static_fatal_route(atomic_load(&g_main_started), nx_on_main_thread());
    if (route == NX_FATAL_BEFORE_MAIN) nx_fatal_before_main(what);
    char msg[256];
    snprintf(msg, sizeof msg, "ff7-recomp-nx stopped: %s. Details: sdmc:/ff7-recomp-nx/logs/nx.log.", what);
    if (route == NX_FATAL_DIALOG_NOW) nx_fatal(msg);
    /* another thread (the game's): the message goes to the main thread, which shows it from its pump; the exit(1)
     * below is the handoff (nx_exit.c: this thread's teardown, then it parks) and main takes it (nx_main.c) */
    int none = 0;
    if (atomic_compare_exchange_strong(&g_fatal_state, &none, 1)) {
        snprintf(g_fatal_msg, sizeof g_fatal_msg, "%s", msg);
        atomic_store_explicit(&g_fatal_state, 2, memory_order_release);
    }
    nx_log_play(0);
    nx_logf("nx: FATAL after main, off the main thread: %s; handing it to the main thread", msg);
    exit(1);
}
