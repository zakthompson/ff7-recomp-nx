/* ff7_paths.h - paths beside the game folder (ff7_paths.c). Standalone: no win32hle.h. */
#ifndef FF7_PATHS_H
#define FF7_PATHS_H
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* <parent of the working directory (the game folder)>/<name>, never through "..": the files that sit
 * beside game/ (boosters.txt, savestates/, mods/ ...). 0, or -1 if the directory has no parent or the
 * result does not fit in n bytes (out is then ""). _from takes the directory instead of calling getcwd
 * ("sdmc:/ff7-recomp-nx/game" -> "sdmc:/ff7-recomp-nx/<name>"). */
int ff7_paths_parent(char *out, size_t n, const char *name);
int ff7_paths_parent_from(const char *dir, char *out, size_t n, const char *name);

#ifdef __cplusplus
}
#endif
#endif
