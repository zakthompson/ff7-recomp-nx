/* ff7_paths.h - paths beside the game folder (ff7_paths.c). Standalone: no win32hle.h. */
#ifndef FF7_PATHS_H
#define FF7_PATHS_H
#include <stddef.h>
#include <stdint.h>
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

/* What a host path under the game folder opens now, named for a cache keyed on it (FFNx nx-0024's kept mod
 * textures): "game" (the game folder's own file) or "mod " + ff7_mods_source's name (src/mods/mods.h). The path is
 * split exactly as the mapping splits it (under the same working-directory snapshot, any case, either slash), so the
 * name is about the very path an open of it maps. 1 named (out holds it), 0 not (outside the game folder, too long,
 * out too small). A 1 also watches the path on this thread: ff7_paths_source_opened then says whether the mappings of
 * it since were served from that source. */
int ff7_paths_source(const char *host, char *out, unsigned n);

/* After ff7_paths_source on this thread: 1 if the path was mapped since and its last mapping opened the named source
 * (the mod's file was served, or the game folder's own file when no mod was named), -1 if it opened something else (a
 * mod's file that could not be served: the extraction failed, so the game folder's file opened instead; or another
 * mod's), 0 if it was not mapped. Ends the watch. */
int ff7_paths_source_opened(void);

/* FNV-1a 64 of s (ASCII lower-cased when fold), never 0 (0 means "none" to its users): mods.cpp's name of the file a
 * redirect served and ff7_paths_source's name of the file it expects are compared through it. */
static inline uint64_t ff7_paths_hash(const char *s, int fold) {
    uint64_t h = 1469598103934665603ull;
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (fold && c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
        h = (h ^ c) * 1099511628211ull;
    }
    return h ? h : 1;
}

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
