/* nx_frames - per-game-mode frame-time histogram, the evidence for the 60 FPS criterion (M3-R2: p99 <= 20 ms and
 * under 1% of frames above 25 ms over a field walk, a battle and a menu). The pure part (add, line) is tested on the
 * Mac, and so is the queue that hands the lines to nx_main's pump; nx_frames_tick and nx_frames_drain are the Horizon side
 * (system tick, nx.log, OunceVK profile). */
#ifndef NX_FRAMES_H
#define NX_FRAMES_H
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define NX_FRAMES_MODES   8      /* distinct game modes tracked per window; further ones are dropped */
#define NX_FRAMES_SAMPLES 1024   /* stored frame times per mode per window (percentiles); counts stay exact beyond it */
#define NX_FRAMES_BUCKETS 6      /* edges 8.4, 16.8, 25, 33.4, 50 ms, then everything above */

typedef struct nx_frames {
    int      nmodes;
    int      mode[NX_FRAMES_MODES];
    uint32_t n[NX_FRAMES_MODES];
    uint32_t nsamples[NX_FRAMES_MODES];
    uint32_t over25[NX_FRAMES_MODES];
    uint32_t bucket[NX_FRAMES_MODES][NX_FRAMES_BUCKETS];
    uint64_t max_us[NX_FRAMES_MODES];
    uint32_t sample_us[NX_FRAMES_MODES][NX_FRAMES_SAMPLES];
    uint32_t dropped;            /* frames whose mode did not fit */
    int      last;               /* 1 + the slot of the frame added last (0: none, or its mode did not fit) */
    uint64_t last_us;            /* ... and its time */
} nx_frames;

void nx_frames_reset(nx_frames *f);
void nx_frames_add(nx_frames *f, uint64_t dt_us, int mode);
/* The frame added last took more_us longer (a load's wait for its texture uploads, which comes after the frame's tick).
 * Nothing when the window has no frame yet. */
void nx_frames_extend(nx_frames *f, uint64_t more_us);
/* The line for the i-th mode seen (0 <= i < f->nmodes):
 *   nx: frames: mode M n N p50 X.Xms p99 Y.Yms max Z.Zms >25ms K (b0/b1/b2/b3/b4/b5 buckets)
 * Returns the length, or 0 when i is out of range or the buffer is too small. */
int nx_frames_line(const nx_frames *f, int i, char *buf, size_t n);

/* The frame clock, pure so the window boundary is testable: nx_frames_clock_step returns the frame time since the last
 * step. At a window's end the caller restarts the window with nx_frames_clock_rebase(c, t). Until the final review's
 * I1 the window's lines were written and fsynced on the game thread, so t was a fresh tick taken after that stall and
 * the stall was left out of the next frame (ruling M3-R15). The game thread now only formats the lines (the pump
 * writes them, see the queue below), so t is the window frame's own tick: the formatting, well under a millisecond, is
 * counted in the next frame like any other work the player waits for, and reported on the window's own text. */
typedef struct nx_frames_clock { uint64_t last, win_start; } nx_frames_clock;
uint64_t nx_frames_clock_step(nx_frames_clock *c, uint64_t now, uint64_t freq);
int nx_frames_window_due(const nx_frames_clock *c, uint64_t now, uint64_t freq, unsigned seconds);
void nx_frames_clock_rebase(nx_frames_clock *c, uint64_t t);
/* After the last step's frame the game waited `ticks` for that load's texture uploads. The wait goes to that frame, and the
 * next one begins after it. If the frame is not in f any more, because its tick ended the window and its line is out (or its
 * mode did not fit), the clock stays: the wait is then a part of the next frame, in the next window. Never lost. */
void nx_frames_wait(nx_frames *f, nx_frames_clock *c, uint64_t ticks, uint64_t freq);
/* All modes' lines in one buffer, newline-separated, no newline at the end. Returns the length. */
int nx_frames_window_text(const nx_frames *f, char *buf, size_t n);

/* The frame log's hand-off from the game thread to nx_main's pump (final review I1): the game thread formats a window's
 * lines into a free slot and commits it; the pump, every 100 ms, writes the oldest committed slot's lines to nx.log
 * (all of them under one lock, then one fsync: nx_log_lines) and frees it. One producer (the game thread) and one consumer (the pump), so two
 * counters and no lock; the slots are static, nothing is allocated. A full queue (the pump stalled for 4 windows, 20 s)
 * loses the new window, counted and said in the next slot that is queued. */
#define NX_FRAMES_QSLOTS 4
#define NX_FRAMES_QTEXT  8192    /* 8 modes' lines (~150 bytes each), the OunceVK line, the start lines; FF7_PERF's
                                  * three lines per mode (1 KB or so with everything on, and a mode twice with FF7_SCENE_FORMAT=alt) and
                                  * its sys line */
typedef struct nx_frames_queue {
    _Atomic uint32_t head;       /* slots committed (the game thread writes it) */
    _Atomic uint32_t tail;       /* slots written out (the pump writes it) */
    uint32_t lost;               /* windows not queued because the queue was full (game thread only) */
    char text[NX_FRAMES_QSLOTS][NX_FRAMES_QTEXT];
} nx_frames_queue;
/* Game thread: the free slot to fill (NX_FRAMES_QTEXT bytes; append to the string already there), or NULL when the
 * queue is full (counted in lost; the caller drops the window). A slot is empty, except the first one after a loss,
 * which starts with the line "nx: frames: N window(s) not logged: the pump was behind". */
char *nx_frames_queue_begin(nx_frames_queue *q);
void nx_frames_queue_commit(nx_frames_queue *q);
/* Game thread: the slots free now (the pump may free more meanwhile). */
uint32_t nx_frames_queue_free(nx_frames_queue *q);
/* Pump: the oldest committed slot's text, or NULL when there is none; nx_frames_queue_pop frees it. */
const char *nx_frames_queue_front(nx_frames_queue *q);
void nx_frames_queue_pop(nx_frames_queue *q);

/* FF7_PERF's hitch lines (S1c perf2, fix round 1): a byte ring of their own, not the window queue, so a loading cluster
 * (many hitches in a row) loses none and adds no SD write of its own. The game thread puts each tick's decided hitches
 * in whole (all or nothing: what does not fit waits in ff7_perf.c, which counts what it has to drop and says so); the
 * pump writes them only just before a window's lines (whose one fsync covers them), when the ring is half full
 * (written, not synced: the next window syncs), and at the end (nx_frames_drain_all). One producer (the game thread),
 * one consumer (the pump), as the queue; nothing is allocated. */
#define NX_FRAMES_HRING (64 * 1024)   /* a power of two; about 40 hitches */
typedef struct nx_frames_hring {
    _Atomic uint32_t head;       /* bytes put (the game thread writes it) */
    _Atomic uint32_t tail;       /* bytes written out (the pump writes it) */
    char text[NX_FRAMES_HRING];
} nx_frames_hring;
/* Game thread: the bytes free now (the pump may free more meanwhile); put: n bytes in whole, 1, or nothing, 0. */
uint32_t nx_frames_hring_free(nx_frames_hring *r);
int nx_frames_hring_put(nx_frames_hring *r, const char *text, size_t n);
/* Pump: the bytes waiting, as up to two pieces (a then b: the ring wraps; b's length 0 when it does not); returns the
 * total, which nx_frames_hring_pop then frees. */
uint32_t nx_frames_hring_peek(nx_frames_hring *r, const char **a, uint32_t *na, const char **b, uint32_t *nb);
void nx_frames_hring_pop(nx_frames_hring *r, uint32_t n);

/* Once per frame on the game thread (ff7_platform_frame_window). At the first call: reads FF7_FRAME_LOG (env.txt; "0"
 * turns all of this off) and queues the choice. After the first window: queues the display read-backs, then every 5 s
 * one line per mode and the OunceVK present/acquire/submit stats, and resets. mode: the game's driver mode, -1 when
 * unknown. Nothing is written here: nx_frames_drain does that. */
void nx_frames_tick(int mode);
/* nx_main's pump (every 100 ms): writes the queued windows' lines to nx.log, each slot after the hitch lines waiting
 * (FF7_PERF); the hitch lines alone only once their ring is half full. Returns 1 when a window was written: the pump then
 * syncs the logs at once (nx_log_sync_due). */
int nx_frames_drain(void);
/* Any thread: 1 once the first frame was drawn. */
int nx_frames_drawing(void);
/* At the end (after the game thread ends, and before an exit handed over by another thread): all of it, the hitch lines
 * too, synced. */
void nx_frames_drain_all(void);
/* The one-shot test crash (S1c, Q-S1c-1; nx_main, before the game thread starts): s seconds after the first drawn
 * frame, the game thread logs "nx: test crash: now" and faults on purpose (a data abort: the exception handler, then
 * the system's crash report; the run marker stays, as after a real crash). */
void nx_frames_test_crash_arm(unsigned s);

/* FF7_PERF_APM_ALT is armed, FF7_GL_NOFINISH is set or FF7_BATTLE_CLOCK is on (nx_perf_sys.c's setups, before the
 * game thread starts): nx_frames_tick counts battles and lets the battle clock decide from then on (nx_perf_sys_mode,
 * with the drawn frame's tick); without any of them the tick makes no call for them. */
void nx_frames_apm_armed(void);

/* The game thread, right after bgfx::frame (nx_platform.c's ff7_platform_window: FFNx's Renderer::ff7rFrame calls it
 * after every bgfx::frame, for its surface-size check): the first call after a drawn frame's tick stamps the end of
 * that frame's bgfx::frame, which the next tick hands to the battle clock (nx_perf_sys_mode). Other calls are ignored. */
void nx_frames_bgfx_done(void);
/* The game thread, after a drawn frame's bgfx::frame: it then waited `ticks` for the load's texture uploads
 * (FF7_GL_LOAD_DRAIN, ff7_platform_frame_waited). See nx_frames_wait for the frame they are counted to. */
void nx_frames_waited(uint64_t ticks);

/* nx_main's pump (every 100 ms while the game runs): the work the game thread asks of the main thread. The clocks line
 * ("nx: clocks cpu C MHz gpu G MHz emc E MHz (clkrst rc 0x..)"), asked for at the first window, is read and logged here
 * (S1c: it used to be read on the game thread, an IPC burst inside a frame). exiting: a teardown or an exit has begun:
 * nothing is read. */
void nx_frames_pump(int exiting);
/* The CPU, GPU and EMC clocks in MHz (0 where a read failed), and through which service; every session opened and closed
 * inside. Returns the first failure's rc (0 ok). The pump's thread only (nx_frames_pump, nx_perf_sys.c). */
uint32_t nx_frames_read_clocks(unsigned mhz[3], const char **via);

#ifdef __cplusplus
}
#endif
#endif
