/* nx pure helpers: no Horizon includes, so tools/test_nx_pure.sh builds them with the Mac's cc. */
#ifndef NX_PURE_H
#define NX_PURE_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NX_MB ((uint64_t)1 << 20)
/* The loader's heap limits per console. Switch 2 keeps the whole 2 GB guest window's share (plus the 48 MB system
 * resource and kernel); Switch 1 has about 3.2 GB in title takeover, so it keeps a guest budget instead (final, S1a
 * Task 7, measured in Q-S1-3/Q-S1-4: host 2048 MB, keep 256 MB for a 48 MB guest peak, min host 674 MB). */
typedef struct {
    uint32_t default_host_mb;   /* the host's share of the loader's heap by default */
    uint32_t keep_mb;           /* what stays for the guest memory + system resource + kernel */
    uint32_t min_host_mb;       /* below this the launch is refused */
} nx_heap_limits;

nx_heap_limits nx_heap_limits_for(int switch2);   /* pure: both consoles' values, testable on the Mac */
nx_heap_limits nx_heap_limits_current(void);      /* nx_heap_limits_for(1) under __SWITCH2__, else (0) */

typedef struct { uint64_t host_bytes, give_back_bytes; } nx_heap_plan;

/* How the loader's heap (override_bytes) is split: the host keeps want_host_bytes (rounded up to granule, capped
 * at the override), the rest goes back to the kernel for the guest window. Under lim->keep_mb left, the host
 * share shrinks to keep it; if the host would then be under lim->min_host_mb, host_bytes is 0 (refuse). */
nx_heap_plan nx_heap_split(uint64_t override_bytes, uint64_t want_host_bytes, uint64_t granule,
                           const nx_heap_limits *lim);

typedef struct { int applet_type; uint64_t sys_resource; uint64_t heap_override; } nx_launch_info;

/* NULL when the launch is fine, else the text to show the user. */
const char *nx_launch_problem(const nx_launch_info *);

/* Why the launch is refused, as nx_startup finds it: nx_launch_problem first (applet mode: the heap split may have
 * failed for that reason too), then heap_problem (nx_heap_problem: the split itself), else NULL.
 * nx_main.c asks it before static initialisation, which maps the guest window (final review I1). */
const char *nx_launch_refusal(const nx_launch_info *li, const char *heap_problem);

/* ff7_boot_and_run's host codes (src/host/ff7_boot.h FF7_BOOT_ERR_*: the boot failed before the game's entry ran). */
#define NX_BOOT_ERR_GAME_DIR 66   /* chdir to the game folder */
#define NX_BOOT_ERR_MEMORY 70     /* the guest window, the game's arena or its VirtualAlloc region */
#define NX_BOOT_ERR_EXE 71        /* ff7_en.exe could not be mapped */
#define NX_BOOT_ERR_FFNX 72       /* FFNx's DllMain refused the exe (not a version it knows) */

/* The message for a boot that failed with host code `code` (the error applet shows it): what failed, the code, and
 * what to do. Any other code gets a generic text naming it. Writes at most n bytes (always ended); returns the
 * length written. */
int nx_boot_failure_message(int code, char *buf, size_t n);

/* A short name for the log: "the game folder", "the game's memory", "loading the exe", "FFNx refused the exe",
 * else "unknown". */
const char *nx_boot_failure_name(int code);

/* The atexit heap restore (M2-R40), by the rule nx_exit_finish follows: 1 only when the guest window's release
 * (nx_guest_window_release: 0 released, nonzero failed) left nothing mapped. A failed release means the heap
 * restore is skipped and the process ends. */
int nx_heap_restore_allowed(int release_rc);

/* Where a static_fatal (FFNx's guest static block) goes (M2-R39): before main, the static-initialisation path
 * (nx_fatal_before_main); after main on the main thread, nx_fatal at once; after main on another thread, the
 * message is handed to the main thread (an exit handoff) and the thread parks, main shows nx_fatal. */
enum { NX_FATAL_BEFORE_MAIN, NX_FATAL_DIALOG_NOW, NX_FATAL_HANDOFF };
int nx_static_fatal_route(int main_started, int on_main);

/* KEY=VALUE lines ('#' starts a comment line) -> setenv; returns the number set, -1 if the file can't be opened. */
int nx_env_load(const char *path);

/* The `running` marker's text is "running <unix time>\n" (the user system clock at boot); returns the time, 0 if absent. */
int64_t nx_marker_time(const char *text);

/* 1 when a line after the marker's first is exactly "ff7.log" (nx_log_redirect_stdio adds it: the run's output went to
 * ff7.log, so after an unclean end that file is the crashed run's own), else 0. */
int nx_marker_wrote_ff7log(const char *text);

/* 1 when nx.log's end (its last bytes, before this start writes to it) has, after the last start's header, the exception
 * handler's line ("nx: EXCEPTION ...", nx_initheap.c) or the main thread's abort line (nx_exit.c __wrap_abort): the previous run
 * crashed. The first on Switch 1 only: there the system's error reports have nothing of such a crash (Q-S1c-1), and on
 * Switch 2 no fault reaches the handler. */
int nx_log_tail_exception(const char *tail);

/* Whether a report's fields (nx_erpt_report.fields, "key=value; ...") are a crash of this program: CrashReportFlag=true
 * and ProgramId equal to self (16 hex digits; self 0, unknown: the flag alone). A close from HOME writes none: the
 * crashed run's ff7.log is then kept as ff7.closed.log, never over a real crash's ff7.crash.log. */
int nx_erpt_fields_say_crash(const char *fields, uint64_t self);

/* The error-report list (erpt:r, newest first): count at +0, entry k at +8+k*0x70, its time (s64) at +0x40 in the
 * entry. Fills idx with the entries (up to max, and the newest 12) written no earlier than `from` - 5 s (from 0: no
 * bound), stopping at the first older one. Returns how many. */
#define NX_ERPT_ENTRY 0x70u
#define NX_ERPT_WHEN 0x40u
uint32_t nx_erpt_candidates(const uint8_t *list, int64_t from, uint32_t max, uint32_t *idx);

/* A report's body (erpt:r IReport::Read) is a msgpack map of fields. nx_erpt_error_code copies its "ErrorCode"
 * string (e.g. "2168-0002") into code (cn bytes): 1 found, 0 not. nx_erpt_fields writes the map's top-level fields as
 * "key=value; " (strings as they are, integers in decimal, binary data as hex (its first 16 bytes), arrays and maps as
 * "[n]") into out (on bytes, always ended, cut short when full) and returns how many fields it wrote; a body cut off
 * mid-field ends the list there. */
int nx_erpt_error_code(const uint8_t *rep, size_t n, char *code, size_t cn);
uint32_t nx_erpt_fields(const uint8_t *rep, size_t n, char *out, size_t on);

/* Task 10 E2: a report body's "ProgramId" field (erpt writes it as a 16-digit hex string): 1 and *pid, or 0 and *pid 0
 * when the body has none or it is not 1-16 hex digits. */
int nx_erpt_program_id(const uint8_t *rep, size_t n, uint64_t *pid);

/* Task 10 E2: which of n reports (newest first; pid[k] each one's ProgramId, 0 unknown) the read-back keeps, at most max:
 * the reports of `self` (this process's ProgramId) first, the newest of them when there are more than max, then the newest
 * others to fill. idx gets the kept positions, newest first; returns how many. self 0: the newest max. */
uint32_t nx_erpt_prefer(const uint64_t *pid, uint32_t n, uint64_t self, uint32_t max, uint32_t *idx);

/* What an error code means, in words: the processor faults (2168-xxxx), libnx's own stops (2345-xxxx), the homebrew
 * loader's (2347-xxxx) and the kernel's (2001-xxxx); anything else "an error code this program does not know". */
const char *nx_erpt_meaning(const char *code);

/* ---- M4a: one NRO, two modes (rulings M4a-R1..R3) ----
 * A start with no arguments, or with --launcher, runs the launcher; --play runs the game. Play and Quit to launcher
 * restart the NRO through the loader's next load (envSetNextLoad), never by a hand-over inside the process.
 * FF7NX_RELAUNCH=0 (env.txt) restores M3: a start with no arguments runs the game, and no next load is ever set. */
typedef enum { NX_MODE_UNSET = 0, NX_MODE_LAUNCHER, NX_MODE_GAME } nx_mode;

/* Where the process goes after its exit. NX_NEXT_HBMENU is an explicit request for hbmenu (Quit to hbmenu): it
 * overrides the game mode's default of LAUNCHER, and sets no next load. */
typedef enum { NX_NEXT_NONE = 0, NX_NEXT_LAUNCHER, NX_NEXT_PLAY, NX_NEXT_HBMENU } nx_next;

#define NX_NRO_PATH "sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro"
/* hbloader's next-load buffers: the path 512 bytes, the argv text 2048 (libnx's envSetNextLoad copies into them
 * unbounded, so what goes in must fit) */
#define NX_NEXT_LOAD_PATH_MAX 512u
#define NX_NEXT_LOAD_ARGV_MAX 2048u

/* The mode from main's arguments (argv[1] on): --play gives GAME, --launcher LAUNCHER; no argument gives LAUNCHER
 * when relaunch_on, else GAME. An unknown argument counts as none, and why names it. why (n bytes, may be NULL) says
 * why for the log: "--play", "--launcher", "no arguments", or "unknown argument <arg>: as no arguments". */
nx_mode nx_mode_from_args(int argc, char *const argv[], int relaunch_on, char *why, size_t n);

/* The NRO's own path for the next load: argv[0] when it starts with "sdmc:/", ends with ".nro" and fits hbloader's
 * path buffer (under NX_NEXT_LOAD_PATH_MAX bytes), else NX_NRO_PATH. */
const char *nx_self_path(int argc, char *const argv[]);
/* nx_self_path, and why (n bytes, may be NULL) for the log: "argv[0]", or why the default NX_NRO_PATH stands in
 * ("no argv[0]: the default", "argv[0] \"<arg>\" is not an sdmc:/ .nro path: the default", "argv[0] is <n> bytes,
 * over the loader's <max>: the default"). */
const char *nx_self_path_why(int argc, char *const argv[], char *why, size_t n);

/* The next load's argv text: "\"<self>\" --play" (PLAY) or "\"<self>\" --launcher" (LAUNCHER). 0, or -1 for NONE,
 * for HBMENU (no next load) or when it does not fit in n bytes (out is then empty). */
int nx_next_load_argv(nx_next next, const char *self, char *out, size_t n);

/* Where an exit goes, in this order: relaunch off, NONE; a request (Play, Quit to launcher, Quit to hbmenu) wins;
 * the game with no request (its own exit, a boot failure) goes to the LAUNCHER; the launcher, or an exit before the
 * mode is known (UNSET), with no request goes to hbmenu (NONE), so nothing loops. */
nx_next nx_exit_target(nx_mode mode, nx_next requested, int relaunch_on);

/* logs/nextload.txt, written just before a next load is set and consumed by the next start (the relaunch's time):
 * "tick=<u64> target=<play|launcher> time=<s64>\n" (time: the user system clock when it was set; 0 unknown).
 * format: 0, or -1 for NONE and HBMENU (no file is written for them) or when it does not fit. parse: 0 and the tick
 * and target, or -1; parse_ex also gives the time (0 when the file has none: the format before M4b fix round 4). */
int nx_nextload_format(char *out, size_t n, uint64_t tick, nx_next t, int64_t when);
int nx_nextload_parse(const char *text, uint64_t *tick, nx_next *t);
int nx_nextload_parse_ex(const char *text, uint64_t *tick, nx_next *t, int64_t *when);

/* M4b Task 2 round 7 (Q-M4b-3): the launcher's focus numbers, appended to nextload.txt by the same write (nx_exit.c),
 * so a FAILED RELAUNCH line on the next start can print the dead start's timeline (launcher.log is remade at each
 * start). la: library applets the launcher showed (the system keyboard); focus_ms: how long focus had been InFocus
 * just before exit(); msgs: applet messages finish() drained before exit(). Round 8 adds fm: the launcher's
 * FF7NX_L_FOCUSMODE arm ("default" or "sdl"; at most 7 characters of a-z, 0-9, _ and -), so a FAILED RELAUNCH line
 * names the arm; an empty fm is left out of the line.
 * format_note: nx_nextload_format's text, then " la=<u> focus_ms=<u64> msgs=<u>[ fm=<s>]" when note is not NULL (NULL
 * gives exactly nx_nextload_format's text). parse_note: 1 and the note when the file has la, focus_ms and msgs (fm
 * empty when the file has none: round 7's format); 0 and a zeroed note when it has not (the formats before round 7, a
 * game exit's, or one cut short); -1 when the file is not understood (nx_nextload_parse_ex fails). note may be NULL.
 * nx_nextload_parse_ex reads all formats. */
typedef struct { unsigned la; uint64_t focus_ms; unsigned msgs; char fm[8]; } nx_nextload_note;
int nx_nextload_format_note(char *out, size_t n, uint64_t tick, nx_next t, int64_t when, const nx_nextload_note *note);
int nx_nextload_parse_note(const char *text, nx_nextload_note *note);

/* M4b Task 2 round 7 (Q-M4b-3 Fix B): the launcher's Play gate. Play goes ahead only once focus has been InFocus for
 * settle_ms since the last focus change (or the last library applet's return), and never while a library applet is
 * open. now_ms, last_change_ms: milliseconds since the console's boot; last_change_ms 0: no change since the start's
 * first InFocus. focus: AppletFocusState (1 InFocus, 2 OutOfFocus, 3 Background). la_open: a library applet is showing.
 * settle_ms: FF7NX_L_SETTLE_MS (0: the control arm, go whenever InFocus and no library applet is open).
 * REFUSE: a library applet is open. WAIT: not InFocus (*wait_left_ms: settle_ms, the settle starts once focus is
 * back), or InFocus for less than settle_ms (*wait_left_ms: exactly what is left), or a change stamped after now (a
 * clock oddity: the whole settle_ms). GO: settled (*wait_left_ms 0). wait_left_ms may be NULL. */
typedef enum { NX_SETTLE_GO = 0, NX_SETTLE_WAIT, NX_SETTLE_REFUSE } nx_settle;
nx_settle nx_play_settle(uint64_t now_ms, uint64_t last_change_ms, int focus, int la_open, unsigned settle_ms,
                         unsigned *wait_left_ms);
/* "go", "wait", "refuse" ("?" for anything else). */
const char *nx_play_settle_name(nx_settle s);

/* What this start was asked to be, from main's arguments as nx_mode_from_args reads them: NX_NEXT_PLAY for --play,
 * NX_NEXT_LAUNCHER for --launcher, NX_NEXT_NONE for neither (hbmenu passes no argument). */
nx_next nx_start_target(int argc, char *const argv[]);

/* A nextload.txt found at a start (M4b fix round 4). A relaunch that worked starts with its target's argument and
 * consumes the file; one that died before its main left the file, and the next start (from hbmenu) finds it with an
 * argument that does not match. */
typedef enum {
    NX_RELAUNCH_BAD = -1,   /* not understood */
    NX_RELAUNCH_OK = 0,     /* this start is that relaunch */
    NX_RELAUNCH_FAILED,     /* this start is not: the relaunch died before its main */
    NX_RELAUNCH_STALE,      /* its tick is from before the console's last boot */
} nx_relaunch;
/* text: the file; started_as: nx_start_target; now_tick/freq: armGetSystemTick and its frequency; now_time: the user
 * system clock (0 unknown). Gives the target, the milliseconds since the next load was set (0 when STALE) and when it
 * was set on the user clock (the file's time, else now_time less the elapsed seconds; 0 when neither is known). Any
 * out pointer may be NULL. */
nx_relaunch nx_relaunch_check(const char *text, nx_next started_as, uint64_t now_tick, uint64_t freq, int64_t now_time,
                              nx_next *target, uint64_t *ms, int64_t *set_time);

/* logs/boot_stage.txt (M4b fix round 4): one line per stage a load or an exit reached, "t=<ms since the console's
 * boot> <stage>\n", appended and flushed as it happens, so a load that dies leaves its last stage on the card.
 * format: 0, or -1 when it does not fit (out is then empty). last_before: the last line whose t is below before_ms
 * (this start's first moment), without its newline, into out (n bytes): 1 found, 0 none (lines not starting with t=
 * are skipped). */
int nx_boot_stage_format(char *out, size_t n, uint64_t ms, const char *stage);
int nx_boot_trail_last_before(const char *text, uint64_t before_ms, char *out, size_t n);

/* ---- M4b fix round 5: memory the launcher lent out, still lent at its exit ----
 * One block of svcQueryMemory over the launcher's malloc arena (the loader's heap override, which the next load of the
 * NRO reuses at the same addresses). libnx's tmemClose frees a buffer it allocated (the socket service's transfer
 * memory, Perm_None) as soon as it has closed its own handle, without waiting for the service to let go; the blocking
 * software keyboard's work buffer is freed by swkbdClose the same way. Until the holder lets go the block stays
 * borrowed and unreadable, and the next load's malloc can hand it out.
 * type, attr, perm: MemoryInfo's (MemType_*, MemAttr_*, Perm_*). The kinds: */
enum {
    NX_LEASE_LENT = 1,     /* MemAttr_IsBorrowed: transfer memory or a mapped stack, the owner's access reduced */
    NX_LEASE_IPC = 2,      /* MemAttr_IsIpcMapped: a request in flight with a buffer here */
    NX_LEASE_DEVICE = 4,   /* MemAttr_IsDeviceMapped: mapped for the GPU or another device */
    NX_LEASE_PERM = 8,     /* heap whose permission is not read-write, with no borrow to explain it */
};
/* The kinds of one block; 0 for ordinary memory and for every type other than MemType_Heap (0x05). */
unsigned nx_lease_kinds(uint32_t type, uint32_t attr, uint32_t perm);
/* 1 when the launcher waits for the block before its exit: lent or IPC-mapped (the holder gives both back on its own
 * time). Device mappings and odd permissions are only logged. */
int nx_lease_must_wait(unsigned kinds);
/* "lent+ipc+device+perm" (the kinds present, in that order) or "none", into out (n bytes). */
const char *nx_lease_name(unsigned kinds, char *out, size_t n);

/* ---- M4b fix round 6: the launcher's Play fail-safe ----
 * Address ranges [addr, addr + size). A thread's stack is heap that svcMapMemory mirrored (libounce's threadCreate),
 * so its source shows as lent (MemAttr_IsBorrowed) until threadClose, and svcQueryMemory merges it with a lent
 * neighbour of the same attributes. The scans therefore take the registered threads' stacks out of each lent block by
 * range: nx_exit.c's way out already deals with every thread (a live one ends the process, an ended one is closed
 * before the return to the loader), so a stack is never a lease the next load inherits. */
typedef struct { uint64_t addr, size; } nx_range;
/* The parts of [addr, addr + size) that no range of ex[0..nex) covers, in address order: the first max of them into
 * out (out may be NULL when max is 0). *bytes (may be NULL) gets the total size of all the parts, stored or not.
 * Returns how many parts there are (it may exceed max). Ranges of ex may overlap each other and need no order. */
size_t nx_range_residual(uint64_t addr, uint64_t size, const nx_range *ex, size_t nex, nx_range *out, size_t max,
                         uint64_t *bytes);
/* 1 when [addr, addr + size) shares a byte with one of r[0..n), else 0 (an empty range shares none). */
int nx_range_overlaps(uint64_t addr, uint64_t size, const nx_range *r, size_t n);

/* Where the fail-safe looks: at Play, while borealis is still up (the menu sounds and the sockets just closed), only
 * at the memory the launcher saw a service take (nx_services.c's lease watch: the sockets, audren, the keyboard);
 * after the teardown, at the whole arena. */
typedef enum { NX_FS_AT_PLAY = 1, NX_FS_AFTER_TEARDOWN = 2 } nx_fs_stage;
typedef enum {
    NX_FS_PROCEED = 0,          /* as before: Play goes ahead, the exit sets its next load */
    NX_FS_DIALOG_STAY,          /* at Play: no teardown and no next load; borealis says why, and Play stays disabled */
    NX_FS_NO_NEXT_LOAD_WAIT,    /* after the teardown: no next load and no return to hbmenu; the process stays alive
                                 * until the system asks it to exit (HOME -> Close), then exit() with no next load */
    NX_FS_NO_NEXT_LOAD_EXIT,    /* after the teardown, the system already asked the program to exit (borealis' last
                                 * applet loop took the request): no next load, and exit() at once (the stay would
                                 * never see the request again and the exit lock's 15 s would end the process) */
} nx_fs_action;
/* The decision. checked: the scan ran (0: the loader gave no heap override, so nothing is known: proceed, as before);
 * still: blocks still lent or IPC-mapped once the wait was over (0: clean, whether or not some had to be waited for);
 * target: where the exit would go; failsafe_on: FF7NX_L_FAILSAFE (0: the old behaviour, always proceed);
 * exit_requested: the system's exit request (HOME -> Close) reached the launcher's applet loop already. At Play only a
 * Play is judged (exit_requested is not looked at: a request then is still queued). After the teardown only a Play or
 * Launcher target (each sets a next load of this NRO, whose heap starts where the launcher's did): with the exit
 * already requested it gets no next load and exits at once, clean or not (the process is being closed: a next load
 * would only race the system's end of it); else held means no next load and wait. An exit to hbmenu (none, hbmenu)
 * proceeds. */
nx_fs_action nx_failsafe_action(nx_fs_stage stage, int checked, unsigned still, nx_next target, int failsafe_on,
                                int exit_requested);
/* "proceed", "dialog-and-stay", "no-next-load-and-wait", "no-next-load-exit" ("?" for anything else). */
const char *nx_failsafe_action_name(nx_fs_action a);

/* L7 (Task 8 fix round 1): after a Play the fail-safe refused, whether the launcher opens the socket service again so
 * the downloads carry on. sockets_open: still open (a refusal before the fail-safe closed them); exit_chosen: Quit or
 * another exit is already chosen; exit_requested: the system asked the program to exit (HOME -> Close); socket_lease_held:
 * 1 when the socket service's own transfer memory is among the leases still held (tmemClose gave it back to malloc,
 * so a new buffer could land on memory bsd still maps), 0 when not, -1 when unknown (no heap override: nothing reuses
 * the heap). Checked in that order. */
typedef enum {
    NX_REOPEN_YES = 0,              /* opened again: the downloads carry on */
    NX_REOPEN_ALREADY_OPEN,         /* never closed: the downloads carry on */
    NX_REOPEN_SKIP_SOCKET_LEASE,    /* kept closed: the downloads wait for the next start */
    NX_REOPEN_SKIP_EXIT_REQUESTED,  /* kept closed: the process is being closed */
    NX_REOPEN_SKIP_EXIT_CHOSEN,     /* kept closed: the launcher is ending */
} nx_reopen_action;
nx_reopen_action nx_reopen_sockets_action(int sockets_open, int exit_chosen, int exit_requested, int socket_lease_held);
/* What the log line names ("reopened", "still open", "kept closed: ..."; "?" for anything else). */
const char *nx_reopen_sockets_action_name(nx_reopen_action a);
/* 1 when the sockets are open after the action (the downloads may run), else 0. */
int nx_reopen_sockets_online(nx_reopen_action a);

/* "none", "launcher", "play" or "hbmenu" ("?" for anything else). */
const char *nx_next_name(nx_next t);

/* ---- M4a: the TLS spike (bring-up, ruling M4a-R4) ----
 * One HTTPS GET as the bring-up's tls_check.c saw it: curl's code (CURLcode), the HTTP status, the body's size and
 * its first bytes (head: at most 15, NUL-ended; empty for no body). */
typedef struct { int curl_code; long http; size_t bytes; char head[16]; } nx_tls_result;

/* 1 for PASS, 0 for FAIL; why (n bytes, may be NULL) says why for the log line.
 * expect_refused 0: success expected, curl 0, http 200, bytes > 0, and head[0] one of expect_first (a set of
 * accepted first characters, "<" or "{["; NULL or "" accepts any).
 * expect_refused 1: the server's certificate must be refused, curl 60 (CURLE_PEER_FAILED_VERIFICATION) or 35
 * (CURLE_SSL_CONNECT_ERROR). curl 0 there fails with "certificate verification is off"; any other code proves no
 * refusal (the request never reached the handshake) and fails too. */
int nx_tls_verdict(const nx_tls_result *r, const char *expect_first, int expect_refused, char *why, size_t n);

/* ---- S1a (Q-S1-2 run 2): the GPU teardown's heap walk (nx_gpu_teardown.c) ----
 * One svcQueryMemory block (type: the MemoryState's low 8 bits, attr: MemoryAttribute, perm: Permission): 1 when it
 * earns a log line, being mapped and not plain heap (type 5 Heap, attr 0, perm 3 RW), else 0 (unmapped or plain). */
int nx_mem_block_odd(uint32_t type, uint32_t attr, uint32_t perm);
/* The attribute bits as text into buf (n bytes, always ended; cut if short): "none", or the set ones of "borrowed",
 * "ipc", "device", "uncached", "permlocked" (bits 0-4) joined by commas, then any other bits as one "0x.." value.
 * Returns buf. */
const char *nx_mem_attr_text(uint32_t attr, char *buf, size_t n);

/* ---- S1a (Q-S1-2 run 3): the bring-up's "still locked at exit" check ----
 * Where a heap-region block [addr, addr + size) lies against the NRO's own heap [lo, hi) (nx_heap_own: the loader's heap
 * override less the guest window's share). OWN: it overlaps [lo, hi); a lock there
 * (a thread stack's borrowed source, transfer memory) outlives the NRO, and the next NRO in hbloader's process
 * (hbmenu) faults on it (run 3: an unclosed std::thread's stack). BELOW: it ends at or below lo (hbloader's own: the
 * NRO image it mapped from the heap's start; hbloader releases it). ABOVE: it starts at or above hi (the guest window's
 * heap sources; its atexit release unmaps them). An empty block is BELOW (nothing to place); an unknown own heap
 * (hi <= lo) hides nothing: every non-empty block is OWN. An end past 2^64 is clamped. */
enum { NX_HEAP_PLACE_BELOW, NX_HEAP_PLACE_OWN, NX_HEAP_PLACE_ABOVE };
int nx_heap_place(uint64_t addr, uint64_t size, uint64_t lo, uint64_t hi);

/* ---- the free memory in newlib's malloc, without walking all of it (Switch 1; nx_heap.c) ----
 * bins is newlib's __malloc_av_ (mallocr.c, from dlmalloc 2.6): 128 bins of free chunks, each a ring through fd and bk with the
 * bin itself as its end. Bin 0 names the chunk at the heap's end. Bin 1 is no size: it holds what was left when malloc last
 * cut a chunk, however big, and the next requests are cut from it. In the others the larger chunks lie in the higher bins, and
 * within a bin fd goes from the largest down. mallinfo() adds up all of them. Here: the chunk at the end, bin 1, then from the
 * largest down, until there are `enough` bytes or `most` chunks were looked at. So the return value is at least `enough`, or
 * at most the free bytes there are; short of them by whatever lies beyond the first `most` chunks, each of them no larger than the last
 * one counted. *seen: the chunks looked at. The caller holds malloc's lock. */
uint64_t nx_newlib_free(void *const *bins, uint64_t enough, unsigned most, unsigned *seen);

typedef struct nx_newlib {
    void (*lock)(void), (*unlock)(void);   /* malloc's */
    char *(*heap_end)(void);               /* sbrk(0): it writes the end it has read back, so only under malloc's lock, or a malloc that
                                            * grows the heap meanwhile is undone, and the next ones return NULL */
    const char *limit;                     /* how far the heap can grow */
    void *const *bins;                     /* NULL: not to be looked at */
} nx_newlib;
/* The free bytes of the heap: what it never grew into, then nx_newlib_free. One moment's: malloc's lock is held from the first to the last,
 * and nothing else is called meanwhile. */
uint64_t nx_newlib_look(const nx_newlib *h, uint64_t enough, unsigned most);

/* The one-shot test crash (S1c, Q-S1c-1): config/test_crash_once.txt's text (n bytes, need not end in 0) gives the
 * seconds after the first drawn frame: a whole number, leading and trailing white space allowed. Empty, anything
 * else, or a value outside 1..3600 gives the default, NX_TEST_CRASH_DEFAULT_S. */
#define NX_TEST_CRASH_DEFAULT_S 20
unsigned nx_test_crash_seconds(const char *text, size_t n);

#ifdef __cplusplus
}
#endif
#endif
