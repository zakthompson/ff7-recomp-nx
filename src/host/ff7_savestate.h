/* ff7_savestate.h - save states (src/host/ff7_savestate.c). */
#ifndef FF7_SAVESTATE_H
#define FF7_SAVESTATE_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Called first thing every frame (FFNx's core loop): the only place a state is taken or
 * applied. Also polls the save/load buttons. */
void ff7_savestate_frame(void);

/* Ask for a save (load = 0) or a load into/from a slot ("quick", "slot1", ...). */
void ff7_savestate_request(int load, const char *slot);
/* ... and only what went wrong is noted on the screen (a hotkey with "Hotkey notes" off); the log has it all. */
void ff7_savestate_request_quiet(int load, const char *slot);
/* How many states ff7_savestate_frame has applied since the start (game thread): the quick menu's pause
 * (src/ffnx_port/quickmenu.cpp) lets one frame run after a load made while it holds the game. */
unsigned ff7_savestate_loads_applied(void);

/* The numbered slots, for menus (M3 Task 11's quick menu). A slot is 1..FF7_SS_SLOTS, the NN of
 * savestates/slotNN.ff7s. slot_info: 0 (exists 0 for an empty slot), -1 for a number out of
 * range. label: the state's place in the game, or "from an older version"; mtime: the file's. */
#define FF7_SS_SLOTS 10
typedef struct { int exists; int64_t mtime; char label[32]; } ff7_slot_info;
int ff7_savestate_slot_info(int slot, ff7_slot_info *out);
int ff7_savestate_current_slot(void);         /* the slot "current" and the buttons use (savestates/current.txt) */
void ff7_savestate_set_slot(int slot);        /* makes it current (and writes current.txt); out of range: logged, ignored */
/* The file a slot name ("3", "slot3", "current", a test's "name") is kept in, in the folder
 * save states use (FF7_SAVESTATE_DIR, else savestates/ beside game/). 0. */
int ff7_savestate_path(const char *slot, char *out, size_t n);
/* A file (or the working directory) a state asks to open again: 1 if `path` lies under the game
 * folder (the process's working directory) or the save-state folder both as written and as the
 * game's path mapping (hle_host_path, without the mod overlay) turns it into a host path. Any
 * "..", any ':' but a guest drive letter or a host device prefix ("sdmc:/"), and a path the
 * mapping refuses are refused; 0 with *why set then (M3-R25). A read-only `mode` ("rb", "r") may
 * also name a file under the mods folder beside game/ (the HLE records the path after mod
 * redirection, M3-R26); NULL or any other mode is writable: game folder and save-state folder only. */
int ff7_savestate_file_allowed(const char *path, const char *mode, const char **why);
/* 1 if [va, va+size) lies inside guest memory (base memory: the 2 GB window). */
int ff7_savestate_guest_range_ok(uint32_t va, uint64_t size);

/* The platform's game thread records its entry frame (__builtin_frame_address(0)) before the
 * game starts: the host stack depth a state must match is measured from it, so it is the same
 * launch to launch (src/nx/nx_main.c game_thread, src/host/ff7_headless_main.c main). */
void ff7_savestate_set_stack_top(const void *frame);
/* At the exit (ff7_teardown): a save still being written gets a few seconds to finish, then
 * its thread is joined; never waits longer. */
void ff7_savestate_shutdown(void);
/* The build a state must come from: FF7NX_VERSION and a hash of the running code (M3-R7);
 * Android: the compile time, as before (states from other builds load there with a note). */
const char *ff7_savestate_build_id(void);
/* The running executable's code (Horizon: the NRO's, from __start__; macOS: this image's
 * __TEXT,__text): 1 and the range, or 0 where it is not known (Android, Linux). */
int ff7_savestate_image_text(const void **lo, size_t *n);

/* State the rest of the program keeps outside guest memory (the FFNx port's graphics and
 * audio): `save` appends bytes with `put`, `restore` gets them back, `after_load` runs once
 * guest memory and everything else is restored. */
typedef int (*ff7_ss_writer)(void *buf, const void *data, size_t n);
typedef struct {
    const char *name;
    void *ctx;
    int (*save)(void *ctx, ff7_ss_writer put, void *buf);
    void (*before_load)(void *ctx);   /* the state is about to replace the running game */
    void (*restore)(void *ctx, const void *data, size_t n);
    void (*after_load)(void *ctx);
    /* Optional, at the load's validation, before anything is touched (M3-R19): 0 when this run
     * can apply the hook's data, else -1 and *why (the whole state is refused). No side effects. */
    int (*check)(void *ctx, const void *data, size_t n, const char **why);
} ff7_savestate_hook;
void ff7_savestate_register(const ff7_savestate_hook *h);

/* Tests (src/ffnx_port/test_m3.cpp): read `slot`, let `edit` rewrite hook records' data (it returns
 * 1 and a malloc'd copy in *out when it changed one, else 0), and run the load's validation on the
 * result, with the stack checks skipped (a test is not at the safe point) and every new guest
 * commit counted in *commits. Loads nothing. 0 accepted, -1 refused (*why), -2 no file or the edit
 * found nothing to change. */
typedef int (*ff7_ss_test_edit)(const char *hook, const uint8_t *in, size_t n, uint8_t **out, size_t *out_n);
int ff7_savestate_test_validate(const char *slot, ff7_ss_test_edit edit, unsigned *commits, const char **why);

/* FF7_SAVESTATE_TEST=1 (headless runners): at the point the run stops, save slot 99 when it is
 * absent, else load it and verify its checksum (exit 96 on failure). No-op otherwise. */
void ff7_savestate_test_point(const char *where);

/* Supplied by the FFNx port (weak defaults otherwise). */
int ff7_ss_driver_mode(void);                 /* the game's current mode, for compatibility */
int ff7_ss_can_save(const char **why);        /* 0 + reason when the game cannot be saved now */
int ff7_ss_can_load(int saved_mode, const char **why);   /* 0 + reason when a state saved in that mode cannot be loaded now */
void ff7_ss_notify(const char *msg);          /* an on-screen note */
void ff7_ss_config(char *out, unsigned n);    /* the settings a state needs to match */
void ff7_ss_location(char *out, unsigned n, uint32_t *play_seconds);   /* where in the game, play time */

#ifdef __cplusplus
}
#endif
#endif
