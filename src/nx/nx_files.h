/* nx files: the game files every launch checks before the game starts (tools/nx/stage_sd.py stages them). Pure: plain
 * POSIX directory calls, no libounce headers (tools/test_nx_pure.sh builds it on the Mac). */
#ifndef NX_FILES_H
#define NX_FILES_H
#ifdef __cplusplus
extern "C" {
#endif

/* The first of the files the game needs that game_dir lacks, as a path relative to game_dir, or NULL when all are
 * there. Checked in order: ff7_en.exe, data/lang-en/kernel/KERNEL.BIN, data/menu, data/sound/audio.dat,
 * shaders/FFNx.flat.vk.vert (shaders/FFNx.flat.gles.vert on Switch 1: its card holds the OpenGL ES set), FFNx.toml. Each name matches in any case (the Steam release ships kernel.bin). */
const char *nx_first_missing(const char *game_dir);

#ifdef __cplusplus
}
#endif
#endif
