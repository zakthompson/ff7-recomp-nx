/* ff7_field_native.h - a field's background tiles in native code (FF7_FIELD_NATIVE, S1c Task 34), and that knob, which the
 * engine's matrix functions use too (Task 35): ff7_field_native_on() is its answer for the frame. */
#ifndef FF7_FIELD_NATIVE_H
#define FF7_FIELD_NATIVE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* After the mods' hext and FFNx's attach, before the game starts: reads the knob (one log line) and hooks the call of the
 * tile function (0x640F22, at 0x63A6D4), for the native code and for FF7_PERF's count. The matrix functions go in here too. */
void ff7_field_native_install(void);

/* Once a game frame, on the game thread, in every mode, outside of the tile function: FF7_FIELD_NATIVE=alt's turn, and the matrix
 * functions looked at and put in or taken out (ff7_matrix_native_arm). */
void ff7_field_native_frame(void);
/* 1: this frame runs the native code (the knob at 1, or its turn). */
int ff7_field_native_on(void);
/* What this frame's answer came to (nx_perf.h): NX_PERF_NATIVE_OFF; or, with the native code asked for, _ON, _PART or _NONE by the
 * functions that a mod's patch, a hook or a full table kept lifted. */
int ff7_field_native_state(void);
/* FF7_FIELD_NATIVE=alt: which code runs, for the screen (what state() says, not only whose turn it is); else NULL. */
const char *ff7_field_native_label(void);

/* FFNx's layer functions (patches/ffnx/nx-0034): the tiles of one layer, put into the page lists as the game's 0x6464BA does it.
 *   begin   1: use tile() for this layer; 0: call the game's function, as without this file. add_page_tile: its address there
 *   tile    0x6464BA's arguments. 0: not this one (a page or a place outside of the lists): call the game's function for it
 *   end     after a begin that said 1: what the last call would leave in the machine and below its stack */
typedef struct ff7_tile_run {
    uint32_t arg[7];                 /* the last tile's arguments, as the game's function gets them */
    uint32_t place;                  /* its place in its page's list */
    int last_native;                 /* the last tile was put by tile() */
} ff7_tile_run;
int ff7_field_tiles_begin(ff7_tile_run *r, uint32_t add_page_tile);
int ff7_field_tile(ff7_tile_run *r, float x, float y, float z, float u, float v, uint32_t palette, uint32_t page);
void ff7_field_tiles_end(ff7_tile_run *r);

/* For the test: a game frame of so many ms for "alt"; and what the hook does before and after the tile function runs (arm
 * returns the functions now native). */
void ff7_field_native_turn(uint32_t ms);
enum { FF7_FN_VERTS = 1, FF7_FN_TILE = 2 };
unsigned ff7_field_native_arm(void);
void ff7_field_native_disarm(void);

#ifdef __cplusplus
}
#endif
#endif
