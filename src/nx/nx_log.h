/* nx logging: sdmc:/ff7-recomp-nx/logs/. stdout/stderr go to ff7.log (the previous run's is kept as ff7.prev.log);
 * platform lines go to nx.log, flushed and fsynced per line; the marker file `running` exists while the program runs. */
#ifndef NX_LOG_H
#define NX_LOG_H
#ifdef __cplusplus
extern "C" {
#endif

#define NX_DIR       "sdmc:/ff7-recomp-nx"
#define NX_LOG_DIR   NX_DIR "/logs"
#define NX_GAME_DIR  NX_DIR "/game"
#define NX_ENV_PATH  NX_DIR "/config/env.txt"

/* Creates the directories, rotates ff7.log, redirects stdout/stderr, opens nx.log and writes the marker.
 * Returns 1 when the marker was already there (the previous run did not exit cleanly), else 0.
 * Registers an atexit handler that closes the logs and removes the marker. */
int nx_log_init(void);

/* One line to nx.log (a newline is added if missing), flushed and fsynced; before init or after shutdown a no-op. */
void nx_logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* fflush + fsync of ff7.log (the game's own output); cheap enough to call every second. */
void nx_log_sync_game(void);

#ifdef __cplusplus
}
#endif
#endif
