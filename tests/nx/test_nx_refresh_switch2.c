/* src/nx/nx_refresh.c as Switch 2 builds it: no lock and no clock, whatever FF7_PACE says; one line when it is set. */
#include "nx_refresh.h"
#include "nx_log.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_log[1024];
void nx_logf(const char *fmt, ...)
{
    const size_t n = strlen(g_log);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_log + n, sizeof g_log - n, fmt, ap);
    va_end(ap);
}
int main(void)
{
    /* it links with no ff7_pace.c: nothing there can turn the lock on */
    unsetenv("FF7_PACE");
    nx_refresh_setup();
    nx_refresh_pump(0);
    if (g_log[0]) { printf("FAIL: unset, but: %s\n", g_log); return 1; }
    setenv("FF7_PACE", "1", 1);
    nx_refresh_setup();
    nx_refresh_pump(1);
    nx_refresh_close();
    if (strcmp(g_log, "nx: pace: FF7_PACE=1: ignored: Switch 2's own screen follows the frames")) { printf("FAIL: %s\n", g_log); return 1; }
    printf("test_nx_refresh_switch2: ok\n");
    return 0;
}
