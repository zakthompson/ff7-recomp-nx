#include "nx_startup.h"
#include "nx_erpt.h"
#include "nx_heap.h"
#include "nx_launch.h"
#include "nx_log.h"
#include "nx_pure.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

/* nx_guest_window.c (nx_game_platform, which needs pcrecomp's guest_mem): a weak reference, so an NRO without it
 * links. The game NRO and the bring-up both have it (they call nx_guest_window_* themselves). */
extern void nx_guest_window_install_release(void) __attribute__((weak));

/* The error reports written since `from` (user system clock; 0: any age), logged and appended to crash.txt with why
 * they were looked for (appended, never overwritten: a second crash keeps the first's reports; the header says when
 * they were read back). trail_last, when known, is the last boot stage reached before this start (boot_stage.txt):
 * where the failed load stopped. */
static void report_crash_since(const char *why, int64_t from, const char *trail_last)
{
    static nx_erpt_report reps[4];
    nx_logf("nx: %s; looking for error reports from %" PRId64 "%s", why, from, from ? "" : " (time unknown: any age)");
    const int r = nx_erpt_reports_since(from, reps, 4);
    if (r < 0) {
        nx_logf("nx: the error-report service (erpt:r) could not be asked");
        return;
    }
    if (r == 0) nx_logf("nx: no error report since then");
    FILE *f = fopen(NX_LOG_DIR "/crash.txt", "a");
    if (f) {
        fprintf(f, "==== crash report read back at clock %lld: %s ====\n", (long long)time(NULL), why);
        if (trail_last && trail_last[0]) fprintf(f, "last boot stage before this start: %s\n", trail_last);
        if (r == 0) fprintf(f, "no error report since %" PRId64 "\n", from);
    }
    for (int k = 0; k < r; k++) {
        char tm[32] = "?";
        const time_t t = (time_t)reps[k].when;
        struct tm g;
        if (gmtime_r(&t, &g)) strftime(tm, sizeof tm, "%Y-%m-%d %H:%M:%S", &g);
        const char *code = reps[k].code[0] ? reps[k].code : "(no ErrorCode field)";
        nx_logf("nx: error report %d/%d: %s: %s (report time %" PRId64 ", %s UTC; type %u, %u bytes)", k + 1, r, code,
                nx_erpt_meaning(reps[k].code), reps[k].when, tm, reps[k].type, reps[k].size);
        nx_logf("nx: error report %d/%d fields: %s", k + 1, r, reps[k].fields);
        if (f)
            fprintf(f, "error %s: %s\nreport time: %" PRId64 " (%s UTC, the console's user clock); type %u, %u bytes\n"
                       "fields: %s\n",
                    code, nx_erpt_meaning(reps[k].code), reps[k].when, tm, reps[k].type, reps[k].size, reps[k].fields);
    }
    if (f) {
        fputs("\n", f);
        fflush(f);
        fsync(fileno(f));
        fclose(f);
    }
}

static void report_previous_crash(void)
{
    report_crash_since("the previous run did not exit cleanly", nx_log_prev_boot_time(), NULL);
}

void nx_startup_report_failed_relaunch(int64_t from, const char *what, const char *trail_last)
{
    report_crash_since(what, from, trail_last);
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
