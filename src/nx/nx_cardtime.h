/* nx_cardtime - FF7_PERF=1: how long the calls to the card take, on every thread (S1c Task 27). newlib finds the card's functions in its
 * device table; while this runs, the table's "sdmc" entry is a copy of libnx's whose open, read, write, close, stat and fsync are timed
 * (two reads of the counter a call, no lock). The probes of ff7_perf.h see the game thread only; this sees the mixer's, the main
 * thread's and the libraries' calls too. Per window of the frame log and thread: how many, and the longest with its file.
 * Mod files read from their archives in place (iro:/, src/mods/iro_device.hpp) ask the card without newlib's table: they come last, all
 * threads together, with their opens (none asks the card), requests, bytes and time. */
#ifndef NX_CARDTIME_H
#define NX_CARDTIME_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/* nx_main, before the game thread starts. One line when the card's entry is not there: nothing is timed then. */
void nx_cardtime_start(void);
/* libnx's own entry again: any thread, any time; a timed call in progress ends as it began. Nothing when it is not running. */
void nx_cardtime_stop(void);
/* The main thread: what the window that ends now had, as one line without its newline ("" and 0: nothing), and a new window begins. */
int nx_cardtime_text(char *buf, size_t n);

#ifdef __cplusplus
}
#endif
#endif
