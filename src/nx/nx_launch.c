#include "nx_launch.h"
#include "nx_heap.h"
#include "nx_log.h"
#include <inttypes.h>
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

_Noreturn void nx_fatal(const char *msg)
{
    nx_logf("nx: FATAL: %s", msg);
    /* The error applet needs an application (libounce error.h: with 10.0.0+ it triggers a fatalerr otherwise). */
    if (appletGetAppletType() == AppletType_Application) {
        ErrorApplicationConfig c;
        if (R_SUCCEEDED(errorApplicationCreate(&c, "ff7-recomp-nx cannot start", msg))) {
            const Result rc = errorApplicationShow(&c);
            nx_logf("nx: error applet shown (rc 0x%x)", (unsigned)rc);
        } else {
            nx_logf("nx: error applet could not be created; the message is in the log only");
        }
    }
    exit(1);   /* atexit: logs closed, marker removed, heap restored (M2-R6) */
}
