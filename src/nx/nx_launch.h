/* nx launch: the launch check (title takeover, memory), env.txt and the fatal path. The pure parts are nx_pure.h. */
#ifndef NX_LAUNCH_H
#define NX_LAUNCH_H
#include "nx_pure.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Gathers applet type, SystemResourceSizeTotal and the heap override, logs them and returns nx_launch_problem's answer. */
const char *nx_launch_check(void);

/* Logs msg to nx.log, shows it through the error applet (when running as an application), restores the heap, exits. */
_Noreturn void nx_fatal(const char *msg);

#ifdef __cplusplus
}
#endif
#endif
