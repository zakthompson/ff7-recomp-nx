/* ff7_paths.h - paths beside the game folder (ff7_paths.c). Standalone: no win32hle.h. */
#ifndef FF7_PATHS_H
#define FF7_PATHS_H
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* <parent of the working directory (the game folder)>/<name>, never through "..": the files that sit
 * beside game/ (boosters.txt, savestates/, mods/ ...). 0, or -1 if the directory has no parent or the
 * result does not fit in n bytes (out is then ""). _from takes the directory instead of calling getcwd
 * ("sdmc:/ff7-recomp-nx/game" -> "sdmc:/ff7-recomp-nx/<name>"). */
int ff7_paths_parent(char *out, size_t n, const char *name);

/* hle_host_path (the mapping every guest open goes through) without the mod overlay: what a save
 * state's file names map to before a mod may replace the file (M3-R25). "" if refused. */
const char *ff7_host_path_no_mods(const char *guest, char *buf, unsigned n);

/* The pure part (header-inline so host tests and mods.cpp share it without the HLE): no logging.
 * -1 if dir has no '/' (a bare "." or "data" has no parent we can name without "..") or the result
 * does not fit; out is "" then. */
static inline int ff7_paths_parent_from(const char *dir, char *out, size_t n, const char *name) {
    if (!out || !n) return -1;
    out[0] = 0;
    if (!dir || !name) return -1;
    const char *slash = strrchr(dir, '/');
    if (!slash) return -1;
    int w = snprintf(out, n, "%.*s/%s", (int)(slash - dir), dir, name);   /* "/game" -> "/<name>" */
    if (w < 0 || (size_t)w >= n) { out[0] = 0; return -1; }
    return 0;
}

#ifdef __cplusplus
}
#endif
#endif
