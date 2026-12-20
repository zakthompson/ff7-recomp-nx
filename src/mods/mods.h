/* mods.h - the 7th Heaven mod overlay (C API for the runtime's path mapper).
 *
 * A profile (written by the launcher) lists mods in priority order -- the first that
 * provides a file wins, as in 7th Heaven -- each an .iro archive or a folder, with its
 * option choices:
 *
 *   <Profile Language="en">
 *     <Mod Path="mods/IFRIT.iro"> <Option ID="SomeOption" Value="1"/> </Mod>
 *     <Mod Path="mods/NinostyleChibi"/>
 *     <Mod Path="mods/Other.iro" Enabled="false"/>     (kept in order, not applied)
 *   </Profile>
 *
 * Paths are relative to the profile's folder or absolute. Each mod's mod.xml decides which
 * of its folders are active (ModFolder / Conditional with ActiveWhen); the files in them
 * replace game files with the same path relative to one of the folders 7th Heaven watches:
 * data/ (and data/lang-<language>/ for the 2026 edition), FFNx's mods/Textures/, and the
 * game root (FFNx's direct/ and other root files).
 *
 * Archive entries are extracted on first use into the cache folder (reused while the
 * archive is unchanged), so every consumer -- the game's CreateFile, FFNx's fopen, FFmpeg --
 * opens an ordinary file.
 *
 * Each archive's folder in the game's mod cache (<cache>/<lower-case archive file name>, the cache folder named
 * "modcache") carries a stamp, .ff7r-stamp, holding one line
 * "ff7r-modcache 1 <archive size> <archive mtime>\n" (decimal; the archive's stat at load): written when the load
 * has just made the folder. A folder whose stamp matches the archive is trusted: every file in it was extracted from this
 * archive, so with the path index on (src/hle/ff7_path_index.h) its files are found in memory, not with a stat per
 * open. A folder without a stamp, with another archive's, or whose stamp cannot be written is checked on the card as
 * before (a file older than the archive is extracted again). .ff7r-prepared (every file extracted: the launcher's
 * Prepare) is removed when the size limit deletes a file of that folder. Neither name is ever served from an archive.
 */
#ifndef FF7_MODS_H
#define FF7_MODS_H
#ifdef __cplusplus
extern "C" {
#endif

/* Load the profile (0 on success; a missing profile file = no mods, also 0). The report
 * (mods, active folders, unsupported parts) goes to stderr. */
int ff7_mods_load(const char *profile_path, const char *cache_dir);

/* `rel` is a path relative to the game root ('/' separators, any case). If an active mod
 * replaces it, write the host path of the replacement into buf and return buf; else NULL. */
const char *ff7_mods_redirect(const char *rel, char *buf, unsigned n);

/* 1: FFNx's post shaders (shaders/FFNx.post.*) stay ours whatever the mods replace: they draw
 * Sharpen and the CRT filter, which a mod's copy does not have (#132). 0 (default): as any file. */
void ff7_mods_keep_post_shaders(int on);

/* The mod cache's counted size in bytes while a size limit is set (<files>/modcache.txt
 * "limit_mb=N", issue #75), else 0. */
unsigned long long ff7_mods_cache_bytes(void);

/* The mod cache since the last ff7_mods_load: archive files looked for with a stat on the card (*stats), and answered
 * by the path index without one (*indexed: a trusted folder). Tests. */
void ff7_mods_cache_lookups(unsigned long long *stats, unsigned long long *indexed);
/* Tests: replaces the probe the load makes for a cache folder whose stamp cannot be read (1: a folder; NULL: stat). */
void ff7_mods_test_folder_probe(int (*probe)(const char *path));

/* Load the profile and report, as JSON (malloc'd; free it), the game files two enabled mods
 * both replace (the one earlier in the profile wins) and the mods' <Compatibility> Forbid /
 * Require entries: {"mods":[{file,id,name}], "overlaps":[{winner,loser,files,conditional,
 * areas:[{area,files}],examples}], "forbids":[{mod,other,why}], "requires":[{mod,id,why}]}. */
char *ff7_mods_conflicts_json(const char *profile_path);

/* Which mod file ff7_mods_redirect would serve rel with right now, named without touching the card (no stat, no
 * extraction), for a cache keyed on what a path opens (FFNx nx-0024's kept textures): a Conditional folder can change
 * it during the run. 1: buf holds "<mod index><a|h>:<file>" (a: an archive entry, h: a host file); 0: no active mod
 * replaces rel (it opens the game's own file); -1: buf is too small (cannot tell). */
int ff7_mods_source(const char *rel, char *buf, unsigned n);

/* This thread's last ff7_mods_redirect (or _nth): the ff7_paths_hash (src/hle/ff7_paths.h, not folded) of the name
 * ff7_mods_source gives for the file it served, or 0 if it served none (no mod replaces the path, or the mod's file
 * could not be served: its extraction failed). The path mapping compares it with what ff7_paths_source expected. */
unsigned long long ff7_mods_served_hash(void);

/* Like ff7_mods_redirect, but the nth active mod's copy (0 = the winner, 1 = the one below, ...). */
const char *ff7_mods_redirect_nth(const char *rel, unsigned nth, char *buf, unsigned n);

/* Number of game paths the loaded mods replace (0 = no mods). */
unsigned ff7_mods_count(void);

/* 1 if an active mod could supply a file under rel_prefix (relative to the game root, any case, normally ending in
 * '/': "direct/battle/", "mods/Textures/field/"), through any folder ff7_mods_redirect maps (a mod's battle/x is also
 * direct/battle/x); 0 if none can, or no mods are loaded. Conditional folders count (their conditions are run-time).
 * Ask after ff7_mods_load: src/hle/ff7_probe_skip.c skips FFNx's probes into folders no mod and no card supplies. */
int ff7_mods_has_prefix(const char *rel_prefix);

/* The enabled mods' hext patch files in the order 7th Heaven applies them (lowest-priority
 * mod first, so the highest-priority mod's bytes win): cb(mod, file, text, len, ctx). */
typedef void (*ff7_mods_hext_cb)(const char *mod, const char *file, const char *text, unsigned len, void *ctx);
void ff7_mods_hext(ff7_mods_hext_cb cb, void *ctx);

#ifdef __cplusplus
}
#endif
#endif
