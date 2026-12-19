/* nx_stub_launcher.c - M4a's launcher (nx_launcher.h, ruling M4a-R3): a libnx console screen with "A Play" and
 * "+ Exit" until M4b's launcher replaces it. Play is refused while a game file is missing (nx_first_missing), so a
 * missing file cannot loop the game's fatal and the launcher into each other. Every choice is logged. */
#include "nx_launcher.h"
#include "nx_files.h"
#include "nx_log.h"
#include <stdio.h>

#include <switch.h>

#ifndef FF7NX_VERSION
#define FF7NX_VERSION "unknown"   /* the --core build gives none (src/nx/CMakeLists.txt sets it for the game NRO) */
#endif

nx_next nx_stub_launcher_run(void)
{
    const char *missing = nx_first_missing(NX_GAME_DIR);
    consoleInit(NULL);
    printf("FF7 Recomp NX  %s\n\nLauncher placeholder: the full launcher comes in a later build.\n\n  A  Play\n"
           "  +  Exit to the homebrew menu\n", FF7NX_VERSION);
    if (missing) printf("\nMissing game file: %s/%s. Run the builder again.\n", NX_GAME_DIR, missing);
    consoleUpdate(NULL);
    nx_logf("nx: launcher: the stub launcher (version %s)%s%s", FF7NX_VERSION, missing ? ": missing game file " : "",
            missing ? missing : "");
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    /* as nx_launch.c's console message: a button still held from the hbmenu launch would count as pressed on the
     * first update, so that one is taken before the loop */
    padUpdate(&pad);
    nx_next next = NX_NEXT_NONE;
    int chosen = 0;
    while (!chosen && appletMainLoop()) {
        padUpdate(&pad);
        const u64 down = padGetButtonsDown(&pad);
        if (down & HidNpadButton_A) {
            if (missing) {
                nx_logf("nx: launcher: Play refused: %s missing", missing);
            } else {
                nx_logf("nx: launcher: Play");
                next = NX_NEXT_PLAY;
                chosen = 1;
            }
        } else if (down & HidNpadButton_Plus) {
            nx_logf("nx: launcher: Exit");
            chosen = 1;
        }
        consoleUpdate(NULL);
    }
    if (!chosen) nx_logf("nx: launcher: the system asked the program to exit");
    consoleExit(NULL);
    return next;
}

/* The stub build's launcher. The borealis build compiles this file too (FF7NX_LAUNCHER_BRLS): its
 * FF7NX_LAUNCHER_UI=stub control runs nx_stub_launcher_run instead of borealis (M4b fix round 4). */
#ifndef FF7NX_LAUNCHER_BRLS
nx_next nx_launcher_run(void) { return nx_stub_launcher_run(); }
void nx_launcher_sample_b(void) {}
#endif
