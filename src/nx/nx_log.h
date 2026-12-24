/* nx logging: sdmc:/ff7-recomp-nx/logs/. stdout/stderr go to ff7.log (the previous run's is kept as ff7.prev.log, a
 * crashed game run's as ff7.crash.log, one closed from outside as ff7.closed.log: nx_startup.c);
 * platform lines go to nx.log; the marker file `running` exists while the program runs.
 *
 * The card is synced (fsync) only for a file with something new in it, and never under nx.log's lock. Outside play (boot,
 * teardown, fatal lines, the crash path, the launcher) every line of nx.log is synced as it is written, and the pump syncs
 * ff7.log and FFNx.log every second. In play (nx_log_play), on Switch 1, a line of nx.log is only written, FFNx's lines wait in
 * memory, and all three files are synced by the pump every NX_LOG_PLAY_S seconds: a power cut or a hard freeze can lose that much of
 * them. A crash cannot: the exception handler writes them. Switch 2 never reaches that handler, so there play changes nothing. */
#ifndef NX_LOG_H
#define NX_LOG_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>

#define NX_DIR       "sdmc:/ff7-recomp-nx"
#define NX_LOG_DIR   NX_DIR "/logs"
#define NX_GAME_DIR  NX_DIR "/game"
#define NX_ENV_PATH  NX_DIR "/config/env.txt"
#define NX_TEST_CRASH_PATH NX_DIR "/config/test_crash_once.txt"   /* S1c: the one-shot test crash (nx_main.c) */

/* Creates the directories, opens nx.log and writes the marker "running <boot time>". Does NOT touch stdout/stderr
 * (see nx_log_redirect_stdio). Returns 1 when the marker was already there (the previous run did not exit cleanly).
 * Registers nx_log_close as an atexit handler. */
int nx_log_init(void);

/* Rotates ff7.log to ff7.prev.log and sends stdout and stderr (one file, dup2) to ff7.log, both fully buffered (64 KB
 * each): nothing printed reaches the file until nx_log_sync_game, nx_log_close or a full buffer. Called after the
 * launch check, so a refusal in applet mode can still print to the console. Logs whether it worked. */
void nx_log_redirect_stdio(void);
int nx_log_stdio_redirected(void);

/* The previous (unclean) run's boot time from the marker, user system clock seconds; 0 if unknown. */
int64_t nx_log_prev_boot_time(void);

/* 1 when the `running` marker was already there at this start (nx_log_init's return value, kept): the previous run did
 * not exit cleanly. Quick Launch skips such a start. */
int nx_log_prev_unclean(void);

/* 1 when the previous (unclean) run had sent its output to ff7.log (the marker's "ff7.log" line, written by
 * nx_log_redirect_stdio): ff7.log is then that run's own. 0 for the launcher, or a run that ended before the redirect. */
int nx_log_prev_wrote_ff7log(void);

/* 1 when that run ended in the exception handler or in an abort on the main thread (the line at nx.log's end,
 * nx_log_tail_exception): on Switch 1 a crash leaves no error report. */
int nx_log_prev_exception(void);

/* fflush+fsync and close the logs, remove the marker. Idempotent; runs at exit, and before svcExitProcess. A sync of nx.log
 * in progress is waited for (500 ms at most: then the file is left open). */
void nx_log_close(void);

/* One line to nx.log (a newline is added if missing), written, and synced outside play; before init or after shutdown a
 * no-op. */
void nx_logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Lines already formatted (newline-separated), in up to two pieces (a, then b: a ring's wrap; b may be NULL), written
 * under one lock so no other thread's line lands among them; a newline is added at the end if missing. sync: as one line
 * of nx_logf; 0: left to the FILE (the next line, sync or nx_log_close writes them). Before init or after shutdown a
 * no-op. */
void nx_log_lines(const char *a, size_t na, const char *b, size_t nb, int sync);

/* fflush of ff7.log (the game's own output: stderr's buffer, then stdout's) and FFNx.log (when FFNx is linked), and an fsync
 * of each that has something new; the teardown, the exit hand-off, abort and nx_fatal call it. */
void nx_log_sync_game(void);
/* nx_log_sync_game, and the same for nx.log: nx_main's pump, when nx_log_sync_due says so. */
void nx_log_sync_all(void);

/* Switch 2 with the trail on (Debug mode, FF7_TRAIL): ff7.log's two buffers written to the file every 200 ms, not synced, so
 * that ff7.crash.log ends close to the crash: no handler writes them there. nx_main's pump, each round (now, freq: ticks). On
 * the main thread, as the sync: no other thread than today's holds a stream's lock during a write, so neither the way out
 * nor another thread's crash waits for one. Nothing on Switch 1: its exception handler writes what waits. */
void nx_log_flush_debug(uint64_t now, uint64_t freq);

/* In play (1: nx_main's pump, at the first drawn frame; nothing on Switch 2) or not (0: every way out, first thing; for good). Flags only: no card, no
 * lock, any thread, the exception handler included. What play left unsynced goes with the next line or sync. */
void nx_log_play(int on);
/* 1 in play. Never on Switch 2. */
int nx_log_in_play(void);

#define NX_LOG_PLAY_S 5
#define NX_LOG_KEEP (4u << 20)   /* bytes: at a start, a longer nx.log becomes nx.prev.log */
/* The pump's clock (ticks): a sync is due every second, in play every NX_LOG_PLAY_S seconds, and at once when a window of the
 * frame log was written, so that a window's lines never wait. The teardown ends play on the game thread: from then on it is every
 * second again. */
int nx_log_sync_due(uint64_t now, uint64_t last, uint64_t freq, int window);

/* The exception handler's flush of ff7.log and FFNx.log: each of stderr, stdout and FFNx's stream is written only if no
 * other thread is inside it (ftrylockfile), so a dying thread never waits on another; then fsync of the fds kept at the
 * redirect and at play's start (no FILE lock). */
void nx_log_flush_stdio_nowait(void);

#ifdef __cplusplus
}
#endif
#endif
