/* ff7_probe_skip.h - FFNx's probes into folders that are not there, answered "missing" without the card (S1c Task 0).
 *
 * FFNx looks for loose replacement files before it reads the game's own: for every LGP file it tries
 * <direct_mode_path>/<lgp>/<f>, <lgp>.lgp/<f>, <lgp>_us.lgp/<f> and <lgp>/<current dir>/<f>; for every texture
 * <mod_path>/<kind>/<name>_NN.<ext> for several extensions; <hext_patching_path> at every applog line; its sfx, voice
 * and ambient folders for every sound. On a card without those folders each probe is a failed open of about 0.5 ms
 * (Q-S1c-2: 98% of the fopens in a loading stop, about 13.5k a session).
 *
 * After FFNx has read FFNx.toml and the mods are loaded (ff7_mods_load), ff7_probe_skip_init checks each folder FFNx
 * probes (a "family") once. A family is skipped when the card has no such folder AND no active mod can supply a file
 * under it (ff7_mods_has_prefix: mods apply at path mapping, so a mod's direct/<lgp>/x needs no folder on the card).
 * Inside a family that is there, each first-level folder (direct/<lgp>, mods/Textures/<kind>, ...) is decided the same
 * way at its first probe. A file directly in a family's folder is never skipped. One log line per skipped family:
 *   [paths] probe skipped: <family> (<dir> not present)
 * A write under a family (FFNx's fopen for writing, mkdir, a rename to it) turns its skipping off for the rest of the
 * run. ffnx_fopen/ffnx_stat/ffnx_access (src/ffnx_port/win32_compat.cpp) ask ff7_probe_skip before mapping the path.
 *
 * FF7_PROBE_SKIP: 1 (default) as above; 0 = every probe goes to the card, as before. Read once, logged once.
 */
#ifndef FF7_PROBE_SKIP_H
#define FF7_PROBE_SKIP_H
#ifdef __cplusplus
extern "C" {
#endif

/* A folder FFNx probes: the FFNx.toml key it comes from (the family's name in the log) and its value. */
struct ff7_probe_root { const char *key, *path; };

/* The knob: 1 or 0 (FF7_PROBE_SKIP, read at the first call; anything but "0" or "1" is 1, said once). */
int ff7_probe_skip_knob(void);

/* Decide the families. Paths relative to the game root ('/' or '\\', any case); empty, absolute or ".." ones are left
 * alone (always probed). Call once, after ff7_mods_load and FFNx's config; before it nothing is skipped. */
void ff7_probe_skip_init(const struct ff7_probe_root *roots, int n);

/* 1: `path` (as FFNx passed it: under its base directory, or relative to the game root) is in a skipped family, so it
 * does not exist: answer "missing" without opening it. 0: probe it as before. Any thread. */
int ff7_probe_skip(const char *path);

/* Something is being created at `path` (a file opened for writing, a folder, a rename's target): its family is
 * probed again from now on. Any thread. */
void ff7_probe_skip_written(const char *path);

/* Tests (tests/hle/test_probe_skip.c): replace the card and mod lookups and the roots of the game and the guest's
 * working directory (NULL members keep the real ones), and forget every decision and the knob. */
struct ff7_probe_io {
    int (*dir_present)(const char *rel);          /* a folder at rel (relative to the game root, any case) */
    int (*mod_has_prefix)(const char *rel_prefix); /* ff7_mods_has_prefix */
    const char *(*guest_cwd)(void);                /* ff7_guest_cwd: "" = the game root */
    const char *game_root;                         /* getcwd() at init */
};
void ff7_probe_skip_test_reset(const struct ff7_probe_io *io);

#ifdef __cplusplus
}
#endif
#endif
