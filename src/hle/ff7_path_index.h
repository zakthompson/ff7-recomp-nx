/* ff7_path_index.h - an in-memory index of the game folder and the mod cache (S1c lever 1). Off until
 * ff7_pathindex_init; then thread-safe (one mutex, innermost: it never calls out while held, and lists folders with it
 * released). Answers only "missing" and "the real spelling"; a present file is still opened and stat'ed for real.
 *
 * What it answers is the filesystem's view (the card, the mod cache), not the game's: ABSENT says no such file is on
 * disk, and a mod may still supply that path (ff7_mods_redirect at path mapping), so a caller asks the mod overlay
 * before it treats ABSENT as "the game has no such file".
 *
 * A folder is listed once (opendir/readdir) at its first lookup and answered from memory after that. Writes it is
 * told about (ff7_pathindex_note) change the memory; a listing that a note lands on while it runs is discarded and
 * made again once, then the folder is left unlisted (UNKNOWN). A write it is not told about leaves it stale: every
 * writer under the indexed roots notes what it did, and FF7_PATH_INDEX=0 turns the index off.
 *
 * Knob: FF7_PATH_INDEX_MAX_KB (default 8192), the memory held; over it, folders not listed yet stay unlisted
 * (UNKNOWN), with one "[paths] index cap reached" line. Read at init, said in the init line.
 *
 * Console exit path: one PTHREAD_MUTEX_INITIALIZER mutex, constant-initialised statics, nodes malloc'd and never
 * freed, nothing registered at exit, no thread.
 */
#ifndef FF7_PATH_INDEX_H
#define FF7_PATH_INDEX_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { FF7PI_UNKNOWN = 0, FF7PI_ABSENT = 1, FF7PI_FILE = 2, FF7PI_DIR = 3 };
typedef struct ff7pi_fs {                 /* tests swap these; NULL = libc */
    void *(*opendir)(const char *);        /* DIR* */
    int (*readdir)(void *d, char *name, size_t n, int *type);   /* 1 entry, 0 end; type FF7PI_FILE/DIR/UNKNOWN */
    void (*closedir)(void *d);
    int (*stat_is_dir)(const char *path);  /* 1 dir, 0 other, -1 missing (case probe and DT_UNKNOWN) */
} ff7pi_fs;
/* on: 0 leaves it off (FF7_PATH_INDEX=0); root: the game folder, absolute (getcwd after ff7_boot's chdir). Probes the
 * filesystem's case behaviour once (stat_is_dir of the root with its last component upper-cased: "<parent>/GAME"; the
 * nearest component with a letter, lower-cased if it was upper already). Logs one line:
 * "[paths] index on: <root> (case-insensitive|case-sensitive), cap <N> KB" or "[paths] index off (FF7_PATH_INDEX=0)". */
void ff7_pathindex_init(int on, const char *root, const ff7pi_fs *fs);
void ff7_pathindex_add_root(const char *dir);        /* the mod cache (absolute or relative to the game folder) */
int ff7_pathindex_on(void);
/* A whole path (absolute, or relative to the game folder; '/' or '\\'): FF7PI_ABSENT when a component is missing (no
 * case-insensitive match in a listed folder, or a file used as a folder); FILE/DIR when present; UNKNOWN outside the
 * roots, for a name with a byte >= 0x80 or a "." / ".." component, over the memory cap, or off. Empty components are
 * collapsed ("a//b" is "a/b", "a/" is "a": FFNx's direct-mode form with an empty lgp_current_dir, S1c Task 18). */
int ff7_pathindex_lookup(const char *path);
/* One component in a folder (the mapper's match_component): out gets the spelling the mapper must use (D3); returns
 * FILE/DIR/ABSENT/UNKNOWN. dir "" or "." = the game folder. */
int ff7_pathindex_component(const char *dir, const char *name, char *out, size_t n);
/* Writes: what the writer knows it did (D2). Paths as above; outside the roots: ignored. A writer notes AFTER the write
 * has completed (the file or folder is there, or gone): a CREATED note made before the file exists can be overtaken by
 * a listing on another thread that reads the folder without it, and that "missing" would then last. */
enum { FF7PI_CREATED_FILE, FF7PI_CREATED_DIR, FF7PI_REMOVED, FF7PI_CHANGED };
void ff7_pathindex_note(const char *path, int what);
/* A rename that succeeded: from REMOVED; to CREATED_FILE or CREATED_DIR by what from was (from_type: what
 * ff7_pathindex_lookup(from) answered before the rename), or CHANGED (its folder listed again) when that was not known. */
void ff7_pathindex_note_moved(const char *from, const char *to, int from_type);
/* Lists dir now, if not listed (the mod cache pre-list); 1 listed, 0 not (missing, over the cap, off). */
int ff7_pathindex_list(const char *dir);
/* As ff7_pathindex_list; *files (if not NULL) gets the number of files the folder holds when it is listed, else 0. */
int ff7_pathindex_list_n(const char *dir, unsigned *files);
/* FF7_PERF and tests: listings made and their total time (ticks), absences answered, entries held, bytes held, and the
 * entries a listing had to stat to type (readdir gave no d_type: DT_UNKNOWN, or a symlink), inside list_ticks. */
typedef struct ff7pi_stats { uint64_t lists, list_ticks, absent, entries, bytes, type_stats; } ff7pi_stats;
void ff7_pathindex_stats(ff7pi_stats *s);

#ifdef __cplusplus
}
#endif
#endif
