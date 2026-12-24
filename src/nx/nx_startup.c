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

#include <switch.h>

/* nx_guest_window.c (nx_game_platform, which needs pcrecomp's guest_mem): a weak reference, so an NRO without it
 * links. The game NRO and the bring-up both have it (they call nx_guest_window_* themselves). */
extern void nx_guest_window_install_release(void) __attribute__((weak));

static nx_erpt_report g_reps[4];

/* The error reports since `from` into g_reps: how many, -1 when erpt:r could not be asked (logged). */
static int read_reports(const char *why, int64_t from)
{
    nx_logf("nx: %s; looking for error reports from %" PRId64 "%s", why, from, from ? "" : " (time unknown: any age)");
    const int r = nx_erpt_reports_since(from, g_reps, 4);
    if (r < 0) nx_logf("nx: the error-report service (erpt:r) could not be asked");
    return r;
}

/* r reports in g_reps (read_reports), logged and appended to crash.txt; nothing when r < 0. */
static void write_crash_report(const char *why, int64_t from, const char *trail_last, const char *note, int r)
{
    nx_erpt_report *const reps = g_reps;
    if (r < 0) return;
    if (r == 0) nx_logf("nx: no error report since then");
    FILE *f = fopen(NX_LOG_DIR "/crash.txt", "a");
    if (f) {
        fprintf(f, "==== crash report read back at clock %lld: %s ====\n", (long long)time(NULL), why);
        if (trail_last && trail_last[0]) fprintf(f, "last boot stage before this start: %s\n", trail_last);
        if (note && note[0]) fprintf(f, "%s\n", note);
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

/* The error reports written since `from` (user system clock; 0: any age), logged and appended to crash.txt with why
 * they were looked for (appended, never overwritten: a second crash keeps the first's reports; the header says when
 * they were read back). trail_last, when known, is the last boot stage reached before this start (boot_stage.txt):
 * where the failed load stopped. note, when given, is one more header line (where the crashed run's log was kept). */
static void report_crash_since(const char *why, int64_t from, const char *trail_last, const char *note)
{
    write_crash_report(why, from, trail_last, note, read_reports(why, from));
}

/* src -> dst, replacing it (Horizon's rename does not overwrite, so a copy over a removed target), synced. Returns the
 * bytes copied, -1 if src could not be read or dst written. */
static long long copy_file(const char *src, const char *dst)
{
    static char buf[64 * 1024];
    FILE *in = fopen(src, "rb");
    if (!in) return -1;
    unlink(dst);
    FILE *out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return -1;
    }
    long long total = 0;
    int bad = 0;
    for (size_t n; (n = fread(buf, 1, sizeof buf, in)) > 0; total += (long long)n)
        if (fwrite(buf, 1, n, out) != n) { bad = 1; break; }
    bad |= ferror(in);
    fflush(out);
    fsync(fileno(out));
    bad |= fclose(out) != 0;
    fclose(in);
    return bad ? -1 : total;
}

/* The crashed run's ff7.log (the game's output, the watchdog's lines among it) is kept before the game's next start
 * moves it to ff7.prev.log (and the start after that deletes it). Only when the marker says the run wrote ff7.log (the
 * game mode): after a launcher crash ff7.log is an older run's. Where it goes depends on the error reports: a crash of
 * this program (nx_erpt_fields_say_crash) -> ff7.crash.log, replacing the last crash's; an unclean end without one (the
 * game closed from HOME, a hang the player closed, the power cut) -> ff7.closed.log, so it never replaces a real
 * crash's log; erpt:r not answering -> ff7.crash.log, as before the reports were looked at. On Switch 1 the system writes no
 * error report of such a crash (Q-S1c-1), but its exception handler runs and leaves a line in nx.log: that is a crash too, as
 * is the main thread's abort line. Which of the two logs has it: this start may already have renamed nx.log to nx.prev.log. */
static void report_previous_crash(void)
{
    const char *why = "the previous run did not exit cleanly";
    const int r = read_reports(why, nx_log_prev_boot_time());
    u64 self = 0;
    if (R_FAILED(svcGetInfo(&self, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0))) self = 0;
    const int handler = nx_log_prev_exception();
    int crashed = r < 0 || handler;
    for (int k = 0; k < r && !crashed; k++) crashed = nx_erpt_fields_say_crash(g_reps[k].fields, self);
    const char *kept = crashed ? "ff7.crash.log" : "ff7.closed.log";
    const char *how = handler ? "its crash is in nx.log or nx.prev.log" : r < 0 ? "the error reports could not be read"
                      : crashed ? "a crash report of this program" : "no crash report of this program";
    char note[320] = "";
    if (nx_log_prev_wrote_ff7log()) {
        char dst[96];
        snprintf(dst, sizeof dst, NX_LOG_DIR "/%s", kept);
        const long long n = copy_file(NX_LOG_DIR "/ff7.log", dst);
        /* FF7_TRAIL's file (src/host/ff7_trail.h), when the run wrote one: kept beside it, trail.crash.txt or
         * trail.closed.txt. A run without the trail leaves the last kept one as it was. */
        char trail_dst[96], trail_note[96] = "";
        snprintf(trail_dst, sizeof trail_dst, NX_LOG_DIR "/trail.%s.txt", crashed ? "crash" : "closed");
        if (access(NX_LOG_DIR "/trail.txt", F_OK) == 0) {
            const long long t = copy_file(NX_LOG_DIR "/trail.txt", trail_dst);
            if (t >= 0) {
                snprintf(trail_note, sizeof trail_note, "; its trail as trail.%s.txt (%lld bytes)", crashed ? "crash" : "closed", t);
                unlink(NX_LOG_DIR "/trail.txt");   /* a later run without the trail must not keep this one again */
            }
        }
        if (n >= 0)
            snprintf(note, sizeof note, "the crashed run's ff7.log kept as %s (%lld bytes; %s)%s", kept, n, how, trail_note);
        else
            snprintf(note, sizeof note, "the crashed run's ff7.log could not be kept as %s (not read, or not written; %s)",
                     kept, how);
    } else {
        snprintf(note, sizeof note, "the crashed run wrote no ff7.log of its own (the launcher, or before the game's log "
                                    "opened): ff7.crash.log and ff7.closed.log, if any, are unchanged");
    }
    nx_logf("nx: %s", note);
    write_crash_report(why, nx_log_prev_boot_time(), NULL, note, r);
}

void nx_startup_report_failed_relaunch(int64_t from, const char *what, const char *trail_last)
{
    report_crash_since(what, from, trail_last, NULL);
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
    if (getenv("FF7_GUEST_BASE") || getenv("FF7_GUEST_GUARD") || getenv("FF7_GUEST_BACKEND"))
        nx_logf("nx: FF7_GUEST_BASE/FF7_GUEST_GUARD/FF7_GUEST_BACKEND in env.txt ignored: the guest window is mapped during "
                "static initialisation, before env.txt is read");
}
