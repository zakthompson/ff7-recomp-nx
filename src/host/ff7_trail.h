/* ff7_trail.h - FF7_TRAIL, a flight recorder for crashes reported without a pc.
 *
 * A Switch 2 data abort (erpt 2168-0002) carries no pc, and the fault never reaches a handler in the process, so the
 * thread that faulted and what it was doing are lost. With FF7_TRAIL set, every thread that passes a probe gets a
 * slot: the stack of scopes it is in (what, an argument, since when), its last events, a short note (a file name)
 * and an event count. A writer thread (ff7_crash.c) rewrites logs/trail.txt with every slot a few times a second;
 * after a crash, the next start keeps the last one as trail.crash.txt (or trail.closed.txt, as ff7.log: nx_startup.c).
 *
 * Probes: bgfx's profiler scopes (BGFX_CONFIG_PROFILER, through FFNx's bgfx callback: the render thread's Vulkan calls
 * and the API side), the audio feeder, FFNx's multimedia timer threads, the mod archive reads, FFNx's texture-file
 * loads, the game thread (named "game"; its lifted function and import are in the header line).
 *
 * Cost: off, one load and a branch per probe. On, a thread-local lookup, a clock read and a few relaxed stores; the
 * slot memory is static (no allocation in a probe). `what` must be a string that outlives the process (a literal):
 * only its pointer is stored. Notes are copied (63 bytes).
 */
#ifndef FF7_TRAIL_H
#define FF7_TRAIL_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

extern int g_ff7_trail_on;   /* set once, before the game's threads start (ff7_trail_init) */

/* Debug mode: FF7_DEBUG=1 in env.txt (the launcher's Settings > Troubleshooting > Debug mode writes it). It turns the
 * crash diagnostics on: the watchdog (FF7_WATCHDOG, 1 s) and the trail (FF7_TRAIL, 200 ms). Either switch set on its
 * own, 0 included, decides for itself. 1 when on. */
int ff7_debug_mode(void);

/* Reads FF7_TRAIL: unset, on (200 ms) in debug mode, else off; 0, off; 1, on with a write every 200 ms; N >= 20, every
 * N ms. Returns the period (0: off). Called at the game's boot, on the game thread, before the renderer starts. cur_func and cur_import are the
 * runtime's g_cur_func and g_cur_import (the game thread's last lifted function and import), shown in the header;
 * either may be NULL. */
int ff7_trail_init(const volatile uint32_t *cur_func, const char *const volatile *cur_import);
/* Tests: on or off without the environment (no writer), with the same two pointers. */
void ff7_trail_enable(int on, const volatile uint32_t *cur_func, const char *const volatile *cur_import);

void ff7_trail_name(const char *name);                    /* the calling thread's name (a literal) */
void ff7_trail_begin_(const char *what, uint32_t arg);    /* enter a scope */
void ff7_trail_end_(void);                                /* leave the innermost scope */
void ff7_trail_mark_(const char *what, uint32_t arg);     /* a point event */
void ff7_trail_note_(const char *text);                   /* a note (its last 63 bytes copied), shown with the slot */

#define ff7_trail_begin(w, a) do { if (g_ff7_trail_on) ff7_trail_begin_((w), (a)); } while (0)
#define ff7_trail_end()       do { if (g_ff7_trail_on) ff7_trail_end_(); } while (0)
#define ff7_trail_mark(w, a)  do { if (g_ff7_trail_on) ff7_trail_mark_((w), (a)); } while (0)
#define ff7_trail_note(t)     do { if (g_ff7_trail_on) ff7_trail_note_(t); } while (0)

/* Every slot as text into buf (NUL-terminated, cut to n): a header line, then one line per slot that has been used,
 * live ones first. Returns the length. Reads other threads' slots without locks: a line may mix two moments. */
size_t ff7_trail_format(char *buf, size_t n);

/* The writer's step: ff7_trail_format, then the file rewritten in place (path: ff7_trail_path). 0, or -1 when the
 * file cannot be written. */
int ff7_trail_write(void);
/* The writer's end, at the teardown: the file is closed and removed, so a trail.txt the next start finds is always a
 * run's that did not reach its teardown (nx_startup.c keeps it as trail.crash.txt or trail.closed.txt). */
void ff7_trail_finish(void);
/* sdmc:/ff7-recomp-nx/logs/trail.txt on the Switch; elsewhere FF7_TRAIL_PATH, else trail.txt in the working folder. */
const char *ff7_trail_path(void);

#ifdef __cplusplus
}
/* A scope for C++ code: begin now, end when it goes out of scope. */
struct Ff7TrailScope {
    bool on;
    Ff7TrailScope(const char *what, uint32_t arg = 0) : on(g_ff7_trail_on != 0) { if (on) ff7_trail_begin_(what, arg); }
    ~Ff7TrailScope() { if (on) ff7_trail_end_(); }
    Ff7TrailScope(const Ff7TrailScope &) = delete;
    Ff7TrailScope &operator=(const Ff7TrailScope &) = delete;
};
#endif
#endif
