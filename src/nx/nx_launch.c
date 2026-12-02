#include "nx_launch.h"
#include "nx_heap.h"
#include "nx_log.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include <switch.h>

const char *nx_launch_check(void)
{
    nx_launch_info li = {0, 0, 0};
    li.applet_type = (int)appletGetAppletType();
    u64 sysres = 0;
    const Result rc = svcGetInfo(&sysres, InfoType_SystemResourceSizeTotal, CUR_PROCESS_HANDLE, 0);
    li.sys_resource = R_SUCCEEDED(rc) ? sysres : 0;
    li.heap_override = nx_heap_override_size();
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

_Noreturn void nx_fatal(const char *msg)
{
    nx_logf("nx: FATAL: %s", msg);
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
    /* atexit: heap restored, then logs closed and marker removed (M2-R6). Off the main thread, the game NRO's
     * __wrap_exit hands the exit to the main thread and parks this one (M2-R30). */
    exit(1);
}
