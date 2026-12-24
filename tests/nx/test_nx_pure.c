/* nx pure helpers (src/nx/nx_pure.c): heap split, launch check, env.txt loader; and the quick menu's pad hold
 * (src/host/ff7_pad_capture.h). Built by tools/test_nx_pure.sh. */
#include "nx_pure.h"
#include "nx_pad_map.h"
#include "nx_display.h"
#include "nx_display_target.h"
#include "nx_frames.h"
#include "nx_files.h"
#include "nx_exit_handoff.h"
#include "nx_thread_reg.h"
#include "nx_rumble.h"
#include "ff7_pad_capture.h"
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
#define MB NX_MB
#define MSG "Launch ff7-recomp-nx by holding R while starting a game (title takeover). Applet mode does not have enough memory."

static int test_nx_heap_split(void)
{
    const nx_heap_limits sw2 = nx_heap_limits_for(1);
    nx_heap_plan p = nx_heap_split(9001 * MB, 3072 * MB, 2 * MB, &sw2);
    CHECK(p.host_bytes == 3072 * MB);
    CHECK(p.give_back_bytes == 9001 * MB - 3072 * MB);
    p = nx_heap_split(5000 * MB, 3072 * MB, 2 * MB, &sw2);
    CHECK(p.host_bytes == 2696 * MB);
    CHECK(5000 * MB - p.host_bytes == 2304 * MB);
    CHECK(p.give_back_bytes == 2304 * MB);
    p = nx_heap_split(3000 * MB, 3072 * MB, 2 * MB, &sw2);
    CHECK(p.host_bytes == 0 && p.give_back_bytes == 0);
    p = nx_heap_split(9001 * MB, 3071 * MB + 1, 2 * MB, &sw2);   /* odd request rounds up to 2 MB */
    CHECK(p.host_bytes == 3072 * MB);
    p = nx_heap_split(9001 * MB, 1025 * MB, 2 * MB, &sw2);
    CHECK(p.host_bytes == 1026 * MB);
    p = nx_heap_split(9001 * MB, 100 * MB, 2 * MB, &sw2);        /* under the 1024 MB floor: refuse */
    CHECK(p.host_bytes == 0);
    p = nx_heap_split(3400 * MB, 3072 * MB, 2 * MB, &sw2);       /* 3400-2304 = 1096 MB, still >= 1024 */
    CHECK(p.host_bytes == 1096 * MB);
    return 0;
}

static int test_heap_limits(void)
{
    const nx_heap_limits sw2 = nx_heap_limits_for(1), sw1 = nx_heap_limits_for(0);
    CHECK(sw2.default_host_mb == 3072 && sw2.keep_mb == 2304 && sw2.min_host_mb == 1024);
    /* Switch 1's final limits (S1a Task 7, controller ruling): host 2048 MB (every Switch 1 game run; heavy mods),
     * keep max(4 x 48 MB guest, 256), min host 674 (the measured 449 MB peak + 50%) */
    CHECK(sw1.default_host_mb == 2048 && sw1.keep_mb == 256 && sw1.min_host_mb == 674);
    nx_heap_plan p = nx_heap_split(8991 * MB, 3072 * MB, 2 * MB, &sw2);
    CHECK(p.host_bytes == 3072 * MB && p.give_back_bytes == 5919 * MB);
    p = nx_heap_split(2977 * MB, 2048 * MB, 2 * MB, &sw1);          /* Q-S1-4's handed heap: 2976-2048 >= 256 */
    CHECK(p.host_bytes == 2048 * MB && p.give_back_bytes == 929 * MB);
    p = nx_heap_split(2200 * MB, 2048 * MB, 2 * MB, &sw1);          /* shrinks the host to 2200-256 */
    CHECK(p.host_bytes == 1944 * MB && p.give_back_bytes == 256 * MB);
    p = nx_heap_split(900 * MB, 2048 * MB, 2 * MB, &sw1);           /* 900-256 = 644 < 674: refuse */
    CHECK(p.host_bytes == 0);
    /* nx_launch_problem takes no limits (console independent): the hold-R message for applet mode, tested once; a
     * title with no system resource memory (every Switch 1 title, Q-S1-1) is fine: the heap backs the guest window */
    nx_launch_info nores = { 0, 0, 2900 * MB };
    CHECK(nx_launch_problem(&nores) == NULL);
    nx_launch_info applet = { 3, 0, 2900 * MB };
    CHECK(nx_launch_problem(&applet) && strcmp(nx_launch_problem(&applet), MSG) == 0);
    return 0;
}

static int test_nx_launch_problem(void)
{
    nx_launch_info ok = { 0, 48 * MB, 9001 * MB };
    CHECK(nx_launch_problem(&ok) == NULL);
    nx_launch_info nores = { 0, 0, 9001 * MB };   /* title takeover, no system resource memory: the heap-backed window */
    CHECK(nx_launch_problem(&nores) == NULL);
    nx_launch_info applet = { 3, 48 * MB, 9001 * MB };
    CHECK(nx_launch_problem(&applet) && strcmp(nx_launch_problem(&applet), MSG) == 0);
    nx_launch_info applet_nores = { 3, 0, 9001 * MB };
    CHECK(nx_launch_problem(&applet_nores) && strcmp(nx_launch_problem(&applet_nores), MSG) == 0);
    return 0;
}

/* The refusal checked before static initialisation (nx_main.c's early constructor): the launch problem first (it is
 * the reason the heap split may also have failed), then the heap split's own problem, else none. */
static int test_nx_launch_refusal(void)
{
    const char *heap = "the heap the loader gave is too small";
    nx_launch_info ok = { 0, 48 * MB, 9001 * MB };
    nx_launch_info nores = { 0, 0, 9001 * MB };
    nx_launch_info applet = { 3, 48 * MB, 9001 * MB };
    CHECK(nx_launch_refusal(&ok, NULL) == NULL);
    CHECK(nx_launch_refusal(&ok, heap) == heap);
    CHECK(nx_launch_refusal(&nores, NULL) == NULL);
    CHECK(nx_launch_refusal(&nores, heap) == heap);
    CHECK(nx_launch_refusal(&applet, heap) && strcmp(nx_launch_refusal(&applet, heap), MSG) == 0);
    return 0;
}

/* ff7_boot_and_run's host codes (src/host/ff7_boot.h FF7_BOOT_ERR_*) -> the message nx_main shows. */
static int test_nx_boot_failure_message(void)
{
    char m[512];
    CHECK(nx_boot_failure_message(66, m, sizeof m) > 0);
    CHECK(strstr(m, "error 66") && strstr(m, "sdmc:/ff7-recomp-nx/game") && strstr(m, "builder"));
    CHECK(nx_boot_failure_message(70, m, sizeof m) > 0);
    CHECK(strstr(m, "error 70") && strstr(m, "memory") && strstr(m, "holding R"));
    CHECK(nx_boot_failure_message(71, m, sizeof m) > 0);
    CHECK(strstr(m, "error 71") && strstr(m, "ff7_en.exe") && strstr(m, "builder"));
    CHECK(nx_boot_failure_message(72, m, sizeof m) > 0);
    CHECK(strstr(m, "error 72") && strstr(m, "ff7_en.exe") && strstr(m, "1.02") && strstr(m, "FFNx.log"));
    CHECK(nx_boot_failure_message(5, m, sizeof m) > 0);          /* any other code: named, and where to look */
    CHECK(strstr(m, "error 5)") && strstr(m, "ff7.log"));
    CHECK(nx_boot_failure_message(-3, m, sizeof m) > 0 && strstr(m, "error -3)"));
    char small[16];
    CHECK(nx_boot_failure_message(72, small, sizeof small) > 0 && strlen(small) == sizeof small - 1);   /* cut, ended */
    CHECK(strcmp(nx_boot_failure_name(66), "the game folder") == 0);
    CHECK(strcmp(nx_boot_failure_name(72), "FFNx refused the exe") == 0);
    CHECK(strcmp(nx_boot_failure_name(9), "unknown") == 0);
    return 0;
}

static int test_nx_env_load(void)
{
    char path[] = "/tmp/test_nx_env_XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    const char *txt = "# a comment\n\nNXT_A=b=c\r\nNXT_B=\n#NXT_C=1\nnoequals\n=novalue\nNXT_D=x y\n";
    CHECK(write(fd, txt, strlen(txt)) == (ssize_t)strlen(txt));
    close(fd);
    unsetenv("NXT_A"); unsetenv("NXT_B"); unsetenv("NXT_C"); unsetenv("NXT_D");
    CHECK(nx_env_load(path) == 3);
    CHECK(getenv("NXT_A") && strcmp(getenv("NXT_A"), "b=c") == 0);
    CHECK(getenv("NXT_B") && getenv("NXT_B")[0] == 0);
    CHECK(getenv("NXT_C") == NULL);
    CHECK(getenv("NXT_D") && strcmp(getenv("NXT_D"), "x y") == 0);
    unlink(path);
    CHECK(nx_env_load("/nonexistent/env.txt") == -1);
    return 0;
}

static void put_report(uint8_t *list, uint32_t k, int64_t when)
{
    memcpy(list + 8 + k * NX_ERPT_ENTRY + NX_ERPT_WHEN, &when, 8);
}

static int test_nx_erpt_window(void)
{
    static uint8_t list[0x15E8];
    uint32_t idx[16];
    uint32_t count = 5;
    memcpy(list, &count, 4);
    put_report(list, 0, 1000); put_report(list, 1, 900); put_report(list, 2, 100);   /* newest first */
    put_report(list, 3, 90); put_report(list, 4, 80);
    CHECK(nx_erpt_candidates(list, 0, 16, idx) == 5);            /* no bound */
    CHECK(nx_erpt_candidates(list, 897, 16, idx) == 2);          /* 900 >= 897-5, 100 is older: stop */
    CHECK(idx[0] == 0 && idx[1] == 1);
    CHECK(nx_erpt_candidates(list, 905, 16, idx) == 2);          /* 900 >= 905-5 (inside the 5 s slack) */
    CHECK(nx_erpt_candidates(list, 906, 16, idx) == 1);          /* 900 < 901 */
    CHECK(nx_erpt_candidates(list, 5000, 16, idx) == 0);         /* all older: none */
    CHECK(nx_erpt_candidates(list, 0, 3, idx) == 3);             /* max */
    count = 40; memcpy(list, &count, 4);
    CHECK(nx_erpt_candidates(list, 0, 64, idx) == 12);           /* the newest 12 only */
    return 0;
}

static int test_nx_marker_time(void)
{
    CHECK(nx_marker_time("running 1764700000\n") == 1764700000);
    CHECK(nx_marker_time("running\n") == 0);
    CHECK(nx_marker_time("") == 0);
    CHECK(nx_marker_time(NULL) == 0);
    /* the game's line after the time: the time still reads */
    CHECK(nx_marker_time("running 1764700000\nff7.log\n") == 1764700000);
    return 0;
}

/* The marker's "ff7.log" line: the run sent its output to ff7.log (the game mode), so after a crash ff7.log is that
 * run's own and is worth keeping. */
static int test_nx_marker_wrote_ff7log(void)
{
    CHECK(nx_marker_wrote_ff7log("running 1764700000\nff7.log\n") == 1);
    CHECK(nx_marker_wrote_ff7log("running 1764700000\nff7.log") == 1);       /* no final newline */
    CHECK(nx_marker_wrote_ff7log("running 1764700000\r\nff7.log\r\n") == 1);
    CHECK(nx_marker_wrote_ff7log("running 1764700000\n") == 0);              /* the launcher, or before the redirect */
    CHECK(nx_marker_wrote_ff7log("running 1764700000\nff7.logs\n") == 0);    /* a whole line only */
    CHECK(nx_marker_wrote_ff7log("ff7.log 1764700000\n") == 0);              /* not the first line */
    CHECK(nx_marker_wrote_ff7log("") == 0);
    CHECK(nx_marker_wrote_ff7log(NULL) == 0);
    return 0;
}

/* nx.log's end: the exception handler's line (Switch 1, where erpt has no report of a homebrew's crash) in the last run */
static int test_nx_log_tail_exception(void)
{
    CHECK(nx_log_tail_exception("==== nx boot ==== (clock 1)\nnx: mode game (--play)\nnx: EXCEPTION desc 0x101 pc 0x7bad8e4fb4 lr 0x0\n") == 1);
    CHECK(nx_log_tail_exception("nx: frames: 600\nnx: EXCEPTION desc 0x101 pc 0x7b\nnx: reaped 1 detached thread(s)\n") == 1);   /* the run's start is further up */
    CHECK(nx_log_tail_exception("nx: EXCEPTION desc 0x101\n") == 1);
    CHECK(nx_log_tail_exception("nx: EXCEPTION desc 0x101\n==== nx boot ==== (clock 2)\nnx: mode game (--play)\n") == 0);   /* an older run's */
    CHECK(nx_log_tail_exception("nx: mode game (--play)\nnx: note: nx: EXCEPTION desc\n") == 0);   /* a whole line only */
    /* abort() on the main thread (nx_exit.c __wrap_abort): no fault, so no handler's line, and the process dies all the same */
    CHECK(nx_log_tail_exception("nx: mode game (--play)\nnx: abort() on the main thread, from 0x7b (NRO +0x10)\n") == 1);
    CHECK(nx_log_tail_exception("nx: abort() on the main thread, from 0x7b\n==== nx boot ==== (clock 2)\nnx: x\n") == 0);
    CHECK(nx_log_tail_exception("nx: note: nx: abort() on the main thread\n") == 0);
    CHECK(nx_log_tail_exception("nx: abort(134) on thread 0x1, not the main thread, from 0x7b\n") == 0);   /* that one exits */
    CHECK(nx_log_tail_exception("") == 0);
    CHECK(nx_log_tail_exception(NULL) == 0);
    return 0;
}

static int test_nx_erpt_fields_say_crash(void)
{
    const uint64_t self = 0x0400486024dec000ull;
    /* tonight's real crash (2168-0002) */
    CHECK(nx_erpt_fields_say_crash("CrashReportFlag=true; ErrorCode=2168-0002; ProgramId=0400486024dec000; "
                                   "AbortFlag=true; ApplicationAbortFlag=true", self) == 1);
    /* the error applet's report (static_fatal's "could not start"): no crash flag */
    CHECK(nx_erpt_fields_say_crash("ErrorCode=3--0000; ErrorDescription=ff7-recomp-nx could not start: x; "
                                   "ProgramId=0400486024dec000; AbortFlag=false", self) == 0);
    /* a system service's report written while the game was closed (pdm), no ProgramId of ours */
    CHECK(nx_erpt_fields_say_crash("ErrorCode=2155-8007; ThreadName=nn.pdmSrv.SyncPlayLog; AbortFlag=false", self) == 0);
    /* another program's crash */
    CHECK(nx_erpt_fields_say_crash("CrashReportFlag=true; ErrorCode=2168-0002; ProgramId=0100000000001000", self) == 0);
    /* a crash with no ProgramId field: not known to be ours */
    CHECK(nx_erpt_fields_say_crash("CrashReportFlag=true; ErrorCode=2168-0002", self) == 0);
    /* our ProgramId unknown (0): the crash flag alone */
    CHECK(nx_erpt_fields_say_crash("CrashReportFlag=true; ProgramId=0100000000001000", 0) == 1);
    CHECK(nx_erpt_fields_say_crash("CrashReportFlag=false; ProgramId=0400486024dec000", self) == 0);
    /* whole keys and values only */
    CHECK(nx_erpt_fields_say_crash("NotCrashReportFlag=true; ProgramId=0400486024dec000", self) == 0);
    CHECK(nx_erpt_fields_say_crash("CrashReportFlag=trueish; ProgramId=0400486024dec000", self) == 0);
    CHECK(nx_erpt_fields_say_crash("CrashReportFlag=true; ProgramId=0400486024dec0001", self) == 0);
    CHECK(nx_erpt_fields_say_crash("ProgramId=0400486024dec000; CrashReportFlag=true", self) == 1);   /* any order */
    CHECK(nx_erpt_fields_say_crash("", self) == 0);
    CHECK(nx_erpt_fields_say_crash(NULL, self) == 0);
    return 0;
}

/* HID bits (libnx HidNpadButton_*), written out so the pure code needs no Horizon header */
#define H_A (1ull << 0)
#define H_B (1ull << 1)
#define H_X (1ull << 2)
#define H_Y (1ull << 3)
#define H_STICKL (1ull << 4)
#define H_STICKR (1ull << 5)
#define H_L (1ull << 6)
#define H_R (1ull << 7)
#define H_ZL (1ull << 8)
#define H_ZR (1ull << 9)
#define H_PLUS (1ull << 10)
#define H_MINUS (1ull << 11)
#define H_LEFT (1ull << 12)
#define H_UP (1ull << 13)
#define H_RIGHT (1ull << 14)
#define H_DOWN (1ull << 15)

static int test_nx_pad_map_nintendo(void)
{
    CHECK(nx_pad_to_xinput(H_A, 0) == 0x2000);
    CHECK(nx_pad_to_xinput(H_B, 0) == 0x1000);
    CHECK(nx_pad_to_xinput(H_X, 0) == 0x8000);
    CHECK(nx_pad_to_xinput(H_Y, 0) == 0x4000);
    CHECK(nx_pad_to_xinput(H_PLUS, 0) == 0x10);
    CHECK(nx_pad_to_xinput(H_MINUS, 0) == 0x20);
    CHECK(nx_pad_to_xinput(H_L, 0) == 0x100);
    CHECK(nx_pad_to_xinput(H_R, 0) == 0x200);
    CHECK(nx_pad_to_xinput(H_UP, 0) == 0x1);
    CHECK(nx_pad_to_xinput(H_DOWN, 0) == 0x2);
    CHECK(nx_pad_to_xinput(H_LEFT, 0) == 0x4);
    CHECK(nx_pad_to_xinput(H_RIGHT, 0) == 0x8);
    CHECK(nx_pad_to_xinput(1ull << 4, 0) == 0x40);   /* StickL click is bit 4 in HidNpadButton */
    CHECK(nx_pad_to_xinput(1ull << 5, 0) == 0x80);
    CHECK(nx_pad_to_xinput(H_A | H_B, 0) == 0x3000);
    CHECK(nx_pad_to_xinput(H_ZL | H_ZR, 0) == 0);    /* triggers are analog, not buttons */
    CHECK(nx_pad_to_xinput(0, 0) == 0);
    return 0;
}

static int test_nx_pad_map_xbox(void)
{
    CHECK(nx_pad_to_xinput(H_A, 1) == 0x1000);
    CHECK(nx_pad_to_xinput(H_B, 1) == 0x2000);
    CHECK(nx_pad_to_xinput(H_X, 1) == 0x4000);
    CHECK(nx_pad_to_xinput(H_Y, 1) == 0x8000);
    CHECK(nx_pad_to_xinput(H_A | H_B, 1) == 0x3000);
    return 0;
}

static int test_nx_pad_triggers_sticks(void)
{
    CHECK(nx_trigger_to_xinput(H_ZL, 0) == 255 && nx_trigger_to_xinput(H_ZR, 0) == 0);
    CHECK(nx_trigger_to_xinput(H_ZR, 1) == 255 && nx_trigger_to_xinput(H_ZL, 1) == 0);
    int16_t lx, ly;
    nx_stick_to_xinput(32767, 32767, &lx, &ly);
    CHECK(lx == 32767 && ly == 32767);
    nx_stick_to_xinput(-32767, -32767, &lx, &ly);
    CHECK(lx == -32767 && ly == -32767);
    nx_stick_to_xinput(100000, -100000, &lx, &ly);      /* clamped */
    CHECK(lx == 32767 && ly == -32767);
    nx_stick_to_xinput(0, 0, &lx, &ly);
    CHECK(lx == 0 && ly == 0);
    return 0;
}

static int test_nx_keyboard_map(void)
{
    CHECK(nx_hid_key_to_dik(4) == 0x1E);     /* A */
    CHECK(nx_hid_key_to_dik(40) == 0x1C);    /* Return */
    CHECK(nx_hid_key_to_dik(41) == 0x01);    /* Escape */
    CHECK(nx_hid_key_to_dik(79) == 0xCD);    /* Right */
    CHECK(nx_hid_key_to_dik(0) == 0);
    CHECK(nx_hid_key_to_dik(255) == 0);
    return 0;
}

static int test_nx_display_change(void)
{
    nx_display d = {0, 0, 0};
    CHECK(nx_display_poll(&d, 1920, 1080) == 1 && d.changed == 1 && d.w == 1920 && d.h == 1080);
    CHECK(nx_display_poll(&d, 1920, 1080) == 0 && d.changed == 0);
    CHECK(nx_display_poll(&d, 3840, 2160) == 1 && d.w == 3840 && d.h == 2160);
    return 0;
}

/* the window size each console asks for (nx_display_target.c): Switch 1 docked 1080p, handheld 720p; Switch 2 leaves it to
 * the console (libounce's nwindowSetModeDimensions(0..) picks), so {0,0} */
static int test_display_target(void)
{
    nx_dims d = nx_display_target(0, 1);
    CHECK(d.w == 1920 && d.h == 1080);
    d = nx_display_target(0, 0);
    CHECK(d.w == 1280 && d.h == 720);
    d = nx_display_target(1, 1);
    CHECK(d.w == 0 && d.h == 0);
    d = nx_display_target(1, 0);
    CHECK(d.w == 0 && d.h == 0);
    return 0;
}

#define FS_IN 1
#define FS_OUT 2
#define FS_BG 3
static int test_nx_focus_park(void)
{
    int parked = 0;
    CHECK(nx_focus_step(&parked, FS_IN) == NX_RUN && !parked);
    CHECK(nx_focus_step(&parked, FS_BG) == NX_PARK && parked);
    CHECK(nx_focus_step(&parked, FS_BG) == NX_RUN && parked);     /* still parked: no repeat */
    CHECK(nx_focus_step(&parked, FS_IN) == NX_RESUME && !parked);
    CHECK(nx_focus_step(&parked, FS_OUT) == NX_RUN && !parked);   /* a library applet open: the game goes on */
    return 0;
}

/* write an empty file at dir/rel (rel's folders made first) */
static int touch_at(const char *dir, const char *rel)
{
    char p[512], *s;
    snprintf(p, sizeof p, "%s/%s", dir, rel);
    for (s = p + strlen(dir) + 1; (s = strchr(s, '/')) != NULL; s++) {
        *s = 0;
        mkdir(p, 0755);
        *s = '/';
    }
    FILE *f = fopen(p, "w");
    if (!f) return -1;
    fclose(f);
    return 0;
}

static int test_nx_required_files(void)
{
    char dir[] = "/tmp/test_nx_files_XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    /* the stage step's layout; kernel.bin in lower case, as the Steam release ships it */
    const char *files[] = { "ff7_en.exe", "data/lang-en/kernel/kernel.bin", "data/menu/menu_us.lgp",
                            "data/sound/audio.dat", "shaders/FFNx.flat.vk.vert", "FFNx.toml" };
    for (unsigned i = 0; i < sizeof files / sizeof files[0]; i++) CHECK(touch_at(dir, files[i]) == 0);
    CHECK(nx_first_missing(dir) == NULL);                   /* everything there (KERNEL.BIN matched case-insensitively) */
    char p[512];
    snprintf(p, sizeof p, "%s/FFNx.toml", dir);
    CHECK(unlink(p) == 0);
    const char *m = nx_first_missing(dir);
    CHECK(m && strcmp(m, "FFNx.toml") == 0);
    CHECK(touch_at(dir, "ffnx.TOML") == 0);                  /* any case counts */
    CHECK(nx_first_missing(dir) == NULL);
    snprintf(p, sizeof p, "%s/data/sound/audio.dat", dir);   /* the first missing in the checked order */
    CHECK(unlink(p) == 0);
    snprintf(p, sizeof p, "%s/shaders/FFNx.flat.vk.vert", dir);
    CHECK(unlink(p) == 0);
    m = nx_first_missing(dir);
    CHECK(m && strcmp(m, "data/sound/audio.dat") == 0);
    m = nx_first_missing("/nonexistent/ff7-recomp-nx/game");  /* no game folder at all: the exe is the first */
    CHECK(m && strcmp(m, "ff7_en.exe") == 0);
    return 0;
}

/* M2-R30: an exit from another thread is handed to the main thread; the parked thread's watchdog */
static int test_nx_exit_handoff(void)
{
    nx_exit_handoff h;
    nx_exit_handoff_init(&h);
    int code = -1;
    CHECK(!nx_exit_handoff_take(&h, 100, &code) && code == -1);       /* nothing posted: the pump goes on */
    CHECK(nx_exit_handoff_watch(&h, 100, 30, 100) == NX_EXIT_WAIT);   /* (not a poster's question yet) */

    CHECK(nx_exit_handoff_post(&h, 3, 1000));                          /* the game thread's exit(3) */
    CHECK(!nx_exit_handoff_post(&h, 1, 1001));                         /* a second thread's exit: it only parks */
    CHECK(nx_exit_handoff_watch(&h, 1029, 30, 100) == NX_EXIT_WAIT);   /* 29 ticks: the main thread may still come */
    CHECK(nx_exit_handoff_take(&h, 1010, &code) && code == 3);         /* the first code wins */
    CHECK(!nx_exit_handoff_take(&h, 1011, &code));                     /* taken once */
    CHECK(nx_exit_handoff_watch(&h, 1100, 30, 100) == NX_EXIT_WAIT);   /* taken: exit runs on the main thread */
    CHECK(nx_exit_handoff_watch(&h, 1109, 30, 100) == NX_EXIT_WAIT);
    CHECK(nx_exit_handoff_watch(&h, 1110, 30, 100) == NX_EXIT_EXIT_HUNG);   /* taken 100 ticks ago, still alive */

    nx_exit_handoff_init(&h);                                          /* the main thread never comes */
    CHECK(nx_exit_handoff_post(&h, NX_EXIT_ABORT_CODE, 5000));
    CHECK(nx_exit_handoff_watch(&h, 5029, 30, 100) == NX_EXIT_WAIT);
    CHECK(nx_exit_handoff_watch(&h, 5030, 30, 100) == NX_EXIT_NOT_TAKEN);
    CHECK(nx_exit_handoff_take(&h, 5031, &code) && code == 134);       /* late: still taken once */
    CHECK(NX_EXIT_ABORT_CODE == 134);

    /* a fatal dialog on the main thread (I1): taken, then up for far longer than the limit, the watchdog waits */
    nx_exit_handoff_init(&h);
    CHECK(nx_exit_handoff_post(&h, 1, 7000));
    CHECK(nx_exit_handoff_take(&h, 7010, &code) && code == 1);
    nx_exit_handoff_hold(&h, 1, 7010);
    CHECK(nx_exit_handoff_watch(&h, 7010 + 100, 30, 100) == NX_EXIT_WAIT);        /* the limit passed: still waits */
    CHECK(nx_exit_handoff_watch(&h, 7010 + 100000, 30, 100) == NX_EXIT_WAIT);     /* a long-read dialog */
    nx_exit_handoff_hold(&h, 0, 7010 + 100000);                                   /* dismissed: the exit now runs */
    CHECK(nx_exit_handoff_watch(&h, 7010 + 100099, 30, 100) == NX_EXIT_WAIT);     /* its own limit restarts */
    CHECK(nx_exit_handoff_watch(&h, 7010 + 100100, 30, 100) == NX_EXIT_EXIT_HUNG);
    return 0;
}

/* M2-R34: the threads the game NRO made (--wrap=threadCreate/threadClose), and how its exit ends */
static nx_thread_rec rec(void *t, uint32_t h, uint64_t tid)
{
    nx_thread_rec r;
    memset(&r, 0, sizeof r);
    r.thread = t;
    r.handle = h;
    r.tid = tid;
    r.creator[0] = 0x100 + tid;
    r.entry = 0x200 + tid;
    return r;
}

static int test_nx_thread_reg(void)
{
    static nx_thread_reg reg;   /* zero: empty */
    int a = 0, b = 0, c = 0, d = 0;
    nx_thread_rec ra = rec(&a, 10, 1), rb = rec(&b, 11, 2), rc = rec(&c, 12, 3);
    CHECK(nx_thread_reg_add(&reg, &ra) == 0 && nx_thread_reg_add(&reg, &rb) == 0 && nx_thread_reg_add(&reg, &rc) == 0);
    CHECK(reg.created == 3);
    CHECK(nx_thread_reg_mark_parked(&reg, 11) == 1);                 /* b posted an exit and parks */
    CHECK(nx_thread_reg_mark_parked(&reg, 99) == 0);                 /* not ours */
    CHECK(nx_thread_reg_remove(&reg, &a) == 1);                      /* threadClose(&a) */
    CHECK(nx_thread_reg_remove(&reg, &a) == 0);
    CHECK(nx_thread_reg_remove(&reg, &d) == 0);
    nx_thread_rec snap[8];
    int overflow = -1;
    const int n = nx_thread_reg_snapshot(&reg, snap, 8, &overflow);
    CHECK(n == 2 && overflow == 0);
    CHECK(snap[0].thread == &b && snap[0].parked && snap[1].thread == &c && !snap[1].parked);   /* order kept */
    nx_thread_rec one[1];
    CHECK(nx_thread_reg_snapshot(&reg, one, 1, &overflow) == 1 && overflow == 1);   /* more than fit: said */
    nx_thread_rec rd = rec(&d, 13, 4);
    rd.entry = rb.entry;                                             /* d: b's entry, another caller: its own kind */
    CHECK(nx_thread_reg_add(&reg, &rd) == 0);
    nx_thread_rec rd2 = rd;
    rd2.thread = &a;                                                 /* the same kind again (a's struct reused) */
    CHECK(nx_thread_reg_add(&reg, &rd2) == 0 && nx_thread_reg_remove(&reg, &a) == 1);
    nx_thread_kind kinds[8];
    uint32_t om = 9, oc = 9;
    CHECK(nx_thread_reg_kinds(&reg, kinds, 8, &om, &oc) == 4 && om == 0 && oc == 0);
    CHECK(kinds[0].entry == ra.entry && kinds[0].made == 1 && kinds[0].closed == 1);   /* a: made, closed */
    CHECK(kinds[1].made == 1 && kinds[1].closed == 0 && kinds[2].made == 1);
    CHECK(kinds[3].entry == rb.entry && kinds[3].creator[0] == rd.creator[0] && kinds[3].made == 2 && kinds[3].closed == 1);

    static nx_thread_reg full;
    for (int i = 0; i < NX_THREAD_REG_MAX; i++) {
        nx_thread_rec r = rec((char *)&full + i, (uint32_t)i, (uint64_t)i);
        CHECK(nx_thread_reg_add(&full, &r) == 0);
    }
    nx_thread_rec r = rec(&d, 1, 1);
    CHECK(nx_thread_reg_add(&full, &r) == -1 && full.overflow);      /* untracked from here: never "all ended" */
    nx_thread_kind k1[1];
    CHECK(nx_thread_reg_kinds(&full, k1, 1, &om, &oc) == 1 && full.nkinds == NX_THREAD_KINDS);
    CHECK(om == NX_THREAD_REG_MAX - NX_THREAD_KINDS);   /* kinds past the table counted apart (the 257th is kind 1) */
    return 0;
}

static int ended_yes(const nx_thread_rec *r) { (void)r; return 1; }
static int ended_no(const nx_thread_rec *r) { (void)r; return 0; }

static int test_nx_detach_marks(void)
{
    static nx_thread_reg reg;
    int a = 0, b = 0, c = 0, d = 0;
    nx_thread_rec ra = rec(&a, 10, 1), rb = rec(&b, 11, 2), rc = rec(&c, 12, 3);
    CHECK(nx_thread_reg_add(&reg, &ra) == 0 && nx_thread_reg_add(&reg, &rb) == 0 && nx_thread_reg_add(&reg, &rc) == 0);
    CHECK(nx_thread_reg_mark_detached(&reg, &b) == 1);
    CHECK(nx_thread_reg_mark_detached(&reg, &d) == 0);               /* not ours */
    nx_thread_rec snap[4];
    int overflow;
    CHECK(nx_thread_reg_snapshot(&reg, snap, 4, &overflow) == 3);
    CHECK(!snap[0].detached && snap[1].detached == 1 && !snap[2].detached);
    return 0;
}

static int test_nx_detach_reaper(void)
{
    static nx_thread_reg reg;
    static char things[300];
    for (int i = 0; i < 300; i++) {
        nx_thread_rec r = rec(&things[i], (uint32_t)i + 1, (uint64_t)i + 1);
        CHECK(nx_thread_reg_add(&reg, &r) == 0);
        CHECK(nx_thread_reg_mark_detached(&reg, &things[i]) == 1);
        void *out[4];
        const int n = nx_thread_reg_reapable(&reg, out, 4, ended_yes);
        CHECK(n == 1 && out[0] == &things[i]);
        CHECK(nx_thread_reg_remove(&reg, out[0]) == 1);              /* the join's threadClose */
    }
    CHECK(reg.overflow == 0 && reg.n == 0 && reg.created == 300);
    return 0;
}

static int test_nx_detach_not_ended(void)
{
    static nx_thread_reg reg;
    int a, b;
    nx_thread_rec ra = rec(&a, 10, 1), rb = rec(&b, 11, 2);
    CHECK(nx_thread_reg_add(&reg, &ra) == 0 && nx_thread_reg_add(&reg, &rb) == 0);
    CHECK(nx_thread_reg_mark_detached(&reg, &a) == 1);
    void *out[4];
    CHECK(nx_thread_reg_reapable(&reg, out, 4, ended_no) == 0);      /* detached but still running */
    CHECK(nx_thread_reg_reapable(&reg, out, 4, ended_yes) == 1 && out[0] == &a);   /* b is not detached: never reaped */
    return 0;
}

static int g_joins, g_lefts;
static void join_stub(void *t, void *ctx) { (void)t; (void)ctx; g_joins++; }   /* leaves the entry registered */
static void left_stub(void *t, void *ctx) { (void)t; (void)ctx; g_lefts++; }

static int test_nx_reaper_failed_join_bounded(void)
{
    static nx_thread_reg reg;
    static char things[40];
    for (int i = 0; i < 40; i++) {
        nx_thread_rec r = rec(&things[i], (uint32_t)i + 1, (uint64_t)i + 1);
        CHECK(nx_thread_reg_add(&reg, &r) == 0 && nx_thread_reg_mark_detached(&reg, &things[i]) == 1);
    }
    g_joins = g_lefts = 0;
    CHECK(nx_thread_reg_reap_pass(&reg, ended_yes, join_stub, left_stub, NULL) == 0);
    CHECK(g_joins == 16 && g_lefts == 16);                           /* one pass, at most 16, no loop */
    CHECK(nx_thread_reg_reap_pass(&reg, ended_yes, join_stub, left_stub, NULL) == 0);
    CHECK(g_joins == 32 && g_lefts == 32);                           /* the 16 that failed are not retried */
    CHECK(reg.n == 40);
    return 0;
}

static int test_nx_exit_decision(void)
{
    nx_thread_tally t;
    CHECK(nx_exit_decision(NULL, 0, 0, &t) == NX_EXIT_TO_LOADER && t.live == 0);   /* no thread ever made */
    const int ended[] = { NX_THR_ENDED, NX_THR_GONE, NX_THR_PARKED, NX_THR_ENDED };
    CHECK(nx_exit_decision(ended, 4, 0, &t) == NX_EXIT_TO_LOADER);   /* the parked one exits on the way out */
    CHECK(t.ended == 2 && t.gone == 1 && t.parked == 1 && t.live == 0);
    const int one_live[] = { NX_THR_ENDED, NX_THR_LIVE, NX_THR_PARKED };
    CHECK(nx_exit_decision(one_live, 3, 0, &t) == NX_EXIT_END_PROCESS && t.live == 1);   /* bgfx's render thread... */
    CHECK(nx_exit_decision(ended, 4, 1, &t) == NX_EXIT_END_PROCESS); /* the registry overflowed: not known */
    return 0;
}

/* nx_exit_finish's steps, recorded: the order they ran in and what each returns. */
typedef struct { char order[8]; int n; int release_rc, restore_rc; } steps_log;
static int rec_release(void *c) { steps_log *l = c; l->order[l->n++] = 'W'; return l->release_rc; }
static int rec_restore(void *c) { steps_log *l = c; l->order[l->n++] = 'H'; return l->restore_rc; }

/* The way back to the loader (final review I1, M-a): the guest window, then the heap, only when no thread runs. */
static int test_nx_exit_finish(void)
{
    steps_log l;
    const nx_exit_steps s = { rec_release, rec_restore, &l };
    /* all threads ended: the window goes, then the heap, then back to the loader */
    memset(&l, 0, sizeof l);
    CHECK(nx_exit_finish(NX_EXIT_TO_LOADER, &s) == NX_EXIT_TO_LOADER);
    CHECK(l.n == 2 && l.order[0] == 'W' && l.order[1] == 'H');
    /* a thread still runs lifted code: neither is touched (it would fault in the unmapped window), the process ends */
    memset(&l, 0, sizeof l);
    CHECK(nx_exit_finish(NX_EXIT_END_PROCESS, &s) == NX_EXIT_END_PROCESS && l.n == 0);
    memset(&l, 0, sizeof l);
    CHECK(nx_exit_finish(0, &s) == NX_EXIT_END_PROCESS && l.n == 0);   /* no decision taken: not the loader */
    /* the window stays mapped: the heap restore would be refused, so it is not tried; the process ends */
    memset(&l, 0, sizeof l);
    l.release_rc = -1;
    CHECK(nx_exit_finish(NX_EXIT_TO_LOADER, &s) == NX_EXIT_END_PROCESS && l.n == 1 && l.order[0] == 'W');
    /* the heap restore failed: the loader would get a shrunk heap, so the process ends */
    memset(&l, 0, sizeof l);
    l.restore_rc = -1;
    CHECK(nx_exit_finish(NX_EXIT_TO_LOADER, &s) == NX_EXIT_END_PROCESS && l.n == 2);
    return 0;
}

/* M2-R40: the atexit heap restore follows nx_exit_finish's rule: no restore after a failed window release. */
static int test_heap_restore_skipped_after_failed_release(void)
{
    CHECK(nx_heap_restore_allowed(0) == 1);    /* released (or no window): the restore may run */
    CHECK(nx_heap_restore_allowed(-1) == 0);   /* the window is still mapped: the kernel would refuse it */
    CHECK(nx_heap_restore_allowed(1) == 0);    /* any nonzero release result is a failure */
    return 0;
}

/* M2-R39: a static_fatal after main goes through main like the boot-failure dialog. */
static int test_static_fatal_after_main_routes_to_main(void)
{
    CHECK(nx_static_fatal_route(0, 1) == NX_FATAL_BEFORE_MAIN);   /* static initialisation: the old path */
    CHECK(nx_static_fatal_route(0, 0) == NX_FATAL_BEFORE_MAIN);
    CHECK(nx_static_fatal_route(1, 1) == NX_FATAL_DIALOG_NOW);    /* on main after main started */
    CHECK(nx_static_fatal_route(1, 0) == NX_FATAL_HANDOFF);       /* the game thread: posts and parks, main shows it */
    return 0;
}

/* Zak found the error-71 dialog verbose: at most two sentences and 200 characters each. */
static int test_boot_texts_two_sentences(void)
{
    const int codes[] = { NX_BOOT_ERR_GAME_DIR, NX_BOOT_ERR_MEMORY, NX_BOOT_ERR_EXE, NX_BOOT_ERR_FFNX };
    for (size_t i = 0; i < sizeof codes / sizeof codes[0]; i++) {
        char m[512];
        CHECK(nx_boot_failure_message(codes[i], m, sizeof m) > 0);
        int ends = 0;
        for (const char *c = m; *c; c++)
            if ((*c == '.' || *c == '!' || *c == '?') && (c[1] == ' ' || c[1] == 0)) ends++;
        if (ends > 2 || strlen(m) > 200) fprintf(stderr, "boot text %d: %d sentence ends, %zu chars\n", codes[i], ends, strlen(m));
        CHECK(ends <= 2);
        CHECK(strlen(m) <= 200);
        CHECK(strstr(m, "boot error"));   /* the code stays */
    }
    return 0;
}

static int test_frames(void)
{
    static nx_frames f;
    char buf[256];
    /* frames_p99 */
    nx_frames_reset(&f);
    for (int i = 0; i < 99; i++) nx_frames_add(&f, 16600, 1);
    nx_frames_add(&f, 40000, 1);
    CHECK(f.nmodes == 1 && f.n[0] == 100 && f.over25[0] == 1);
    CHECK(nx_frames_line(&f, 0, buf, sizeof buf) > 0);
    CHECK(strstr(buf, "p99 16.6ms") && strstr(buf, "max 40.0ms"));
    /* frames_modes_separate */
    nx_frames_reset(&f);
    nx_frames_add(&f, 16600, 1);
    nx_frames_add(&f, 33300, 2);
    CHECK(f.nmodes == 2);
    CHECK(nx_frames_line(&f, 0, buf, sizeof buf) > 0 && strstr(buf, "mode 1 n 1"));
    CHECK(nx_frames_line(&f, 1, buf, sizeof buf) > 0 && strstr(buf, "mode 2 n 1"));
    CHECK(nx_frames_line(&f, 2, buf, sizeof buf) == 0);
    /* frames_line_format: 3 frames of mode 3: 8 ms, 16.6 ms, 30 ms */
    nx_frames_reset(&f);
    nx_frames_add(&f, 8000, 3);
    nx_frames_add(&f, 16600, 3);
    nx_frames_add(&f, 30000, 3);
    CHECK(nx_frames_line(&f, 0, buf, sizeof buf) > 0);
    CHECK(strcmp(buf, "nx: frames: mode 3 n 3 p50 16.6ms p99 30.0ms max 30.0ms >25ms 1 (1/1/0/1/0/0 buckets)") == 0);
    /* frames_window_boundary: 60 Hz at 31.25 MHz; the window is due at the boundary frame, the next window starts at
     * that frame's tick, and the game thread's formatting (1 ms here) lands in the next frame (no rebase past it: the
     * fsync stall M3-R15 left out is now on the pump, final review I1) */
    {
        const uint64_t hz = 31250000, fr = hz / 60;
        nx_frames_clock c;
        nx_frames_clock_rebase(&c, 1000);
        nx_frames_reset(&f);
        uint64_t t = 1000;
        for (int i = 0; i < 301; i++) { t += fr; nx_frames_add(&f, nx_frames_clock_step(&c, t, hz), 1); }
        CHECK(nx_frames_window_due(&c, t, hz, 5));
        nx_frames_reset(&f);
        nx_frames_clock_rebase(&c, t);   /* the window frame's own tick */
        t += fr + hz / 1000;              /* the next frame, plus 1 ms of formatting */
        nx_frames_add(&f, nx_frames_clock_step(&c, t, hz), 1);
        CHECK(f.max_us[0] >= 17600 && f.max_us[0] < 17800 && !nx_frames_window_due(&c, t, hz, 5));
        nx_frames_add(&f, 16600, 2);
        CHECK(nx_frames_window_text(&f, buf, sizeof buf) > 0 && strstr(buf, "mode 1 n 1") && strstr(buf, "\nnx: frames: mode 2 n 1"));
        CHECK(buf[strlen(buf) - 1] != '\n' && !strstr(buf, "took"));
    }
    /* a load's wait for its uploads (FF7_GL_LOAD_DRAIN) belongs to the frame counted last: longer, not one more; and the
     * clock's next frame begins after it */
    nx_frames_reset(&f);
    nx_frames_extend(&f, 50000);         /* a window that has no frame yet: nothing */
    CHECK(f.nmodes == 0 && f.max_us[0] == 0);
    nx_frames_add(&f, 16600, 3);
    nx_frames_add(&f, 24000, 1);
    nx_frames_extend(&f, 30000);
    CHECK(nx_frames_line(&f, 1, buf, sizeof buf) > 0);
    CHECK(strcmp(buf, "nx: frames: mode 1 n 1 p50 54.0ms p99 54.0ms max 54.0ms >25ms 1 (0/0/0/0/0/1 buckets)") == 0);
    nx_frames_extend(&f, 1000);          /* over 25 ms already: counted once */
    CHECK(f.over25[1] == 1 && f.max_us[1] == 55000 && f.n[1] == 1);
    CHECK(nx_frames_line(&f, 0, buf, sizeof buf) > 0 && strstr(buf, "mode 3 n 1 p50 16.6ms"));
    /* the wait comes after the load's tick (nx_frames_waited). Usually that frame is still in the window: it gets longer and
     * the next one begins after the wait */
    {
        const uint64_t hz = 1000000;     /* a tick is a us */
        nx_frames_clock c;
        nx_frames_reset(&f);
        nx_frames_clock_rebase(&c, 1000);
        nx_frames_add(&f, nx_frames_clock_step(&c, 501000, hz), 1);
        nx_frames_wait(&f, &c, 50000, hz);
        CHECK(f.max_us[0] == 550000 && c.win_start == 1000);
        nx_frames_add(&f, nx_frames_clock_step(&c, 567667, hz), 1);
        CHECK(f.n[0] == 2 && f.sample_us[0][1] == 16667 && f.max_us[0] == 550000);
    }
    /* a load that ends its window: 2.5 s of play, a load of 2.7 s, a wait of 5.6 s. The load is printed without the wait, and
     * the wait is in the next frame, in the next window: no part of the time is missing from the log */
    {
        const uint64_t hz = 1000000;
        nx_frames_clock c;
        uint64_t t = 0;
        nx_frames_reset(&f);
        nx_frames_clock_rebase(&c, t);
        for (int i = 0; i < 150; i++) { t += 16667; nx_frames_add(&f, nx_frames_clock_step(&c, t, hz), 2); }
        t += 2700000;
        nx_frames_add(&f, nx_frames_clock_step(&c, t, hz), 2);
        CHECK(nx_frames_window_due(&c, t, hz, 5));
        CHECK(nx_frames_line(&f, 0, buf, sizeof buf) > 0 && strstr(buf, "max 2700.0ms >25ms 1 "));
        nx_frames_reset(&f);
        nx_frames_clock_rebase(&c, t);
        nx_frames_wait(&f, &c, 5600000, hz);
        CHECK(f.nmodes == 0);
        t += 5600000 + 16667;
        nx_frames_add(&f, nx_frames_clock_step(&c, t, hz), 0);
        CHECK(nx_frames_line(&f, 0, buf, sizeof buf) > 0 && strstr(buf, "mode 0 n 1 ") && strstr(buf, "max 5616.7ms >25ms 1 "));
    }
    /* any run of frames, waits and windows: the frames' times add up to all the time there was, also when a wait follows a
     * frame whose mode did not fit (counted as dropped: then the wait goes to the next frame too) */
    {
        const uint64_t hz = 1000000;
        nx_frames_clock c;
        uint64_t t = 0, sum = 0, rnd = 12345, open_wait = 0;
        unsigned at_end = 0, dropped = 0;
        nx_frames_reset(&f);
        nx_frames_clock_rebase(&c, t);
        for (int i = 0; i < 20000; i++) {
            rnd = rnd * 6364136223846793005ull + 1442695040888963407ull;
            t += (rnd >> 40) % 20 ? 16667 : 700000;
            const uint64_t dt = nx_frames_clock_step(&c, t, hz);
            nx_frames_add(&f, dt, (int)((rnd >> 20) % 10));
            const int fits = f.last != 0;
            sum += dt;                   /* the wait of the frame before is in dt or was added to that frame */
            open_wait = 0;
            const int end = nx_frames_window_due(&c, t, hz, 5);
            if (end) { nx_frames_reset(&f); nx_frames_clock_rebase(&c, t); }
            if ((rnd >> 50) % 7 == 0) {
                const uint64_t w = 1000 + (rnd >> 30) % 6000000, had = f.last ? f.last_us : 0;
                nx_frames_wait(&f, &c, w, hz);
                t += w;
                if (f.last) { CHECK(f.last_us == had + w); sum += w; }
                else { open_wait = w; at_end += (unsigned)end; dropped += (unsigned)(!end && !fits); }
            }
        }
        CHECK(sum + open_wait == t && at_end > 100 && dropped > 10);
    }
    /* past the sample store: the counts stay right, the stored samples are other frames' */
    nx_frames_reset(&f);
    for (int i = 0; i < NX_FRAMES_SAMPLES + 1; i++) nx_frames_add(&f, 16600, 1);
    nx_frames_extend(&f, 50000);
    CHECK(f.max_us[0] == 66600 && f.over25[0] == 1 && f.sample_us[0][NX_FRAMES_SAMPLES - 1] == 16600);
    /* a frame whose mode did not fit has no line to go to */
    nx_frames_reset(&f);
    for (int m = 0; m < NX_FRAMES_MODES + 1; m++) nx_frames_add(&f, 1000, m);
    nx_frames_extend(&f, 50000);
    CHECK(f.max_us[NX_FRAMES_MODES - 1] == 1000);
    /* a window over the sample store says so */
    nx_frames_reset(&f);
    for (int i = 0; i < NX_FRAMES_SAMPLES + 5; i++) nx_frames_add(&f, 16600, 1);
    CHECK(nx_frames_line(&f, 0, buf, sizeof buf) > 0 && strstr(buf, " (sampled 1024)"));
    /* the ninth mode is dropped and counted, not a crash */
    nx_frames_reset(&f);
    for (int m = 0; m < NX_FRAMES_MODES + 1; m++) nx_frames_add(&f, 1000, m);
    CHECK(f.nmodes == NX_FRAMES_MODES && f.dropped == 1);
    return 0;
}

/* The frame log's queue to the pump (final review I1): one producer, one consumer, 4 slots, oldest first; a full
 * queue loses the window and the next slot queued says how many were lost. */
static int test_frames_queue(void)
{
    static nx_frames_queue q;
    memset(&q, 0, sizeof q);
    CHECK(nx_frames_queue_front(&q) == NULL);   /* frames_queue_empty */
    nx_frames_queue_pop(&q);                     /* popping an empty queue does nothing */
    CHECK(nx_frames_queue_front(&q) == NULL);
    /* frames_queue_order: two windows come out in order */
    char *t = nx_frames_queue_begin(&q);
    CHECK(t && t[0] == 0);
    strcpy(t, "a\n");
    CHECK(nx_frames_queue_front(&q) == NULL);   /* not visible before the commit */
    nx_frames_queue_commit(&q);
    t = nx_frames_queue_begin(&q);
    CHECK(t && t[0] == 0);
    strcpy(t, "b\n");
    nx_frames_queue_commit(&q);
    CHECK(nx_frames_queue_front(&q) && !strcmp(nx_frames_queue_front(&q), "a\n"));
    nx_frames_queue_pop(&q);
    CHECK(nx_frames_queue_front(&q) && !strcmp(nx_frames_queue_front(&q), "b\n"));
    nx_frames_queue_pop(&q);
    CHECK(nx_frames_queue_front(&q) == NULL);
    /* frames_queue_full_loses_and_says: fill all slots; two more windows are lost; after one pop the next slot starts
     * with the loss line */
    for (int i = 0; i < NX_FRAMES_QSLOTS; i++) {
        t = nx_frames_queue_begin(&q);
        CHECK(t != NULL);
        snprintf(t, NX_FRAMES_QTEXT, "w%d\n", i);
        nx_frames_queue_commit(&q);
    }
    CHECK(nx_frames_queue_begin(&q) == NULL && nx_frames_queue_begin(&q) == NULL && q.lost == 2);
    CHECK(!strcmp(nx_frames_queue_front(&q), "w0\n"));
    nx_frames_queue_pop(&q);
    t = nx_frames_queue_begin(&q);
    CHECK(t && !strcmp(t, "nx: frames: 2 window(s) not logged: the pump was behind\n") && q.lost == 0);
    strcat(t, "w4\n");
    nx_frames_queue_commit(&q);
    for (int i = 1; i < NX_FRAMES_QSLOTS; i++) {
        char want[8];
        snprintf(want, sizeof want, "w%d\n", i);
        CHECK(nx_frames_queue_front(&q) && !strcmp(nx_frames_queue_front(&q), want));
        nx_frames_queue_pop(&q);
    }
    CHECK(nx_frames_queue_front(&q) && strstr(nx_frames_queue_front(&q), "2 window(s) not logged") && strstr(nx_frames_queue_front(&q), "\nw4\n"));
    nx_frames_queue_pop(&q);
    CHECK(nx_frames_queue_front(&q) == NULL);
    /* frames_queue_wraps: the counters run past the slot count many times */
    for (int i = 0; i < 1000; i++) {
        t = nx_frames_queue_begin(&q);
        CHECK(t && t[0] == 0);
        snprintf(t, NX_FRAMES_QTEXT, "%d", i);
        nx_frames_queue_commit(&q);
        CHECK(atoi(nx_frames_queue_front(&q)) == i);
        nx_frames_queue_pop(&q);
    }
    return 0;
}

/* FF7_PERF's hitch ring (S1c perf2 fix round 1): whole records in or nothing, out in order as up to two pieces (the
 * wrap), room again after the pump's pop; a cluster of 40 hitch-sized records fits with none lost. */
static int hring_take(nx_frames_hring *r, char *out, size_t cap)
{
    const char *a, *b;
    uint32_t na, nb;
    const uint32_t n = nx_frames_hring_peek(r, &a, &na, &b, &nb);
    if (n != na + nb || n + 1 > cap) return -1;
    memcpy(out, a, na);
    memcpy(out + na, b, nb);
    out[n] = 0;
    nx_frames_hring_pop(r, n);
    return (int)n;
}

static int test_frames_hring(void)
{
    static nx_frames_hring r;
    static char out[NX_FRAMES_HRING + 1], rec[1600];
    memset(&r, 0, sizeof r);
    CHECK(nx_frames_hring_free(&r) == NX_FRAMES_HRING && hring_take(&r, out, sizeof out) == 0);   /* hring_empty */
    /* hring_order: two records, one write */
    CHECK(nx_frames_hring_put(&r, "h1\n", 3) && nx_frames_hring_put(&r, "h2\n", 3));
    CHECK(hring_take(&r, out, sizeof out) == 6 && !strcmp(out, "h1\nh2\n"));
    /* hring_cluster: 40 records of 1.5 KB (a loading cluster) all fit; the 44th does not, and is not cut */
    memset(rec, 'x', sizeof rec);
    rec[sizeof rec - 1] = '\n';
    int put = 0;
    while (nx_frames_hring_put(&r, rec, sizeof rec)) put++;
    CHECK(put == NX_FRAMES_HRING / (int)sizeof rec && put >= 40);
    CHECK(nx_frames_hring_free(&r) < sizeof rec);
    CHECK(!nx_frames_hring_put(&r, rec, sizeof rec));   /* all or nothing */
    CHECK(hring_take(&r, out, sizeof out) == put * (int)sizeof rec && out[sizeof rec - 1] == '\n');
    CHECK(nx_frames_hring_free(&r) == NX_FRAMES_HRING);
    /* hring_wraps: a record across the end comes out whole, as two pieces */
    const char *a, *b;
    uint32_t na, nb;
    CHECK(nx_frames_hring_put(&r, "0123456789\n", 11));
    CHECK(nx_frames_hring_peek(&r, &a, &na, &b, &nb) == 11 && na == 11 && nb == 0);   /* r.head lands mid-ring */
    nx_frames_hring_pop(&r, 11);
    for (int i = 0; i < 1000; i++) {
        char t[32];
        const int n = snprintf(t, sizeof t, "hitch %d\n", i);
        CHECK(nx_frames_hring_put(&r, t, (size_t)n));
        CHECK(hring_take(&r, out, sizeof out) == n && !strcmp(out, t));
    }
    int split = 0;
    for (int i = 0; i < 200 && !split; i++) {   /* until a record straddles the end */
        CHECK(nx_frames_hring_put(&r, rec, sizeof rec));
        nx_frames_hring_peek(&r, &a, &na, &b, &nb);
        split = nb != 0;
        CHECK(hring_take(&r, out, sizeof out) == (int)sizeof rec && out[sizeof rec - 1] == '\n' && out[0] == 'x');
    }
    CHECK(split);
    nx_frames_hring_pop(&r, 5);   /* popping an empty ring does nothing */
    CHECK(nx_frames_hring_free(&r) == NX_FRAMES_HRING);
    return 0;
}

/* HD rumble mapping (M3 Task 10): amplitude 0..255 to the low and high band amplitudes at 160 and 320 Hz. */
static int test_rumble(void)
{
    HidVibrationValue v;
    nx_rumble_map(0, &v);   /* rumble_map_zero_is_neutral */
    CHECK(v.amp_low == 0.0f && v.amp_high == 0.0f && v.freq_low == 160.0f && v.freq_high == 320.0f);
    nx_rumble_map(255, &v); /* rumble_map_full */
    CHECK(v.amp_low == 1.0f && v.amp_high == 1.0f && v.freq_low == 160.0f && v.freq_high == 320.0f);
    nx_rumble_map(-5, &v);  /* out of range clamps */
    CHECK(v.amp_low == 0.0f && v.amp_high == 0.0f);
    nx_rumble_map(900, &v);
    CHECK(v.amp_low == 1.0f && v.amp_high == 1.0f);
    nx_rumble_map(51, &v);
    CHECK(v.amp_low > 0.19f && v.amp_low < 0.21f && v.amp_low == v.amp_high);
    /* rumble_pad_map: the XInput motors, 0..65535: left is the low band, right the high band */
    nx_rumble_map_pad(0, 0, &v);
    CHECK(v.amp_low == 0.0f && v.amp_high == 0.0f && v.freq_low == 160.0f && v.freq_high == 320.0f);
    nx_rumble_map_pad(65535, 0, &v);
    CHECK(v.amp_low == 1.0f && v.amp_high == 0.0f);
    nx_rumble_map_pad(0, 65535, &v);
    CHECK(v.amp_low == 0.0f && v.amp_high == 1.0f);
    nx_rumble_map_pad(32768, 16384, &v);
    CHECK(v.amp_low > 0.49f && v.amp_low < 0.51f && v.amp_high > 0.24f && v.amp_high < 0.26f);
    /* rumble_deadline: 0 is "no deadline" (held until the next call); due from the deadline on */
    CHECK(!nx_rumble_due(1000, 0));
    CHECK(!nx_rumble_due(999, 1000));
    CHECK(nx_rumble_due(1000, 1000));
    CHECK(nx_rumble_due(5000, 1000));
    CHECK(nx_rumble_deadline(100, 0) == 0);          /* ms 0: no deadline */
    CHECK(nx_rumble_deadline(100, 165) == 100 + 165000);
    CHECK(nx_rumble_deadline(100, -4) == 0);
    /* rumble_deadline_survives_style_change: the state saved before a handle re-init comes back with its deadline */
    nx_rumble_state st, keep;
    nx_rumble_state_neutral(&st);
    CHECK(!st.active && st.deadline_us == 0 && st.cur.amp_low == 0.0f && st.cur.freq_high == 320.0f);
    nx_rumble_map(255, &st.cur);
    st.active = 1;
    st.deadline_us = nx_rumble_deadline(1000, 450);
    keep = st;
    nx_rumble_state_neutral(&st);                        /* what the re-init does first */
    CHECK(nx_rumble_state_carry(&st, &keep) == 1);
    CHECK(st.active && st.deadline_us == keep.deadline_us && st.deadline_us == 1000 + 450000 && st.cur.amp_low == 1.0f);
    CHECK(nx_rumble_due(1000 + 450000, st.deadline_us)); /* so the tick still stops it */
    nx_rumble_state_neutral(&keep);                      /* an idle pad carries nothing over */
    nx_rumble_state_neutral(&st);
    CHECK(nx_rumble_state_carry(&st, &keep) == 0 && !st.active && st.deadline_us == 0);
    return 0;
}

/* M4a Task 2: the process modes (launcher or game) from the NRO's arguments, and where an exit goes next (ruling M4a-R1..R3) */
static int test_mode_from_args(void)
{
    char why[96];
    char *none[] = { NULL };
    char *play[] = { "x.nro", "--play", NULL };
    char *launcher[] = { "x.nro", "--launcher", NULL };
    char *bogus[] = { "x.nro", "--bogus", NULL };
    char *self_only[] = { "sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro", NULL };
    CHECK(nx_mode_from_args(0, none, 1, why, sizeof why) == NX_MODE_LAUNCHER);
    CHECK(strcmp(why, "no arguments") == 0);
    CHECK(nx_mode_from_args(2, play, 1, why, sizeof why) == NX_MODE_GAME && strcmp(why, "--play") == 0);
    CHECK(nx_mode_from_args(2, launcher, 1, why, sizeof why) == NX_MODE_LAUNCHER && strcmp(why, "--launcher") == 0);
    CHECK(nx_mode_from_args(0, none, 0, why, sizeof why) == NX_MODE_GAME);               /* FF7NX_RELAUNCH=0: M3's start */
    CHECK(nx_mode_from_args(1, self_only, 1, why, sizeof why) == NX_MODE_LAUNCHER);      /* hbmenu's start: argv[0] only */
    CHECK(strcmp(why, "no arguments") == 0);
    CHECK(nx_mode_from_args(2, bogus, 1, why, sizeof why) == NX_MODE_LAUNCHER && strstr(why, "--bogus") != NULL);
    CHECK(nx_mode_from_args(2, bogus, 0, why, sizeof why) == NX_MODE_GAME && strstr(why, "--bogus") != NULL);
    CHECK(nx_mode_from_args(2, play, 0, NULL, 0) == NX_MODE_GAME);                       /* no why wanted */
    return 0;
}

static int test_self_path(void)
{
    char *good[] = { "sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro", NULL };
    char *null0[] = { NULL };
    char *empty[] = { "", NULL };
    char *romfs[] = { "romfs:/a.nro", NULL };
    char *not_nro[] = { "sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.elf", NULL };
    CHECK(strcmp(nx_self_path(1, good), "sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro") == 0);
    CHECK(strcmp(nx_self_path(1, null0), NX_NRO_PATH) == 0);
    CHECK(strcmp(nx_self_path(0, null0), NX_NRO_PATH) == 0);
    CHECK(strcmp(nx_self_path(1, empty), NX_NRO_PATH) == 0);
    CHECK(strcmp(nx_self_path(1, romfs), NX_NRO_PATH) == 0);
    CHECK(strcmp(nx_self_path(1, not_nro), NX_NRO_PATH) == 0);
    CHECK(strcmp(NX_NRO_PATH, "sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro") == 0);
    static char long_path[NX_NEXT_LOAD_PATH_MAX + 8];                 /* past hbloader's path buffer */
    memset(long_path, 'a', sizeof long_path - 1);
    memcpy(long_path, "sdmc:/", 6);
    memcpy(long_path + sizeof long_path - 5, ".nro", 4);
    char *too_long[] = { long_path, NULL };
    CHECK(strcmp(nx_self_path(1, too_long), NX_NRO_PATH) == 0);
    /* the why for the log: argv[0] used, or why the default (NX_NRO_PATH) stands in */
    char why[160];
    CHECK(nx_self_path_why(1, good, why, sizeof why) == good[0] && strcmp(why, "argv[0]") == 0);
    CHECK(strcmp(nx_self_path_why(1, null0, why, sizeof why), NX_NRO_PATH) == 0);
    CHECK(strcmp(why, "no argv[0]: the default") == 0);
    nx_self_path_why(0, null0, why, sizeof why);
    CHECK(strcmp(why, "no argv[0]: the default") == 0);
    CHECK(strcmp(nx_self_path_why(1, romfs, why, sizeof why), NX_NRO_PATH) == 0);
    CHECK(strcmp(why, "argv[0] \"romfs:/a.nro\" is not an sdmc:/ .nro path: the default") == 0);
    nx_self_path_why(1, empty, why, sizeof why);
    CHECK(strcmp(why, "argv[0] \"\" is not an sdmc:/ .nro path: the default") == 0);
    CHECK(strcmp(nx_self_path_why(1, too_long, why, sizeof why), NX_NRO_PATH) == 0);
    char want[96];
    snprintf(want, sizeof want, "argv[0] is %zu bytes, over the loader's %u: the default", strlen(long_path),
             NX_NEXT_LOAD_PATH_MAX - 1);
    CHECK(strcmp(why, want) == 0);
    CHECK(nx_self_path_why(1, good, NULL, 0) == good[0]);                          /* no why wanted */
    return 0;
}

static int test_next_load_argv(void)
{
    char out[256];
    CHECK(nx_next_load_argv(NX_NEXT_PLAY, NX_NRO_PATH, out, sizeof out) == 0);
    CHECK(strcmp(out, "\"sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro\" --play") == 0);
    CHECK(nx_next_load_argv(NX_NEXT_LAUNCHER, NX_NRO_PATH, out, sizeof out) == 0);
    CHECK(strcmp(out, "\"sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro\" --launcher") == 0);
    CHECK(nx_next_load_argv(NX_NEXT_NONE, NX_NRO_PATH, out, sizeof out) == -1);
    CHECK(nx_next_load_argv(NX_NEXT_HBMENU, NX_NRO_PATH, out, sizeof out) == -1);
    char small[10];
    CHECK(nx_next_load_argv(NX_NEXT_PLAY, NX_NRO_PATH, small, sizeof small) == -1);
    return 0;
}

static int test_exit_target(void)
{
    /* 1. relaunch off: never a next load */
    CHECK(nx_exit_target(NX_MODE_GAME, NX_NEXT_NONE, 0) == NX_NEXT_NONE);
    CHECK(nx_exit_target(NX_MODE_LAUNCHER, NX_NEXT_PLAY, 0) == NX_NEXT_NONE);
    CHECK(nx_exit_target(NX_MODE_GAME, NX_NEXT_LAUNCHER, 0) == NX_NEXT_NONE);
    /* 2. a request wins */
    CHECK(nx_exit_target(NX_MODE_LAUNCHER, NX_NEXT_PLAY, 1) == NX_NEXT_PLAY);
    CHECK(nx_exit_target(NX_MODE_GAME, NX_NEXT_LAUNCHER, 1) == NX_NEXT_LAUNCHER);
    CHECK(nx_exit_target(NX_MODE_GAME, NX_NEXT_HBMENU, 1) == NX_NEXT_HBMENU);      /* Quit to hbmenu: not LAUNCHER */
    /* 3. the game's own exit and a boot failure go to the launcher */
    CHECK(nx_exit_target(NX_MODE_GAME, NX_NEXT_NONE, 1) == NX_NEXT_LAUNCHER);
    /* 4. the launcher's exit (+, or a failure in it) and an exit before the mode is known: hbmenu, so nothing loops */
    CHECK(nx_exit_target(NX_MODE_LAUNCHER, NX_NEXT_NONE, 1) == NX_NEXT_NONE);
    CHECK(nx_exit_target(NX_MODE_UNSET, NX_NEXT_NONE, 1) == NX_NEXT_NONE);
    return 0;
}

static int test_nextload_roundtrip(void)
{
    char text[64];
    uint64_t tick = 0;
    nx_next t = NX_NEXT_NONE;
    int64_t when = -1;
    CHECK(nx_nextload_format(text, sizeof text, 123456789012345ull, NX_NEXT_PLAY, 1796451538) == 0);
    CHECK(strcmp(text, "tick=123456789012345 target=play time=1796451538\n") == 0);
    CHECK(nx_nextload_parse(text, &tick, &t) == 0 && tick == 123456789012345ull && t == NX_NEXT_PLAY);
    CHECK(nx_nextload_parse_ex(text, &tick, &t, &when) == 0 && when == 1796451538);
    CHECK(nx_nextload_format(text, sizeof text, 7, NX_NEXT_LAUNCHER, 0) == 0);
    CHECK(nx_nextload_parse(text, &tick, &t) == 0 && tick == 7 && t == NX_NEXT_LAUNCHER);
    /* the file try 3 left (before the time field): understood, its time unknown */
    when = -1;
    CHECK(nx_nextload_parse_ex("tick=1067981851973 target=play\n", &tick, &t, &when) == 0);
    CHECK(tick == 1067981851973ull && t == NX_NEXT_PLAY && when == 0);
    CHECK(nx_nextload_parse("garbage", &tick, &t) == -1);
    CHECK(nx_nextload_parse("tick=5 target=hbmenu\n", &tick, &t) == -1);   /* no file is ever written for hbmenu */
    CHECK(nx_nextload_parse("tick=5 target=none\n", &tick, &t) == -1);
    CHECK(nx_nextload_parse("", &tick, &t) == -1);
    CHECK(nx_nextload_parse(NULL, &tick, &t) == -1);
    CHECK(nx_nextload_format(text, sizeof text, 1, NX_NEXT_NONE, 5) == -1);
    CHECK(nx_nextload_format(text, sizeof text, 1, NX_NEXT_HBMENU, 5) == -1);
    char small[8];
    CHECK(nx_nextload_format(small, sizeof small, 1, NX_NEXT_PLAY, 5) == -1);
    return 0;
}

/* M4b Task 2 round 7: the launcher's focus numbers in nextload.txt (la=, focus_ms=, msgs=), the FAILED RELAUNCH line's */
static int test_nextload_note(void)
{
    char text[160];
    uint64_t tick = 0;
    nx_next t = NX_NEXT_NONE;
    int64_t when = -1;
    nx_nextload_note note = {7, 7, 7, "x"};
    const nx_nextload_note mine = {1, 448, 3, ""};
    CHECK(nx_nextload_format_note(text, sizeof text, 123456789012345ull, NX_NEXT_PLAY, 1796451538, &mine) == 0);
    CHECK(strcmp(text, "tick=123456789012345 target=play time=1796451538 la=1 focus_ms=448 msgs=3\n") == 0);
    /* the old parser still reads the new format */
    CHECK(nx_nextload_parse_ex(text, &tick, &t, &when) == 0 && tick == 123456789012345ull && t == NX_NEXT_PLAY &&
          when == 1796451538);
    CHECK(nx_relaunch_check(text, NX_NEXT_NONE, 123456789012345ull + 31250000ull, 31250000, 0, NULL, NULL, NULL) ==
          NX_RELAUNCH_FAILED);
    CHECK(nx_nextload_parse_note(text, &note) == 1 && note.la == 1 && note.focus_ms == 448 && note.msgs == 3 &&
          note.fm[0] == 0);
    /* round 8: fm= names the launcher's focus-mode arm; the reader and the old parser take it */
    const nx_nextload_note arm_default = {0, 12, 1, "default"}, arm_sdl = {2, 0, 0, "sdl"};
    CHECK(nx_nextload_format_note(text, sizeof text, 5, NX_NEXT_PLAY, 9, &arm_default) == 0);
    CHECK(strcmp(text, "tick=5 target=play time=9 la=0 focus_ms=12 msgs=1 fm=default\n") == 0);
    CHECK(nx_nextload_parse_ex(text, &tick, &t, &when) == 0 && tick == 5 && t == NX_NEXT_PLAY && when == 9);
    CHECK(nx_nextload_parse_note(text, &note) == 1 && note.la == 0 && note.focus_ms == 12 && note.msgs == 1 &&
          strcmp(note.fm, "default") == 0);
    CHECK(nx_nextload_format_note(text, sizeof text, 5, NX_NEXT_LAUNCHER, 9, &arm_sdl) == 0);
    CHECK(strcmp(text, "tick=5 target=launcher time=9 la=2 focus_ms=0 msgs=0 fm=sdl\n") == 0);
    CHECK(nx_nextload_parse_note(text, &note) == 1 && note.la == 2 && strcmp(note.fm, "sdl") == 0);
    /* an fm that is not a short word is left out (never a broken line); a long one read back is cut to 7 */
    const nx_nextload_note bad_fm = {1, 2, 3, "a b"};
    CHECK(nx_nextload_format_note(text, sizeof text, 5, NX_NEXT_PLAY, 9, &bad_fm) == 0 &&
          strcmp(text, "tick=5 target=play time=9 la=1 focus_ms=2 msgs=3\n") == 0);
    CHECK(nx_nextload_parse_note("tick=5 target=play time=9 la=1 focus_ms=2 msgs=3 fm=abcdefghijk\n", &note) == 1 &&
          strcmp(note.fm, "abcdefg") == 0);
    CHECK(nx_nextload_parse_note("tick=5 target=play time=9 la=1 focus_ms=2 msgs=3 fm=\n", &note) == 1 && note.fm[0] == 0);
    /* no note: exactly nx_nextload_format's text (a game exit, Quit to launcher) */
    CHECK(nx_nextload_format_note(text, sizeof text, 7, NX_NEXT_LAUNCHER, 9, NULL) == 0);
    CHECK(strcmp(text, "tick=7 target=launcher time=9\n") == 0);
    /* the formats before round 7: understood, no note (zeros) */
    note.la = 7;
    CHECK(nx_nextload_parse_note("tick=7 target=play time=9\n", &note) == 0 && note.la == 0 && note.focus_ms == 0 &&
          note.msgs == 0);
    CHECK(nx_nextload_parse_note("tick=1067981851973 target=play\n", &note) == 0);
    /* a note cut short: not a note */
    CHECK(nx_nextload_parse_note("tick=7 target=play time=9 la=2 focus_ms=5\n", &note) == 0 && note.la == 0);
    /* not understood at all */
    CHECK(nx_nextload_parse_note("garbage", &note) == -1);
    CHECK(nx_nextload_parse_note(NULL, &note) == -1);
    CHECK(nx_nextload_parse_note("tick=7 target=play time=9 la=1 focus_ms=2 msgs=3\n", NULL) == 1);
    /* no file for hbmenu or none; too small a buffer */
    CHECK(nx_nextload_format_note(text, sizeof text, 1, NX_NEXT_NONE, 5, &mine) == -1);
    CHECK(nx_nextload_format_note(text, sizeof text, 1, NX_NEXT_HBMENU, 5, &mine) == -1);
    char small[40];
    CHECK(nx_nextload_format_note(small, sizeof small, 1, NX_NEXT_PLAY, 5, &mine) == -1 && small[0] == 0);
    /* the largest note fits the 160 bytes nx_exit.c and nx_main.c use */
    const nx_nextload_note big = {4294967295u, 18446744073709551615ull, 4294967295u, "default"};
    CHECK(nx_nextload_format_note(text, sizeof text, 18446744073709551615ull, NX_NEXT_LAUNCHER, -9223372036854775807ll,
                                  &big) == 0);
    CHECK(nx_nextload_parse_note(text, &note) == 1 && note.la == 4294967295u && note.focus_ms == 18446744073709551615ull &&
          strcmp(note.fm, "default") == 0);
    return 0;
}

/* M4b Task 2 round 7 (Q-M4b-3 Fix B): Play waits until focus has been InFocus for the settle time, and never while a
 * library applet is open. 1 is AppletFocusState_InFocus, 2 OutOfFocus, 3 Background. */
static int test_play_settle(void)
{
    unsigned left = 99;
    /* a library applet open: refused, whatever else */
    CHECK(nx_play_settle(10000, 0, 1, 1, 3000, &left) == NX_SETTLE_REFUSE && left == 0);
    CHECK(nx_play_settle(10000, 9999, 2, 1, 0, &left) == NX_SETTLE_REFUSE);
    /* not in focus: wait (the settle time starts once focus is back) */
    left = 99;
    CHECK(nx_play_settle(10000, 9000, 2, 0, 3000, &left) == NX_SETTLE_WAIT && left == 3000);
    CHECK(nx_play_settle(10000, 0, 3, 0, 3000, &left) == NX_SETTLE_WAIT && left == 3000);
    CHECK(nx_play_settle(10000, 0, 0, 0, 3000, &left) == NX_SETTLE_WAIT);   /* an unknown state is not InFocus */
    /* in focus, changed too recently: wait, and the time left is exact */
    CHECK(nx_play_settle(10000, 9552, 1, 0, 3000, &left) == NX_SETTLE_WAIT && left == 2552);
    CHECK(nx_play_settle(10000, 7001, 1, 0, 3000, &left) == NX_SETTLE_WAIT && left == 1);
    /* settled */
    left = 99;
    CHECK(nx_play_settle(10000, 7000, 1, 0, 3000, &left) == NX_SETTLE_GO && left == 0);
    CHECK(nx_play_settle(10000, 1, 1, 0, 3000, &left) == NX_SETTLE_GO);
    /* settle 0 (the control arm): go whenever in focus and no library applet is open */
    CHECK(nx_play_settle(10000, 10000, 1, 0, 0, &left) == NX_SETTLE_GO && left == 0);
    CHECK(nx_play_settle(10000, 20000, 1, 0, 0, &left) == NX_SETTLE_GO);
    CHECK(nx_play_settle(10000, 10000, 2, 0, 0, &left) == NX_SETTLE_WAIT && left == 0);
    /* a change stamped after now (a clock oddity): wait the whole settle time */
    CHECK(nx_play_settle(10000, 10001, 1, 0, 3000, &left) == NX_SETTLE_WAIT && left == 3000);
    /* no change since the start's first InFocus: go */
    CHECK(nx_play_settle(500, 0, 1, 0, 3000, &left) == NX_SETTLE_GO && left == 0);
    /* wait_left may be NULL */
    CHECK(nx_play_settle(10000, 9552, 1, 0, 3000, NULL) == NX_SETTLE_WAIT);
    CHECK(!strcmp(nx_play_settle_name(NX_SETTLE_GO), "go"));
    CHECK(!strcmp(nx_play_settle_name(NX_SETTLE_WAIT), "wait"));
    CHECK(!strcmp(nx_play_settle_name(NX_SETTLE_REFUSE), "refuse"));
    CHECK(!strcmp(nx_play_settle_name((nx_settle)9), "?"));
    return 0;
}

static int test_start_target(void)
{
    char *none[] = {"sdmc:/x.nro"}, *play[] = {"sdmc:/x.nro", "--play"}, *launcher[] = {"sdmc:/x.nro", "--launcher"};
    char *skip[] = {"sdmc:/x.nro", "--bogus", "--play"};
    CHECK(nx_start_target(1, none) == NX_NEXT_NONE);
    CHECK(nx_start_target(0, NULL) == NX_NEXT_NONE);
    CHECK(nx_start_target(2, play) == NX_NEXT_PLAY);
    CHECK(nx_start_target(2, launcher) == NX_NEXT_LAUNCHER);
    CHECK(nx_start_target(3, skip) == NX_NEXT_PLAY);   /* as nx_mode_from_args: an unknown argument is passed over */
    return 0;
}

/* Q-M4b-3 try 3: Play set the next load, the --play load died before its main, and Zak started the NRO from hbmenu
 * 27.85 s later (no argument): the file is still there, and this start is not its target. */
static int test_relaunch_check(void)
{
    const uint64_t f = 31250000, set = 1000ull * f, now = set + 27850ull * f / 1000;
    nx_next target = NX_NEXT_NONE;
    uint64_t ms = 1;
    int64_t at = 1;
    CHECK(nx_relaunch_check("tick=31250000000 target=play time=1796451543\n", NX_NEXT_NONE, now, f, 1796451570, &target,
                            &ms, &at) == NX_RELAUNCH_FAILED);
    CHECK(target == NX_NEXT_PLAY && ms == 27850 && at == 1796451543);   /* the file's own time wins */
    /* the relaunch that worked: the --play start finds the file */
    CHECK(nx_relaunch_check("tick=31250000000 target=play time=1796451543\n", NX_NEXT_PLAY, now, f, 1796451570, NULL,
                            NULL, NULL) == NX_RELAUNCH_OK);
    /* no time in the file (try 3's): the user clock less the elapsed whole seconds */
    CHECK(nx_relaunch_check("tick=31250000000 target=play\n", NX_NEXT_NONE, now, f, 1796451570, NULL, &ms, &at) ==
          NX_RELAUNCH_FAILED);
    CHECK(ms == 27850 && at == 1796451570 - 27);
    CHECK(nx_relaunch_check("tick=31250000000 target=play\n", NX_NEXT_NONE, now, f, 0, NULL, NULL, &at) ==
          NX_RELAUNCH_FAILED && at == 0);   /* neither known */
    /* Quit to launcher that died: the next start is the launcher from hbmenu (no argument), or the game */
    CHECK(nx_relaunch_check("tick=31250000000 target=launcher time=9\n", NX_NEXT_LAUNCHER, now, f, 99, NULL, NULL, NULL) ==
          NX_RELAUNCH_OK);
    CHECK(nx_relaunch_check("tick=31250000000 target=launcher time=9\n", NX_NEXT_NONE, now, f, 99, &target, NULL, NULL) ==
          NX_RELAUNCH_FAILED && target == NX_NEXT_LAUNCHER);
    CHECK(nx_relaunch_check("tick=31250000000 target=launcher time=9\n", NX_NEXT_PLAY, now, f, 99, NULL, NULL, NULL) ==
          NX_RELAUNCH_FAILED);
    /* a tick from before the console's boot: stale, no elapsed time */
    CHECK(nx_relaunch_check("tick=31250000000 target=play time=5\n", NX_NEXT_NONE, 10, f, 99, NULL, &ms, &at) ==
          NX_RELAUNCH_STALE && ms == 0 && at == 5);
    CHECK(nx_relaunch_check("tick=31250000000 target=play\n", NX_NEXT_NONE, 10, f, 99, NULL, NULL, &at) ==
          NX_RELAUNCH_STALE && at == 0);
    CHECK(nx_relaunch_check("garbage", NX_NEXT_NONE, now, f, 99, NULL, NULL, NULL) == NX_RELAUNCH_BAD);
    CHECK(nx_relaunch_check(NULL, NX_NEXT_NONE, now, f, 99, NULL, NULL, NULL) == NX_RELAUNCH_BAD);
    return 0;
}

/* an erpt report body: a msgpack map (fixstr keys; a string, a uint32, true, bin8, an array, a negative fixint) */
static size_t sample_report(uint8_t *b)
{
    size_t n = 0;
#define PUT(...) do { const uint8_t x_[] = {__VA_ARGS__}; memcpy(b + n, x_, sizeof x_); n += sizeof x_; } while (0)
#define PUTS(s) do { b[n++] = (uint8_t)(0xA0 | strlen(s)); memcpy(b + n, s, strlen(s)); n += strlen(s); } while (0)
    PUT(0x87);
    PUTS("ErrorCode"); PUTS("2168-0002");
    PUTS("ProgramId"); PUTS("0100000000001000");
    PUTS("OccurrenceTimestamp"); PUT(0xCE, 0x6B, 0x12, 0x34, 0x56);
    PUTS("AbortFlag"); PUT(0xC3);
    PUTS("Trace"); PUT(0xC4, 0x04, 0xDE, 0xAD, 0xBE, 0xEF);
    PUTS("List"); PUT(0x92, 0x01, 0xA2, 'h', 'i');
    PUTS("Neg"); PUT(0xFF);
#undef PUT
#undef PUTS
    return n;
}

/* Task 10 E2: an erpt body with an ErrorCode and a ProgramId (erpt writes it as a hex string, "%016lx") */
static size_t report_from(uint8_t *b, const char *program_id)
{
    size_t n = 0;
    b[n++] = 0x82;
    b[n++] = 0xA0 | 9; memcpy(b + n, "ErrorCode", 9); n += 9;
    b[n++] = 0xA0 | 9; memcpy(b + n, "2168-0002", 9); n += 9;
    b[n++] = 0xA0 | 9; memcpy(b + n, "ProgramId", 9); n += 9;
    b[n++] = (uint8_t)(0xA0 | strlen(program_id)); memcpy(b + n, program_id, strlen(program_id)); n += strlen(program_id);
    return n;
}

/* Task 10 E2 (R5 minor): the crash read-back has four slots and read the four newest reports of any program, so ours could
 * drop out behind other programs' reports. Of six reports (newest first), two from our ProgramId among four others: it
 * keeps both of ours, and fills the rest with the newest others, newest first. */
static int test_crash_reports_filtered_by_program_id(void)
{
    const uint64_t ours = 0x0400486024dec000ull;   /* the host title's id: a relaunch runs under the same one */
    const char *ids[6] = {"0100000000001000", "010000000000100D", "0400486024dec000",
                          "0100000000001000", "010000000000100d", "0400486024DEC000"};
    uint64_t pid[6];
    uint8_t b[128];
    for (int k = 0; k < 6; k++) {
        const size_t n = report_from(b, ids[k]);
        pid[k] = 7;
        CHECK(nx_erpt_program_id(b, n, &pid[k]) == 1);
    }
    CHECK(pid[0] == 0x0100000000001000ull && pid[1] == 0x010000000000100dull && pid[2] == ours && pid[5] == ours);
    uint32_t keep[6];
    CHECK(nx_erpt_prefer(pid, 6, ours, 4, keep) == 4);
    CHECK(keep[0] == 0 && keep[1] == 1 && keep[2] == 2 && keep[3] == 5);   /* both of ours kept, newest first */
    /* none of them ours, or our id unknown: the newest four, as before */
    CHECK(nx_erpt_prefer(pid, 6, 0x0100000000009999ull, 4, keep) == 4 && keep[0] == 0 && keep[3] == 3);
    CHECK(nx_erpt_prefer(pid, 6, 0, 4, keep) == 4 && keep[0] == 0 && keep[1] == 1 && keep[2] == 2 && keep[3] == 3);
    /* more of ours than slots: the newest of ours */
    CHECK(nx_erpt_prefer(pid, 6, ours, 1, keep) == 1 && keep[0] == 2);
    /* fewer reports than slots: all of them */
    CHECK(nx_erpt_prefer(pid, 3, ours, 4, keep) == 3 && keep[0] == 0 && keep[1] == 1 && keep[2] == 2);
    CHECK(nx_erpt_prefer(pid, 0, ours, 4, keep) == 0);
    /* no ProgramId, or one that is not 1-16 hex digits: not found (0) */
    const uint8_t noid[] = {0x81, 0xA1, 'A', 0x01};
    CHECK(nx_erpt_program_id(noid, sizeof noid, &pid[0]) == 0 && pid[0] == 0);
    CHECK(nx_erpt_program_id(b, report_from(b, "01000000000010g0"), &pid[0]) == 0 && pid[0] == 0);
    CHECK(nx_erpt_program_id(b, report_from(b, ""), &pid[0]) == 0);
    CHECK(nx_erpt_program_id(b, report_from(b, "01000000000010000"), &pid[0]) == 0);
    return 0;
}

static int test_erpt_report_body(void)
{
    uint8_t b[256];
    const size_t n = sample_report(b);
    char code[32], out[512];
    CHECK(nx_erpt_error_code(b, n, code, sizeof code) == 1 && strcmp(code, "2168-0002") == 0);
    CHECK(nx_erpt_fields(b, n, out, sizeof out) == 7);
    CHECK(strcmp(out, "ErrorCode=2168-0002; ProgramId=0100000000001000; OccurrenceTimestamp=1796355158; AbortFlag=true; "
                      "Trace=deadbeef; List=[2]; Neg=-1; ") == 0);
    /* cut short mid-field: the fields before it, and no more */
    CHECK(nx_erpt_fields(b, 30, out, sizeof out) == 1 && strcmp(out, "ErrorCode=2168-0002; ") == 0);
    /* a small out: ended, cut short */
    char tiny[12];
    nx_erpt_fields(b, n, tiny, sizeof tiny);
    CHECK(strlen(tiny) == sizeof tiny - 1 && strncmp(tiny, "ErrorCode=2", 11) == 0);
    /* no ErrorCode field */
    const uint8_t nocode[] = {0x81, 0xA1, 'A', 0x01};
    CHECK(nx_erpt_error_code(nocode, sizeof nocode, code, sizeof code) == 0);
    /* not a map at the start: the byte scan the first reader used still finds "ErrorCode" + a string */
    uint8_t odd[64] = {0x00, 0x13, 0x37};
    memcpy(odd + 3, "\xA9" "ErrorCode" "\xA9" "2347-0018", 20);
    CHECK(nx_erpt_error_code(odd, 23, code, sizeof code) == 1 && strcmp(code, "2347-0018") == 0);
    CHECK(nx_erpt_error_code(b, 0, code, sizeof code) == 0);
    return 0;
}

static int test_erpt_meaning(void)
{
    CHECK(strstr(nx_erpt_meaning("2168-0002"), "data abort") != NULL);
    CHECK(strstr(nx_erpt_meaning("2168-0006"), "break") != NULL);
    CHECK(strstr(nx_erpt_meaning("2345-0031"), "applet") != NULL);         /* LibnxError_InitFail_AM */
    CHECK(strstr(nx_erpt_meaning("2347-0018"), "homebrew loader") != NULL);
    CHECK(strstr(nx_erpt_meaning("2347-0099"), "homebrew loader") != NULL);   /* any loader code names the loader */
    CHECK(strstr(nx_erpt_meaning("2001-0106"), "kernel") != NULL);
    CHECK(strstr(nx_erpt_meaning("2124-4025"), "does not know") != NULL);
    CHECK(strstr(nx_erpt_meaning(""), "does not know") != NULL);
    return 0;
}

/* M4b fix round 5: the launcher's exit waits for heap still lent to a service (the socket service's transfer memory,
 * the software keyboard's work buffer), and only for that */
static int test_lease_kinds(void)
{
    char b[48];
    /* ordinary heap: nothing */
    CHECK(nx_lease_kinds(0x05, 0, 3) == 0);
    /* transfer memory with Perm_None: lent, waited for */
    CHECK(nx_lease_kinds(0x05, 0x1, 0) == NX_LEASE_LENT);
    CHECK(nx_lease_must_wait(nx_lease_kinds(0x05, 0x1, 0)));
    /* a request in flight: waited for */
    CHECK(nx_lease_kinds(0x05, 0x2, 3) == NX_LEASE_IPC);
    CHECK(nx_lease_must_wait(NX_LEASE_IPC));
    /* device mapped (the GPU): logged, not waited for */
    CHECK(nx_lease_kinds(0x05, 0x4, 3) == NX_LEASE_DEVICE);
    CHECK(!nx_lease_must_wait(NX_LEASE_DEVICE));
    /* read-only heap with no borrow: logged, not waited for */
    CHECK(nx_lease_kinds(0x05, 0, 1) == NX_LEASE_PERM);
    CHECK(!nx_lease_must_wait(NX_LEASE_PERM));
    /* uncached alone is not a lease */
    CHECK(nx_lease_kinds(0x05, 0x8, 3) == 0);
    /* other types are never judged: unmapped, code, a thread's stack mirror, shared memory */
    CHECK(nx_lease_kinds(0x00, 0x1, 0) == 0);
    CHECK(nx_lease_kinds(0x03, 0x1, 0) == 0);
    CHECK(nx_lease_kinds(0x0B, 0, 3) == 0);
    CHECK(nx_lease_kinds(0x06, 0x4, 3) == 0);
    /* several at once */
    CHECK(nx_lease_kinds(0x05, 0x7, 0) == (NX_LEASE_LENT | NX_LEASE_IPC | NX_LEASE_DEVICE));
    CHECK(!strcmp(nx_lease_name(0, b, sizeof b), "none"));
    CHECK(!strcmp(nx_lease_name(NX_LEASE_LENT, b, sizeof b), "lent"));
    CHECK(!strcmp(nx_lease_name(NX_LEASE_LENT | NX_LEASE_DEVICE | NX_LEASE_PERM, b, sizeof b), "lent+device+perm"));
    CHECK(!strcmp(nx_lease_name(NX_LEASE_IPC | NX_LEASE_LENT, b, 5), "lent"));   /* cut cleanly when out is short */
    return 0;
}

static int test_range_residual(void)
{
    nx_range out[4];
    uint64_t bytes = 99;
    /* nothing excluded: the block itself */
    CHECK(nx_range_residual(0x1000, 0x3000, NULL, 0, out, 4, &bytes) == 1);
    CHECK(out[0].addr == 0x1000 && out[0].size == 0x3000 && bytes == 0x3000);
    /* a thread stack covering all of it (a lent block that is only a stack): nothing left */
    const nx_range all[] = {{0x0, 0x10000}};
    CHECK(nx_range_residual(0x1000, 0x3000, all, 1, out, 4, &bytes) == 0 && bytes == 0);
    /* a stack merged with a lease after it (svcQueryMemory joins blocks of the same attributes) */
    const nx_range head[] = {{0x1000, 0x1000}};
    CHECK(nx_range_residual(0x1000, 0x3000, head, 1, out, 4, &bytes) == 1);
    CHECK(out[0].addr == 0x2000 && out[0].size == 0x2000 && bytes == 0x2000);
    /* a stack in the middle: two parts, in address order */
    const nx_range mid[] = {{0x2000, 0x1000}};
    CHECK(nx_range_residual(0x1000, 0x3000, mid, 1, out, 4, &bytes) == 2);
    CHECK(out[0].addr == 0x1000 && out[0].size == 0x1000 && out[1].addr == 0x3000 && out[1].size == 0x1000);
    CHECK(bytes == 0x2000);
    /* exclusions out of order, overlapping each other and the block's edges */
    const nx_range messy[] = {{0x3800, 0x1000}, {0x0, 0x1400}, {0x1200, 0x400}, {0x2000, 0x100}};
    CHECK(nx_range_residual(0x1000, 0x3000, messy, 4, out, 4, &bytes) == 2);
    CHECK(out[0].addr == 0x1600 && out[0].size == 0xA00 && out[1].addr == 0x2100 && out[1].size == 0x1700);
    CHECK(bytes == 0xA00 + 0x1700);
    /* exclusions that miss, or are empty */
    const nx_range miss[] = {{0x0, 0x1000}, {0x4000, 0x1000}, {0x2000, 0}};
    CHECK(nx_range_residual(0x1000, 0x3000, miss, 3, out, 4, &bytes) == 1 && bytes == 0x3000);
    /* more parts than room: counted and summed, only max stored */
    const nx_range comb[] = {{0x1100, 0x100}, {0x1300, 0x100}, {0x1500, 0x100}};
    CHECK(nx_range_residual(0x1000, 0x700, comb, 3, out, 2, &bytes) == 4);
    CHECK(out[0].addr == 0x1000 && out[1].addr == 0x1200 && bytes == 0x400);
    CHECK(nx_range_residual(0x1000, 0x700, comb, 3, NULL, 0, NULL) == 4);
    /* an empty block */
    CHECK(nx_range_residual(0x1000, 0, NULL, 0, out, 4, &bytes) == 0 && bytes == 0);
    /* the overlap test */
    const nx_range tracked[] = {{0x10000, 0x8000}, {0x40000, 0x1000}};
    CHECK(nx_range_overlaps(0x17000, 0x2000, tracked, 2) == 1);   /* its last page */
    CHECK(nx_range_overlaps(0x18000, 0x1000, tracked, 2) == 0);   /* just past it */
    CHECK(nx_range_overlaps(0xF000, 0x1000, tracked, 2) == 0);    /* just before it */
    CHECK(nx_range_overlaps(0x0, 0x100000, tracked, 2) == 1);     /* around both */
    CHECK(nx_range_overlaps(0x40000, 0, tracked, 2) == 0);        /* empty */
    CHECK(nx_range_overlaps(0x40000, 0x1000, tracked, 0) == 0);   /* nothing tracked */
    return 0;
}

static int test_failsafe_action(void)
{
    /* the toggle off (FF7NX_L_FAILSAFE=0): always the old behaviour */
    CHECK(nx_failsafe_action(NX_FS_AT_PLAY, 1, 3, NX_NEXT_PLAY, 0, 0) == NX_FS_PROCEED);
    CHECK(nx_failsafe_action(NX_FS_AFTER_TEARDOWN, 1, 3, NX_NEXT_PLAY, 0, 0) == NX_FS_PROCEED);
    CHECK(nx_failsafe_action(NX_FS_AFTER_TEARDOWN, 1, 3, NX_NEXT_LAUNCHER, 0, 0) == NX_FS_PROCEED);
    /* clean (nothing held, or all given back within the wait): proceed */
    CHECK(nx_failsafe_action(NX_FS_AT_PLAY, 1, 0, NX_NEXT_PLAY, 1, 0) == NX_FS_PROCEED);
    CHECK(nx_failsafe_action(NX_FS_AFTER_TEARDOWN, 1, 0, NX_NEXT_PLAY, 1, 0) == NX_FS_PROCEED);
    CHECK(nx_failsafe_action(NX_FS_AFTER_TEARDOWN, 1, 0, NX_NEXT_LAUNCHER, 1, 0) == NX_FS_PROCEED);
    /* not checked (no heap override from the loader): nothing known, proceed as before */
    CHECK(nx_failsafe_action(NX_FS_AT_PLAY, 0, 0, NX_NEXT_PLAY, 1, 0) == NX_FS_PROCEED);
    CHECK(nx_failsafe_action(NX_FS_AFTER_TEARDOWN, 0, 0, NX_NEXT_PLAY, 1, 0) == NX_FS_PROCEED);
    /* still held at Play: the dialog, borealis stays up */
    CHECK(nx_failsafe_action(NX_FS_AT_PLAY, 1, 1, NX_NEXT_PLAY, 1, 0) == NX_FS_DIALOG_STAY);
    CHECK(nx_failsafe_action(NX_FS_AT_PLAY, 1, 7, NX_NEXT_PLAY, 1, 0) == NX_FS_DIALOG_STAY);
    /* at Play only a Play is judged */
    CHECK(nx_failsafe_action(NX_FS_AT_PLAY, 1, 1, NX_NEXT_NONE, 1, 0) == NX_FS_PROCEED);
    /* still held after the teardown, the exit would load this NRO again: no next load, wait for HOME -> Close */
    CHECK(nx_failsafe_action(NX_FS_AFTER_TEARDOWN, 1, 1, NX_NEXT_PLAY, 1, 0) == NX_FS_NO_NEXT_LOAD_WAIT);
    CHECK(nx_failsafe_action(NX_FS_AFTER_TEARDOWN, 1, 2, NX_NEXT_LAUNCHER, 1, 0) == NX_FS_NO_NEXT_LOAD_WAIT);
    /* ... but an exit to hbmenu goes ahead (the ruling covers Play and Launcher) */
    CHECK(nx_failsafe_action(NX_FS_AFTER_TEARDOWN, 1, 1, NX_NEXT_NONE, 1, 0) == NX_FS_PROCEED);
    CHECK(nx_failsafe_action(NX_FS_AFTER_TEARDOWN, 1, 1, NX_NEXT_HBMENU, 1, 0) == NX_FS_PROCEED);
    /* an unknown stage changes nothing */
    CHECK(nx_failsafe_action((nx_fs_stage)0, 1, 1, NX_NEXT_PLAY, 1, 0) == NX_FS_PROCEED);
    CHECK(!strcmp(nx_failsafe_action_name(NX_FS_PROCEED), "proceed"));
    CHECK(!strcmp(nx_failsafe_action_name(NX_FS_DIALOG_STAY), "dialog-and-stay"));
    CHECK(!strcmp(nx_failsafe_action_name(NX_FS_NO_NEXT_LOAD_WAIT), "no-next-load-and-wait"));
    CHECK(!strcmp(nx_failsafe_action_name((nx_fs_action)9), "?"));
    /* the exit request already taken by borealis' last applet loop (HOME -> Close after Play's click) */
    CHECK(nx_failsafe_action(NX_FS_AFTER_TEARDOWN, 1, 2, NX_NEXT_PLAY, 1, 1) == NX_FS_NO_NEXT_LOAD_EXIT);   /* held */
    CHECK(nx_failsafe_action(NX_FS_AFTER_TEARDOWN, 1, 0, NX_NEXT_PLAY, 1, 1) == NX_FS_NO_NEXT_LOAD_EXIT);   /* clean */
    CHECK(nx_failsafe_action(NX_FS_AFTER_TEARDOWN, 0, 0, NX_NEXT_LAUNCHER, 1, 1) == NX_FS_NO_NEXT_LOAD_EXIT); /* unchecked */
    CHECK(nx_failsafe_action(NX_FS_AFTER_TEARDOWN, 1, 2, NX_NEXT_NONE, 1, 1) == NX_FS_PROCEED);     /* to hbmenu anyway */
    CHECK(nx_failsafe_action(NX_FS_AFTER_TEARDOWN, 1, 2, NX_NEXT_HBMENU, 1, 1) == NX_FS_PROCEED);
    CHECK(nx_failsafe_action(NX_FS_AFTER_TEARDOWN, 1, 2, NX_NEXT_PLAY, 0, 1) == NX_FS_PROCEED);     /* toggle off: as before */
    CHECK(nx_failsafe_action(NX_FS_AT_PLAY, 1, 1, NX_NEXT_PLAY, 1, 1) == NX_FS_DIALOG_STAY);       /* not looked at at Play */
    CHECK(nx_failsafe_action(NX_FS_AT_PLAY, 1, 0, NX_NEXT_PLAY, 1, 1) == NX_FS_PROCEED);
    CHECK(!strcmp(nx_failsafe_action_name(NX_FS_NO_NEXT_LOAD_EXIT), "no-next-load-exit"));
    return 0;
}

/* L7 fix round 1: after a refused Play, whether the socket service is opened again. Never while the socket's own lease
 * is still held (a new transfer-memory buffer could land on memory bsd still maps), nor once an exit is chosen or the
 * system asked for one; an unknown lease state (no heap override: nothing reuses the heap) reopens. */
static int test_reopen_sockets_action(void)
{
    CHECK(nx_reopen_sockets_action(0, 0, 0, 0) == NX_REOPEN_YES);
    CHECK(nx_reopen_sockets_action(0, 0, 0, -1) == NX_REOPEN_YES);
    CHECK(nx_reopen_sockets_action(1, 0, 0, 1) == NX_REOPEN_ALREADY_OPEN);   /* refused before the close */
    CHECK(nx_reopen_sockets_action(0, 0, 0, 1) == NX_REOPEN_SKIP_SOCKET_LEASE);
    CHECK(nx_reopen_sockets_action(0, 0, 1, 0) == NX_REOPEN_SKIP_EXIT_REQUESTED);
    CHECK(nx_reopen_sockets_action(0, 1, 0, 0) == NX_REOPEN_SKIP_EXIT_CHOSEN);
    CHECK(nx_reopen_sockets_action(0, 1, 1, 1) == NX_REOPEN_SKIP_EXIT_CHOSEN);
    CHECK(nx_reopen_sockets_action(0, 0, 1, 1) == NX_REOPEN_SKIP_EXIT_REQUESTED);
    CHECK(!strcmp(nx_reopen_sockets_action_name(NX_REOPEN_YES), "reopened"));
    CHECK(!strcmp(nx_reopen_sockets_action_name(NX_REOPEN_ALREADY_OPEN), "still open"));
    CHECK(!strcmp(nx_reopen_sockets_action_name(NX_REOPEN_SKIP_SOCKET_LEASE), "kept closed: the socket's lease is still held"));
    CHECK(!strcmp(nx_reopen_sockets_action_name(NX_REOPEN_SKIP_EXIT_REQUESTED), "kept closed: the system asked the program to exit"));
    CHECK(!strcmp(nx_reopen_sockets_action_name(NX_REOPEN_SKIP_EXIT_CHOSEN), "kept closed: an exit is chosen"));
    CHECK(!strcmp(nx_reopen_sockets_action_name((nx_reopen_action)9), "?"));
    CHECK(nx_reopen_sockets_online(NX_REOPEN_YES) && nx_reopen_sockets_online(NX_REOPEN_ALREADY_OPEN));
    CHECK(!nx_reopen_sockets_online(NX_REOPEN_SKIP_SOCKET_LEASE) && !nx_reopen_sockets_online(NX_REOPEN_SKIP_EXIT_REQUESTED));
    return 0;
}

static int test_boot_trail(void)
{
    char line[64];
    CHECK(nx_boot_stage_format(line, sizeof line, 1234, "load: main") == 0 && strcmp(line, "t=1234 load: main\n") == 0);
    char small[8];
    CHECK(nx_boot_stage_format(small, sizeof small, 1234, "load: main") == -1 && small[0] == 0);
    const char *trail = "t=100 exit: userAppExit\nt=200 exit: back to hbloader\nnoise\nt=5000 load: userAppInit\nt=5100 load: main";
    CHECK(nx_boot_trail_last_before(trail, 4000, line, sizeof line) == 1 && strcmp(line, "t=200 exit: back to hbloader") == 0);
    CHECK(nx_boot_trail_last_before(trail, 99999, line, sizeof line) == 1 && strcmp(line, "t=5100 load: main") == 0);
    CHECK(nx_boot_trail_last_before(trail, 50, line, sizeof line) == 0);
    CHECK(nx_boot_trail_last_before("", 50, line, sizeof line) == 0);
    CHECK(nx_boot_trail_last_before(trail, 150, small, sizeof small) == 1 && strcmp(small, "t=100 e") == 0);   /* cut */
    return 0;
}

static int test_next_name(void)
{
    CHECK(strcmp(nx_next_name(NX_NEXT_NONE), "none") == 0);
    CHECK(strcmp(nx_next_name(NX_NEXT_LAUNCHER), "launcher") == 0);
    CHECK(strcmp(nx_next_name(NX_NEXT_PLAY), "play") == 0);
    CHECK(strcmp(nx_next_name(NX_NEXT_HBMENU), "hbmenu") == 0);
    return 0;
}

/* The quick menu's hold on the pad (src/host/ff7_pad_capture.h, run by ff7_pad_common.c on every read of pad 0).
 * XInput bits as nx_pad_map.c makes them: Minus 0x20 (Back), Plus 0x10 (Start), L 0x100, A 0x2000 (Nintendo layout). */
static int test_quickmenu_combo(void)
{
    unsigned short hold = 0xFFFF, press = 0xFFFF;
    /* the combo setting (FF7_QUICKMENU_COMBO): every name but the last is held, the last is pressed */
    CHECK(ff7_pad_combo_parse("minus+plus", &hold, &press) == 0 && hold == 0x0020 && press == 0x0010);
    CHECK(ff7_pad_combo_parse("l+r+plus", &hold, &press) == 0 && hold == 0x0300 && press == 0x0010);
    CHECK(ff7_pad_combo_parse("MINUS+Y", &hold, &press) == 0 && hold == 0x0020 && press == 0x4000);
    CHECK(ff7_pad_combo_parse("rstick", &hold, &press) == 0 && hold == 0 && press == 0x0080);
    hold = press = 7;
    CHECK(ff7_pad_combo_parse("minus+banana", &hold, &press) == -1 && hold == 7 && press == 7);   /* refused: nothing set */
    CHECK(ff7_pad_combo_parse("", &hold, &press) == -1);
    CHECK(ff7_pad_combo_parse("minus+", &hold, &press) == -1);
    CHECK(ff7_pad_combo_parse(NULL, &hold, &press) == -1);
    CHECK(ff7_pad_combo_parse("plus+plus", &hold, &press) == -1);   /* the pressed button cannot also be held */

    ff7_pad_hold c;
    memset(&c, 0, sizeof c);
    /* no combo set (Android, FF7_QUICKMENU=0): Minus then Plus is the game's */
    CHECK(ff7_pad_capture_step(&c, 0x0020, 0) == 0);
    CHECK(ff7_pad_capture_step(&c, 0x0030, 0) == 0 && !c.open && !c.fired);
    CHECK(ff7_pad_capture_step(&c, 0, 0) == 0);

    c.hold = 0x0020; c.press = 0x0010;
    /* Plus alone: the game's */
    CHECK(ff7_pad_capture_step(&c, 0x0010, 0) == 0 && !c.open && !c.fired);
    CHECK(ff7_pad_capture_step(&c, 0, 0) == 0);
    /* Plus held, then Minus: not the combo (hold Minus, then press Plus) */
    CHECK(ff7_pad_capture_step(&c, 0x0010, 0) == 0);
    CHECK(ff7_pad_capture_step(&c, 0x0030, 0) == 0 && !c.open);
    CHECK(ff7_pad_capture_step(&c, 0, 0) == 0);
    /* Minus with L, R and the d-pad are the save-state shortcuts: never the menu */
    CHECK(ff7_pad_capture_step(&c, 0x0020, 0) == 0);
    CHECK(ff7_pad_capture_step(&c, 0x0120, 0) == 0 && !c.open);
    CHECK(ff7_pad_capture_step(&c, 0x0020, 0) == 0);
    /* Minus held, then Plus: the menu opens, and the game reads nothing from that read on */
    CHECK(ff7_pad_capture_step(&c, 0x0030, 0) == 1 && c.open && c.fired);
    CHECK(ff7_pad_capture_active(&c));
    /* a second press while open does not fire it again */
    c.fired = 0;
    CHECK(ff7_pad_capture_step(&c, 0x0020, 0) == 1);
    CHECK(ff7_pad_capture_step(&c, 0x0030, 0) == 1 && !c.fired);
    return 0;
}

static int test_quickmenu_masks_pad(void)
{
    ff7_pad_hold c;
    memset(&c, 0, sizeof c);
    c.hold = 0x0020; c.press = 0x0010;
    CHECK(ff7_pad_capture_step(&c, 0x0020, 0) == 0);
    CHECK(ff7_pad_capture_step(&c, 0x0030, 0) == 1 && c.open);
    /* while the menu is open, every read is masked: menu buttons, triggers, anything */
    CHECK(ff7_pad_capture_step(&c, 0x2000, 0) == 1);
    CHECK(ff7_pad_capture_step(&c, 0, 1) == 1);
    CHECK(ff7_pad_capture_step(&c, 0, 0) == 1);
    /* closed with B still held: the game still reads nothing until every button is let go */
    CHECK(ff7_pad_capture_step(&c, 0x1000, 0) == 1);
    ff7_pad_capture_set(&c, 0);
    CHECK(!c.open && c.draining && ff7_pad_capture_active(&c));
    CHECK(ff7_pad_capture_step(&c, 0x1000, 0) == 1);
    CHECK(ff7_pad_capture_step(&c, 0x1004, 0) == 1);   /* another button pressed meanwhile: still held back */
    CHECK(ff7_pad_capture_step(&c, 0x0004, 0) == 1);
    CHECK(ff7_pad_capture_step(&c, 0, 1) == 1);        /* a trigger still down */
    CHECK(ff7_pad_capture_step(&c, 0, 0) == 0 && !ff7_pad_capture_active(&c));   /* all up: the game has the pad again */
    CHECK(ff7_pad_capture_step(&c, 0x2000, 0) == 0);   /* and sees the next press */
    CHECK(ff7_pad_capture_step(&c, 0, 0) == 0);
    /* closed with nothing held: the next read is the game's */
    CHECK(ff7_pad_capture_step(&c, 0x0020, 0) == 0);
    CHECK(ff7_pad_capture_step(&c, 0x0030, 0) == 1);
    CHECK(ff7_pad_capture_step(&c, 0, 0) == 1);
    ff7_pad_capture_set(&c, 0);
    CHECK(ff7_pad_capture_step(&c, 0, 0) == 0);
    /* opened by the menu itself (ff7_pad_capture(1)) and closed again; that is not the combo firing */
    c.fired = 0;                                       /* the earlier opens were taken (ff7_pad_take_combo) */
    ff7_pad_capture_set(&c, 1);
    CHECK(c.open && !c.fired && ff7_pad_capture_step(&c, 0, 0) == 1);
    ff7_pad_capture_set(&c, 0);
    CHECK(ff7_pad_capture_step(&c, 0, 0) == 0);
    /* what the game reads when masked: nothing at all */
    ff7_pad_state st = { 0xFFFF, 255, 255, 100, -100, 200, -200 };
    ff7_pad_capture_blank(&st);
    CHECK(st.buttons == 0 && st.left_trigger == 0 && st.right_trigger == 0 && st.lx == 0 && st.ly == 0 && st.rx == 0 && st.ry == 0);
    return 0;
}

/* M4a TLS spike (bring-up): the verdict on one HTTPS GET */
static nx_tls_result tls_res(int code, long http, size_t bytes, const char *head)
{
    nx_tls_result r;
    memset(&r, 0, sizeof r);
    r.curl_code = code, r.http = http, r.bytes = bytes;
    if (head) snprintf(r.head, sizeof r.head, "%s", head);
    return r;
}

static int test_tls_verdict(void)
{
    char why[160];
    nx_tls_result r = tls_res(0, 200, 5000, "<?xml");
    CHECK(nx_tls_verdict(&r, "<", 0, why, sizeof why) == 1);
    r = tls_res(0, 200, 12, "{\"a\"");
    CHECK(nx_tls_verdict(&r, "{[", 0, why, sizeof why) == 1);
    r = tls_res(0, 200, 5, "[1,2]");
    CHECK(nx_tls_verdict(&r, "{[", 0, why, sizeof why) == 1);
    r = tls_res(0, 200, 900, "<html");                   /* a sign-in or error page, not the JSON */
    CHECK(nx_tls_verdict(&r, "{[", 0, why, sizeof why) == 0);
    CHECK(strstr(why, "<html") != NULL);
    r = tls_res(0, 200, 0, "");                          /* 0 bytes */
    CHECK(nx_tls_verdict(&r, "<", 0, why, sizeof why) == 0);
    r = tls_res(0, 404, 120, "<?xml");                   /* not 200 */
    CHECK(nx_tls_verdict(&r, "<", 0, why, sizeof why) == 0);
    r = tls_res(60, 0, 0, "");                           /* a refusal where success was expected */
    CHECK(nx_tls_verdict(&r, "<", 0, why, sizeof why) == 0);
    CHECK(strstr(why, "curl 60") != NULL);
    /* refusal expected (expired, untrusted-root and wrong.host on badssl.com) */
    r = tls_res(60, 0, 0, "");                           /* CURLE_PEER_FAILED_VERIFICATION */
    CHECK(nx_tls_verdict(&r, NULL, 1, why, sizeof why) == 1);
    r = tls_res(35, 0, 0, "");                           /* CURLE_SSL_CONNECT_ERROR */
    CHECK(nx_tls_verdict(&r, NULL, 1, why, sizeof why) == 1);
    r = tls_res(0, 200, 600, "<!DOC");
    CHECK(nx_tls_verdict(&r, NULL, 1, why, sizeof why) == 0);
    CHECK(strstr(why, "verification is off") != NULL);
    CHECK(strstr(why, "expired") == NULL);               /* the same text for every refusal GET (date, chain, host) */
    r = tls_res(6, 0, 0, "");                            /* CURLE_COULDNT_RESOLVE_HOST proves no refusal */
    CHECK(nx_tls_verdict(&r, NULL, 1, why, sizeof why) == 0);
    /* no why buffer, and a NULL result */
    r = tls_res(0, 200, 5000, "<?xml");
    CHECK(nx_tls_verdict(&r, "<", 0, NULL, 0) == 1);
    CHECK(nx_tls_verdict(NULL, "<", 0, why, sizeof why) == 0);
    return 0;
}


static int is_identity(const uint8_t m[NX_BUTTON_MAP_N])
{
    for (int i = 0; i < NX_BUTTON_MAP_N; i++) if (m[i] != i) return 0;
    return 1;
}

static int test_frame_rate_max(void)
{
    CHECK(nx_frame_rate_max(4, 1) == 120);
    CHECK(nx_frame_rate_max(4, 0) == 60);
    CHECK(nx_frame_rate_max(3, 1) == 60);
    CHECK(nx_frame_rate_max(-1, 1) == 60);
    CHECK(nx_frame_rate_max(0, 1) == 60);
    return 0;
}

static int test_frame_rate_should_apply(void)
{
    CHECK(nx_frame_rate_should_apply(120, 60) == 1);   /* a change: ask */
    CHECK(nx_frame_rate_should_apply(120, 120) == 0);  /* already asked (applied or failed): not again, no per-frame retry */
    CHECK(nx_frame_rate_should_apply(60, 120) == 1);   /* back to 60: ask once more */
    CHECK(nx_frame_rate_should_apply(60, 60) == 0);
    return 0;
}

static int test_button_map_parse(void)
{
    uint8_t m[NX_BUTTON_MAP_N];
    CHECK(nx_button_map_parse("map=0,1,2,3,4,5,6,7,8,9\n", m) == 1 && is_identity(m));
    CHECK(nx_button_map_parse("map=1,0,2,3,4,5,6,7,8,9", m) == 1);
    CHECK(m[0] == 1 && m[1] == 0 && m[2] == 2 && m[9] == 9);
    CHECK(nx_button_map_parse("map=0,1,2,3,4,5,6,7,8", m) == 0 && is_identity(m));          /* nine values */
    CHECK(nx_button_map_parse("map=0,1,2,3,4,5,6,7,8,10", m) == 0 && is_identity(m));       /* a 10 */
    CHECK(nx_button_map_parse("map=0,1,2,3,4,5,6,7,8,8", m) == 0 && is_identity(m));        /* a repeat */
    CHECK(nx_button_map_parse("map=0,0,0,0,0,0,0,0,0,0", m) == 0 && is_identity(m));        /* button_map_invalid_identity */
    CHECK(nx_button_map_parse("x", m) == 0 && is_identity(m));
    CHECK(nx_button_map_parse(NULL, m) == 0 && is_identity(m));
    return 0;
}

static int test_pad_remap(void)
{
    uint8_t id[NX_BUTTON_MAP_N], ab[NX_BUTTON_MAP_N], zp[NX_BUTTON_MAP_N];
    CHECK(nx_button_map_parse("map=0,1,2,3,4,5,6,7,8,9", id) == 1);
    CHECK(nx_button_map_parse("map=1,0,2,3,4,5,6,7,8,9", ab) == 1);
    for (int b = 0; b < 16; b++) CHECK(nx_pad_remap(1ull << b, id) == (1ull << b));
    CHECK(nx_pad_remap(1ull << 0, ab) == (1ull << 1));
    CHECK(nx_pad_remap(1ull << 1, ab) == (1ull << 0));
    CHECK(nx_pad_remap(3ull, ab) == 3ull);
    /* sticks' clicks (4, 5) and the D-pad (12..15) pass through */
    const uint64_t other = (1ull << 4) | (1ull << 5) | (0xFull << 12);
    CHECK(nx_pad_remap(other | 1ull, ab) == (other | 2ull));
    /* ZL (index 6) and Plus (index 9) swapped: ZL's bit 8 becomes Plus' bit 10, and Plus' goes to ZL */
    CHECK(nx_button_map_parse("map=0,1,2,3,4,5,9,7,8,6", zp) == 1);
    CHECK(nx_pad_remap(1ull << 8, zp) == (1ull << 10));
    CHECK(nx_pad_remap(1ull << 10, zp) == (1ull << 8));
    return 0;
}

/* S1a (Q-S1-2 run 2): the GPU teardown's heap walk (nx_gpu_teardown.c) logs the blocks that are not plain heap. */
static int test_nx_mem_block_odd(void)
{
    char b[96];
    CHECK(nx_mem_block_odd(5, 0, 3) == 0);    /* heap, no attribute, RW: plain */
    CHECK(nx_mem_block_odd(0, 0, 0) == 0);    /* unmapped: nothing to say */
    CHECK(nx_mem_block_odd(5, 1, 0) == 1);    /* heap lent out (transfer memory's source): borrowed, no permission */
    CHECK(nx_mem_block_odd(5, 4, 3) == 1);    /* device mapped (nvmap) */
    CHECK(nx_mem_block_odd(5, 0, 1) == 1);    /* read only */
    CHECK(nx_mem_block_odd(0x0E, 0, 3) == 1); /* another type */
    CHECK(strcmp(nx_mem_attr_text(0, b, sizeof b), "none") == 0);
    CHECK(strcmp(nx_mem_attr_text(1, b, sizeof b), "borrowed") == 0);
    CHECK(strcmp(nx_mem_attr_text(5, b, sizeof b), "borrowed,device") == 0);
    CHECK(strcmp(nx_mem_attr_text(0x1f, b, sizeof b), "borrowed,ipc,device,uncached,permlocked") == 0);
    CHECK(strcmp(nx_mem_attr_text(0x22, b, sizeof b), "ipc,0x20") == 0);
    char small[6];
    CHECK(strlen(nx_mem_attr_text(0x1f, small, sizeof small)) < sizeof small);   /* cut, always ended */
    return 0;
}

/* S1a (Q-S1-2 run 3): the bring-up's "still locked at exit" check places each odd heap block against the NRO's own
 * heap [lo, hi). Run 3's numbers: the NRO image hbloader mapped [0x798aa00000, +0x701000), the own heap from
 * 0x798b101000 to 0x7a0b200000, the leaked std::thread stack at 0x798b127000, the guest window's sources above. */
static int test_nx_heap_place(void)
{
    const uint64_t lo = 0x798b101000ull, hi = 0x7a0b200000ull;
    CHECK(nx_heap_place(0x798aa00000ull, 0x701000, lo, hi) == NX_HEAP_PLACE_BELOW);   /* ends exactly at lo */
    CHECK(nx_heap_place(0x798b127000ull, 0x21000, lo, hi) == NX_HEAP_PLACE_OWN);      /* run 3's crash address */
    CHECK(nx_heap_place(0x7a0b200000ull, 0x2000000, lo, hi) == NX_HEAP_PLACE_ABOVE);  /* starts exactly at hi */
    CHECK(nx_heap_place(lo, 0x1000, lo, hi) == NX_HEAP_PLACE_OWN);                    /* the first own page */
    CHECK(nx_heap_place(hi - 0x1000, 0x1000, lo, hi) == NX_HEAP_PLACE_OWN);           /* the last own page */
    CHECK(nx_heap_place(lo - 0x1000, 0x2000, lo, hi) == NX_HEAP_PLACE_OWN);           /* straddles lo: overlaps */
    CHECK(nx_heap_place(hi - 0x1000, 0x2000, lo, hi) == NX_HEAP_PLACE_OWN);           /* straddles hi: overlaps */
    CHECK(nx_heap_place(lo - 0x1000, (hi - lo) + 0x2000, lo, hi) == NX_HEAP_PLACE_OWN); /* covers it all */
    CHECK(nx_heap_place(lo, 0, lo, hi) == NX_HEAP_PLACE_BELOW);                       /* empty: nothing to place */
    CHECK(nx_heap_place(UINT64_MAX - 0xfff, 0x2000, lo, hi) == NX_HEAP_PLACE_ABOVE);  /* wraps: clamped, no overlap */
    /* an unknown own heap (hi <= lo) hides nothing: every non-empty block counts as own */
    CHECK(nx_heap_place(0x798aa00000ull, 0x701000, 0, 0) == NX_HEAP_PLACE_OWN);
    CHECK(nx_heap_place(0x7a0b200000ull, 0x2000000, hi, lo) == NX_HEAP_PLACE_OWN);
    return 0;
}

static int test_display_hz(void)
{
    CHECK(nx_catch_up_hz(120, 1) == 120.0f);   /* handheld: the 120 request is shown */
    CHECK(nx_catch_up_hz(120, 0) == 60.0f);    /* docked: the TV stays at 60 whatever was asked */
    CHECK(nx_catch_up_hz(60, 1) == 60.0f);
    CHECK(nx_catch_up_hz(60, 0) == 60.0f);
    CHECK(nx_catch_up_hz(0, 1) == 60.0f);      /* unknown: 60, never 0 */
    CHECK(nx_catch_up_hz(0, 0) == 60.0f);
    return 0;
}

static int test_test_crash_seconds(void)
{
#define TCS(lit) nx_test_crash_seconds((lit), sizeof(lit) - 1)
    CHECK(TCS("") == NX_TEST_CRASH_DEFAULT_S);
    CHECK(TCS("\n") == NX_TEST_CRASH_DEFAULT_S);
    CHECK(TCS("30") == 30);
    CHECK(TCS(" 45 \r\n") == 45);
    CHECK(TCS("1") == 1);
    CHECK(TCS("3600") == 3600);
    CHECK(TCS("0") == NX_TEST_CRASH_DEFAULT_S);
    CHECK(TCS("3601") == NX_TEST_CRASH_DEFAULT_S);
    CHECK(TCS("12s") == NX_TEST_CRASH_DEFAULT_S);
    CHECK(TCS("-5") == NX_TEST_CRASH_DEFAULT_S);
    CHECK(TCS("1 2") == NX_TEST_CRASH_DEFAULT_S);
    CHECK(TCS("99999999999") == NX_TEST_CRASH_DEFAULT_S);
    CHECK(nx_test_crash_seconds("25garbage", 2) == 25);   /* only n bytes count */
#undef TCS
    return 0;
}

/* newlib's bins of free chunks (nx_heap.c). As newlib keeps them: the larger chunks in the higher bins, each ring falling in size
 * through fd; bin 1 holds the rest of the chunk malloc last cut, of any size. */
typedef struct nl_test_chunk { size_t prev_size, size; struct nl_test_chunk *fd, *bk; } nl_test_chunk;
static void *nl_av[258];
static nl_test_chunk nl_c[4000];
static void nl_empty(size_t end)
{
    for (int i = 0; i < 128; i++) { nl_test_chunk *b = (nl_test_chunk *)&nl_av[2 * i]; b->fd = b->bk = b; }
    nl_c[0].size = end | 1;   /* the chunk at the heap's end, with a flag */
    nl_av[2] = &nl_c[0];
}
static void nl_put(int k, int bin, size_t size)   /* _free_r: before the first one through fd that is not larger */
{
    nl_test_chunk *b = (nl_test_chunk *)&nl_av[2 * bin], *at = b->fd;
    while (at != b && at->size > size) at = at->fd;
    nl_c[k].size = size | (size_t)(rand() & 1);
    nl_c[k].fd = at; nl_c[k].bk = at->bk; at->bk->fd = &nl_c[k]; at->bk = &nl_c[k];
}
static int nl_falling(const void *a, const void *b) { const size_t x = *(const size_t *)a, y = *(const size_t *)b; return x > y ? -1 : x < y; }
static int test_newlib_free(void)
{
    unsigned seen;
    srand(9);
    for (int t = 0; t < 300; t++) {
        const size_t end = (size_t)(rand() % 100000) * 16, rest = rand() % 3 ? (size_t)(rand() % 0x1000000) * 16 : 0;
        const int n = t % 8 ? rand() % 1500 : rand() % 3;
        static size_t sizes[4000];
        size_t all = end + rest;
        nl_empty(end);
        if (rest) nl_put(1, 1, rest);
        for (int k = 0; k < n; k++) {
            const int i = rand() % 4 ? 126 : 2 + rand() % 125;   /* most in the bin for everything over 700 KB */
            sizes[k] = ((size_t)i << 24) + (size_t)(rand() % 0x100000) * 16;
            nl_put(k + 2, i, sizes[k]);
            all += sizes[k];
        }
        const unsigned there = 1 + (rest != 0) + (unsigned)n;
        CHECK(nx_newlib_free(nl_av, UINT64_MAX, ~0u, &seen) == all && seen == there);
        /* within a bound: the end, the rest, and the largest others, to the byte */
        qsort(sizes, (size_t)n, sizeof *sizes, nl_falling);
        const unsigned most = 2 + (unsigned)(rand() % 600);
        size_t want = end + rest;
        for (unsigned k = 0; k < (unsigned)n && k < most - 1 - (rest != 0); k++) want += sizes[k];
        CHECK(nx_newlib_free(nl_av, UINT64_MAX, most, &seen) == want && seen == (there < most ? there : most));
        const uint64_t enough = all ? (uint64_t)rand() * 65536 % all : 0;
        CHECK(nx_newlib_free(nl_av, enough, ~0u, &seen) >= enough && seen <= there);
    }
    /* 73 MB left of the chunk malloc last cut, and over 400 small ones in the bins above it */
    nl_empty(4096);
    nl_put(1, 1, 73u << 20);
    for (int k = 2; k < 1200; k++) nl_put(k, 40 + k % 60, 4096);
    CHECK(nx_newlib_free(nl_av, UINT64_MAX, 400, &seen) == 4096 + (73u << 20) + 398 * 4096 && seen == 400);
    /* a bin over the bound: its largest count */
    nl_empty(0);
    for (int k = 1; k <= 500; k++) nl_put(k, 126, (size_t)(1 + k) << 20);
    CHECK(nx_newlib_free(nl_av, UINT64_MAX, 101, &seen) == (uint64_t)(501 + 402) * 50 << 20);
    return 0;
}

/* The whole look, beside a thread that makes the heap grow: sbrk(0) loads the end and stores it again, so it must not run while malloc does. */
static pthread_mutex_t nl_mutex = PTHREAD_MUTEX_INITIALIZER;
static __thread int nl_held;
static char *_Atomic nl_end;
static atomic_int nl_unlocked, nl_undone, nl_stop;
static void nl_lock(void) { pthread_mutex_lock(&nl_mutex); nl_held++; }
static void nl_unlock(void) { nl_held--; pthread_mutex_unlock(&nl_mutex); }
static char *nl_sbrk(long n)   /* libsysbase's _sbrk_r */
{
    if (!nl_held) nl_unlocked++;
    char *was = nl_end;
    sched_yield();
    nl_end = was + n;
    return was;
}
static char *nl_heap_end(void) { return nl_sbrk(0); }
static void *nl_grow(void *base)
{
    char *mine = base;   /* newlib's: where the chunk at the heap's end stops */
    for (int i = 0; i < 20000; i++) {
        nl_lock();
        if (nl_sbrk(4096) < mine) nl_undone++;   /* _malloc_r then returns NULL */
        mine += 4096;
        nl_unlock();
    }
    nl_stop = 1;
    return NULL;
}
static int test_newlib_look(void)
{
    char *const heap = (char *)0x100000000;   /* addresses only */
    char *const limit = heap + (200u << 20);
    nl_empty(64);
    nl_put(1, 1, 1024);
    nl_end = heap;
    nx_newlib h = { nl_lock, nl_unlock, nl_heap_end, limit, nl_av };
    CHECK(nx_newlib_look(&h, 0, 400) == 200u << 20 && nx_newlib_look(&h, 200u << 20, 400) == 200u << 20 && !nl_held);   /* enough untouched */
    CHECK(nx_newlib_look(&h, UINT64_MAX, 400) == (200u << 20) + 64 + 1024 && !nl_held);
    h.bins = NULL;
    CHECK(nx_newlib_look(&h, UINT64_MAX, 400) == 200u << 20 && !nl_held);
    h.bins = nl_av;
    nl_end = (char *)-1;   /* no heap */
    CHECK(nx_newlib_look(&h, UINT64_MAX, 400) == 64 + 1024 && !nl_held && !nl_unlocked);
    nl_end = heap;
    pthread_t th;
    long looks = 0;
    CHECK(pthread_create(&th, NULL, nl_grow, heap) == 0);
    while (!nl_stop) { nx_newlib_look(&h, looks % 2 ? 0 : UINT64_MAX, 400); looks++; }
    CHECK(pthread_join(th, NULL) == 0);
    CHECK(looks > 10 && !nl_unlocked && !nl_undone && nl_end == heap + 20000L * 4096);
    return 0;
}

int main(void)
{
    int fails = 0;
    fails += test_test_crash_seconds();
    fails += test_nx_heap_split();
    fails += test_heap_limits();
    fails += test_newlib_free();
    fails += test_newlib_look();
    fails += test_nx_launch_problem();
    fails += test_nx_launch_refusal();
    fails += test_nx_boot_failure_message();
    fails += test_nx_env_load();
    fails += test_nx_erpt_window();
    fails += test_nx_marker_time();
    fails += test_nx_marker_wrote_ff7log();
    fails += test_nx_log_tail_exception();
    fails += test_nx_erpt_fields_say_crash();
    fails += test_nx_pad_map_nintendo();
    fails += test_nx_pad_map_xbox();
    fails += test_nx_pad_triggers_sticks();
    fails += test_nx_keyboard_map();
    fails += test_nx_display_change();
    fails += test_display_target();
    fails += test_display_hz();
    fails += test_nx_mem_block_odd();
    fails += test_nx_heap_place();
    fails += test_nx_focus_park();
    fails += test_nx_required_files();
    fails += test_nx_exit_handoff();
    fails += test_nx_thread_reg();
    fails += test_nx_detach_marks();
    fails += test_nx_detach_reaper();
    fails += test_nx_detach_not_ended();
    fails += test_nx_reaper_failed_join_bounded();
    fails += test_nx_exit_decision();
    fails += test_nx_exit_finish();
    fails += test_heap_restore_skipped_after_failed_release();
    fails += test_static_fatal_after_main_routes_to_main();
    fails += test_boot_texts_two_sentences();
    fails += test_frames();
    fails += test_frames_queue();
    fails += test_frames_hring();
    fails += test_rumble();
    fails += test_quickmenu_combo();
    fails += test_quickmenu_masks_pad();
    fails += test_mode_from_args();
    fails += test_self_path();
    fails += test_next_load_argv();
    fails += test_exit_target();
    fails += test_nextload_roundtrip();
    fails += test_nextload_note();
    fails += test_play_settle();
    fails += test_start_target();
    fails += test_relaunch_check();
    fails += test_erpt_report_body();
    fails += test_crash_reports_filtered_by_program_id();
    fails += test_erpt_meaning();
    fails += test_boot_trail();
    fails += test_lease_kinds();
    fails += test_range_residual();
    fails += test_failsafe_action();
    fails += test_reopen_sockets_action();
    fails += test_next_name();
    fails += test_tls_verdict();
    fails += test_frame_rate_max();
    fails += test_frame_rate_should_apply();
    fails += test_button_map_parse();
    fails += test_pad_remap();
    puts(fails ? "test_nx_pure: FAILED" : "test_nx_pure: all passed");
    return fails ? 1 : 0;
}
