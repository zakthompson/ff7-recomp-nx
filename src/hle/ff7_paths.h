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

/* 1 if the path index (ff7_path_index.h) knows a host path hle_host_path gave is not there: its folder was listed
 * without it, and no write since says otherwise. Read-only opens answer "missing" from it without the card. The mod
 * overlay has run by then (a mod's file is extracted, and noted, inside the mapping), so this is asked of the final
 * path. 0 if it is there, or the index cannot tell (off, outside its roots, not listed), or host is "". */
int ff7_host_path_absent(const char *host);

/* "sdmc:/..." (Horizon's SD card), "usb:/...": a device prefix of two or more characters then ":/".
 * One character is a Windows drive letter ("C:/"). Header-inline so mods.cpp and the mapper share it. */
static inline int ff7_paths_device_prefix(const char *s) {
    size_t k = 0;
    while ((s[k] >= '0' && s[k] <= '9') || (s[k] >= 'a' && s[k] <= 'z') || (s[k] >= 'A' && s[k] <= 'Z') || s[k] == '_' || s[k] == '-') k++;
    return k >= 2 && s[k] == ':' && s[k + 1] == '/';
}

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
