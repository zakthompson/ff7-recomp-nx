/* ff7_world_native.h - the world map's terrain transform in native code (FF7_WORLD_NATIVE); see ff7_world_native.c. */
#ifndef FF7_WORLD_NATIVE_H
#define FF7_WORLD_NATIVE_H
#ifdef __cplusplus
extern "C" {
#endif

/* Reads FF7_WORLD_NATIVE, says so in one line and hooks the game's call of its terrain function (0x751EFC, at
 * 0x750998). Once, at boot, after the mods' hext files and FFNx's hooks are in (ff7_boot.c). */
void ff7_world_native_install(void);

/* FF7_WORLD_NATIVE's text: unset, empty or "1": on; "0": off; anything else: on, *bad set. */
int ff7_world_native_knob(const char *text, int *bad);

/* What is replaced while the terrain function runs (ff7_world_native_arm's answer). */
enum {
    FF7_WN_TRANSFORM = 1,    /* 0x75F0AD: a block's 122 vertices into camera space, and their bend */
    FF7_WN_PROJECT   = 2,    /* 0x75F263: the bent vertices onto the screen, and which are on it */
    FF7_WN_CULL      = 4,    /* 0x75F68C: the triangles off the screen or facing away; the others run lifted */
    FF7_WN_LIGHT     = 8,    /* 0x68DAE1: one vertex's light (0x66CFE8 inlined) */
    FF7_WN_NOEMIT    = 16,   /* FFNx draws the ground itself: triangles are not built, nothing would draw them */
};
/* Compares the code in guest memory with what the native functions replace and installs those that match, until
 * disarm. The terrain hook's two halves; the test (tests/headless/test_world_native.c) calls them itself. */
unsigned ff7_world_native_arm(void);
void ff7_world_native_disarm(void);

#ifdef __cplusplus
}
#endif
#endif
