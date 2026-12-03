#include "nx_startup.h"
#include "nx_erpt.h"
#include "nx_heap.h"
#include "nx_launch.h"
#include "nx_log.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

/* nx_guest_window.c (nx_game_platform, which needs pcrecomp's guest_mem): a weak reference, so an NRO without it
 * links. The game NRO and the bring-up both have it (they call nx_guest_window_* themselves). */
extern void nx_guest_window_install_release(void) __attribute__((weak));

static void report_previous_crash(void)
{
    const int64_t from = nx_log_prev_boot_time();
    char what[256];
    int64_t when = 0;
    nx_logf("nx: the previous run did not exit cleanly; looking for its error report (from %" PRId64 "%s)", from,
            from ? "" : ": its boot time is unknown, so any age");
    const int r = nx_erpt_last_crash(what, sizeof what, from, &when);
    if (r == 1) {
        char tm[32] = "?";
        const time_t t = (time_t)when;
        struct tm g;
        if (gmtime_r(&t, &g)) strftime(tm, sizeof tm, "%Y-%m-%d %H:%M:%S", &g);
        nx_logf("nx: the previous run was ended by the system: %s (report time %" PRId64 ", %s UTC)", what, when, tm);
        /* appended, never overwritten: a second crash keeps the first's report. The header says when it was read back. */
        FILE *f = fopen(NX_LOG_DIR "/crash.txt", "a");
        if (f) {
            fprintf(f, "==== crash report read back at clock %lld ====\n%s\nreport time: %" PRId64 " (%s UTC, the console's user clock)\n\n",
                    (long long)time(NULL), what, when, tm);
            fflush(f);
            fsync(fileno(f));
            fclose(f);
        }
    } else if (r == 0) {
        nx_logf("nx: no program-fault report since then");
    } else {
        nx_logf("nx: the error-report service (erpt:r) could not be asked");
    }
}

void nx_startup(void) { nx_startup_ex(1); }

void nx_startup_ex(int redirect_stdio)
{
    const int stale = nx_log_init();
    nx_heap_install_restore();   /* after nx_log_init: runs first at exit, while nx.log is open */
    /* the guest window's release, right after the heap restore so it runs before it: every fatal from here on gives
     * the window back first (the game NRO's FFNx statics mapped it before main), and the restore can then succeed */
    if (nx_guest_window_install_release) nx_guest_window_install_release();
    nx_heap_log_boot();

    /* before the launch check: a refused launch's nx_fatal exits, which removes the marker, so a crash on the
     * previous run would otherwise never be read back */
    if (stale) report_previous_crash();

    const char *problem = nx_launch_check();
    if (problem) nx_fatal(problem);
    if (redirect_stdio) nx_log_redirect_stdio();   /* only now: a refusal in applet mode prints to the console */
    else nx_logf("nx: stdout/stderr not redirected at startup: the game mode sends them to ff7.log, the launcher keeps the console");
    if ((problem = nx_heap_problem()) != NULL) nx_fatal(problem);

    const int n = nx_env_load(NX_ENV_PATH);
    nx_logf("nx: env.txt (%s): %d variable(s) set%s", NX_ENV_PATH, n, n < 0 ? " (no file)" : "");
    if (getenv("FF7NX_HOST_HEAP_MB"))
        nx_logf("nx: FF7NX_HOST_HEAP_MB in env.txt ignored: the heap is split before env.txt is read; "
                "rebuild with -DFF7NX_HOST_HEAP_MB=N");
    /* guest_mem_init reads these from FFNx's static initialisation, before main (M3 F.5) */
    if (getenv("FF7_GUEST_BASE") || getenv("FF7_GUEST_GUARD"))
        nx_logf("nx: FF7_GUEST_BASE/FF7_GUEST_GUARD in env.txt ignored: the guest window is mapped during static "
                "initialisation, before env.txt is read");
}
