/* nx_launcher: the game NRO's launcher mode (ruling M4a-R3): a start with no arguments, or with --launcher. The seam
 * M4b replaces: M4a's nx_stub_launcher.c (a libnx console screen) implements it, M4b's borealis launcher the same
 * function. */
#ifndef NX_LAUNCHER_H
#define NX_LAUNCHER_H
#include "nx_pure.h"
#ifdef __cplusplus
extern "C" {
#endif

/* On the main thread (it pumps appletMainLoop, M2-R25), after nx_startup_ex. Shows the launcher until the player
 * chooses: NX_NEXT_PLAY (Play: nx_main asks for it, and the exit restarts the NRO with --play) or NX_NEXT_NONE (Exit,
 * or the system asked the program to exit: back to hbmenu). */
nx_next nx_launcher_run(void);

/* #118 Quick Launch: 1 when this start came from hbmenu (no argument: nx_start_target == NX_NEXT_NONE), 0 for
 * --launcher (back from the game). nx_main.c sets it before nx_launcher_run. */
int nx_launcher_cold_start(void);

/* #118: one B reading for Quick Launch (the borealis launcher keeps the count; the stub build does nothing). nx_main.c calls
 * it on a start with no argument, from the top of main, so the player's hold is seen through the black screen before the
 * launcher UI exists. No new IPC session; nothing in the exit path. */
void nx_launcher_sample_b(void);

/* M4a's console screen (nx_stub_launcher.c), with nx_launcher_run's contract: the stub build's launcher, and the
 * borealis build's FF7NX_LAUNCHER_UI=stub control. */
nx_next nx_stub_launcher_run(void);

#ifdef __cplusplus
}
#endif
#endif
