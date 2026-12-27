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
 * Where the iro: device exists (the consoles: iro_device.hpp), an entry stored without compression is not extracted but
 * read from the archive in place: its path is "iro:/<the archive's cache folder>/<entry>", which the same calls open. Only
 * with the game's mod cache (<files>/modcache). FF7_MODS_DIRECT, read at each load: 1 (the default), or 0: every entry is
 * extracted, as before. Still extracted: compressed entries; what the game may write (an open for writing, from then on
 * for the run; anything below save/; *.ff7 and *.cfg); a name the device refuses; an archive that cannot be opened a second
 * time. One line at load, "[mods] read in place: <n> of <m> archive(s), <k> file(s) in them (FF7_MODS_DIRECT=1, the
 * default), <ms> ms", and one per archive that is not read so, or has stored files that are not, saying why. The
 * mod cache's size limit and Prepare have nothing to do with an entry read in place (Prepare says how many: "<n> files
 * planned (<k> more read in place)"); a copy of it that an earlier version made is unused (ff7_mods_copy_unused) until the
 * launcher's Play deletes it (cache_refresh.cpp remove_unused_copies).
 *
 * Each archive's folder in the game's mod cache (<cache>/<lower-case archive file name>, the cache folder named
 * "modcache") carries a stamp, .ff7r-stamp, holding one line
 * "ff7r-modcache 1 <archive size> <archive mtime>\n" (decimal; the archive's stat at load): written when the load
 * has just made the folder. A folder whose stamp matches the archive is trusted: every file in it was extracted from this
 * archive, so with the path index on (src/hle/ff7_path_index.h) its files are found in memory, not with a stat per
 * open. A folder with the stamp of an archive of another size is moved aside at the load (FF7_MODS_CACHE_ASIDE) and made
 * anew. One with the stamp of an archive of the same size and another date may be the same copy (files copied from card to
 * card): its stamp is deleted, and like a folder without a stamp, or whose stamp cannot be written, it is checked on the
 * card as before (a file older than the archive is extracted again). .ff7r-prepared (ff7_mods_prepare below: every file of the
 * folder's plan is there) holds one line "ff7r-prepared 2 <plan hash, 16 hex digits> <bytes> <files> <too big> <over
 * the budget> <unreadable> <run's inputs hash, 16 hex digits>\n" (decimal); it is removed when the size limit deletes a file of that folder.
 * .ff7r-sizes (S1c Task 17; binary, mods.cpp read_sizes) holds the unpacked sizes ff7_mods_prepare's plan read from the
 * archive's LZMA heads, keyed by each entry's offset in the archive, for the copy of the archive its stamp names (a
 * format version, the stamp line's hash, the entry count and the body's checksum in its header); written as .part, then
 * renamed, only when every head of the plan was read. None of these names (nor .ff7r-sizes.part) is ever served from an
 * archive, counted or deleted by the size limit, or counted as a file Prepare extracted.
 */
#ifndef FF7_MODS_H
#define FF7_MODS_H
#ifdef __cplusplus
extern "C" {
#endif

/* Load the profile (0 on success; a missing profile file = no mods, also 0). The report
 * (mods, active folders, unsupported parts) goes to stderr. */
int ff7_mods_load(const char *profile_path, const char *cache_dir);

/* Prepare: after ff7_mods_load (of the game's mod cache, <files>/modcache), extracts into the cache what first use would
 * extract, within the budget, so the game never extracts in a frame. Called by the launcher's Play only (the game never
 * calls it). It holds the mods' lock throughout, as a redirect's extraction does. Workers (S1c Task 12):
 * FF7_PREPARE_THREADS (1..4, default 1 (S1c Task 16); set: one line; anything else: the default, one line) threads extract, the
 * caller's one of them (1: no thread started), each through its own handle on each archive; all are joined before it
 * returns. `cancelled` and `progress` are called from one thread at a time (the caller's or a worker's), with the mods'
 * lock held, and must not call ff7_mods_*.
 *
 * What (D6): for each game path, its overrides in priority order up to and including the first one no run-time
 * condition applies to; every override of a path under flevel.lgp/ (ff7_mods_redirect_nth's fallback). Each archive
 * mod's entries in this order: compressed first, then stored length, smallest first.
 * The order across mods (Task 12): the mods' lists merged into one queue, each step taking the next entry of the mod
 * with the fewest stored bytes taken so far (ties: the profile's order). The budget: min(budget_bytes, 0.8 x the mod
 * cache's size limit when one is set), spent along that queue, each entry counted at its unpacked size (an LZS entry at
 * its stored length: its size is known only by unpacking it); an entry that does not fit is over the budget and the next
 * ones are still tried. A compressed entry that may unpack to over 64 MB is left to first use (too_big): an LZMA entry by
 * the size at its head, an LZS entry stored in over 64 MB / 144 * 17 bytes (its worst ratio). So is an entry that cannot
 * be read (said at each run). A path ff7_mods_redirect never serves from a mod (FFNx's field shadow shaders; its post
 * shaders while kept) is never planned. The card's free space less reserve_bytes is the other limit: reached, the run
 * stops (space_stop: no entry starts after it; those being extracted finish). The card is asked for it once the stale
 * folders are emptied, then every 256 files or 256 MB (every 16 files with under 64 MB to go) and before a stop: files
 * take whole clusters, so many small ones take far more room than their bytes. An entry always runs when no other is
 * being extracted, whatever its size.
 * The fast path: a hash of the run's inputs (the format, the budget after the cap, reserve_bytes, FFNx's post shaders
 * kept or not, and each archive mod in the profile's order with its archive's stamp line and its plan's rows: names,
 * stored lengths, flags; nothing read from the archives) is in every marker a run writes. When every archive mod with a
 * plan has a marker with this run's hash (and a trusted folder), nothing changed since: no LZMA head is read, no folder
 * listed; the counts come from the markers and one line says so. The size limit's eviction removes a mod's marker.
 * Else, per archive mod: its folder's stamp (a folder with another stamp or none is emptied and stamped anew: `wiped`);
 * its LZMA heads' unpacked sizes, from its folder's .ff7r-sizes when that holds all of them for this copy of the archive,
 * else read in the archive's order 64 KB at a time (one line naming why the file was not used: "[mods] prepare:
 * <archive>: .ff7r-sizes not used (<why>): its <n> compressed size(s) read from the archive"), the file then written
 * anew; the hash of its picks (the entries within the budget, the archive's stamp, the format version) against .ff7r-prepared:
 * equal, the mod is done (one small read; its marker takes this run's inputs hash when it had another); else its folders are listed, and the picks not there are queued, extracted in
 * the queue's order (each as .part, then renamed). .ff7r-prepared is written once all of a mod's picks are there (or
 * unreadable, or of a name the card refuses), none failed: not for a mod a cancel or a stop left unfinished. Files of the plan found there count as used
 * now for the size limit.
 * Logs, per run: the fast path "[mods] prepare: <mods> mod(s), <planned> files planned, <present> present, 0 extracted
 * (0.0 MB), <over_budget> over the budget, <too_big> left to first use, <ms> ms, unchanged since the last run (inputs
 * <hash>): no size read, no folder listed" ("nothing to unpack" for "unchanged ..." when no mod has a plan); else
 * "[mods] prepare: plan <ms> ms (<n> compressed size(s): <c> from .ff7r-sizes, <r> read in <k> read(s) taking <ms> ms, <f> folder(s) listed taking <ms> ms), paused <ms> ms" (with a
 * budget; paused: the plan's, S1c Task 16; the head reads' and the listings' times are wall time, their pauses in them);
 * "[mods] prepare: <archive>: <n> extracted, <MB> MB, <ms> ms" per mod with entries to extract (ms: its entries' time,
 * summed across the workers); and "[mods] prepare: <mods> mod(s), <planned> files planned, <present> present,
 * <extracted> extracted (<MB>), <over_budget> over the budget, <too_big> left to first use, <ms> ms[, cancelled][,
 * stopped: card nearly full][, <failed> failed], <n> thread(s), extraction <ms> ms, read <ms>, unpack <ms>, write <ms>,
 * create <ms>, close <ms>, rename <ms>, mkdir <ms>, paused <ms>, <MB/s> MB/s written" (extraction: the workers'
 * phase, wall time; the
 * steps' times summed across the workers: create is the copy's fopen, close its fclose (and a removal after a failure),
 * rename the .part's rename (and its removals when that fails), mkdir the folders made; MB/s over the extraction's wall
 * time); on the console, with workers started, "[mods] prepare: cores: ..." (each started worker is moved to a core of
 * its own in the process's core mask); and one line per folder emptied (with its paced removal's "[mods] removing" and
 * "[mods] removed" lines), and for a budget below the setting. The workers
 * hold at most 192 MB at once (stored and unpacked bytes of compressed entries, LZS's growing buffer counted 3 times); an
 * entry that runs out of memory fails (one line; that mod gets no marker).
 * FF7_PREPARE_RENAME (S1c Task 15, a measurement knob): 1 (the default) writes each copy as .part, then renames it; 0
 * writes it straight to its final name (no rename; a cancel or a failure still removes the file being written, but a
 * power loss mid-write leaves a truncated file the trusted folder serves: never the default). Set, one line; anything
 * but 0 or 1, the default, one line.
 * The console's other file users (S1c Task 16): the run's file work is paced through one gate (pace_gate.hpp): the
 * fast path's marker reads; the plan's stamp reads and writes, LZMA head blocks, marker reads and writes and each step
 * of a folder's listing (a stale folder's removal keeps its own pace, as above); the workers' (each archive handle's
 * open and close, each read, create, write, flush, close, removal, rename, folder made, free-space check). Once file
 * operations have been in flight (any thread's) for 20 ms of wall time, none starts until 5 ms have passed with none
 * in flight; unpacking is never held back. "paused" is the wall time it held file work back with none in flight: the
 * plan's on the plan line, the extraction's in the summary. FF7_PREPARE_PACE (a measurement knob): 1 (the default)
 * paced, 0 not; one line per run with a budget that is not the fast path, either way ("[mods] prepare:
 * FF7_PREPARE_PACE=1: file work paced, 20 ms on, 5 ms off, all threads together (the default)"); anything but 0 or 1,
 * the default, one line. On the console each thread that extracts sends its file requests at the background priority
 * (fsSetPriority, per thread): the caller's from the fast path to the return (restored to normal on every way out), each
 * worker's for its life; one line per run as for the pace, "[mods] prepare: file priority: background" (or why not:
 * before system 5.0.0 it has no effect). */
/* phase: what the run is doing now. Checking: the plan (each archive mod's stamp, its LZMA heads, its marker, its folders
 * listed): mods_done of mods_total archive mods with a plan have had their heads read. Unpacking: the queued entries are
 * being extracted: extract_done of extract_total stored bytes (the queued entries only: files already there, over the
 * budget or left to first use are not in it), extract_files_done of extract_files entries queued. Removing (inside
 * Checking): mod's cache folder, made before stamps or by another copy of the archive, is being emptied (paced: it can be gigabytes); Checking
 * again after it. The first report of a run is Checking. OLD_COPIES is never Prepare's: the launcher's Play reports its
 * delete of the unused copies with it (play.cpp: files_done of files_total, 0 while it looks for them). */
enum { FF7_MODS_PREPARE_CHECKING = 0, FF7_MODS_PREPARE_UNPACKING = 1, FF7_MODS_PREPARE_REMOVING = 2, FF7_MODS_PREPARE_OLD_COPIES = 3 };
typedef struct ff7_mods_prepare_progress { unsigned files_done, files_total; unsigned long long bytes_done, bytes_total;
                                           const char *mod; int phase; unsigned mods_done, mods_total;
                                           unsigned long long extract_done, extract_total;
                                           unsigned extract_files, extract_files_done;
                                           } ff7_mods_prepare_progress;
/* files: the planned files dealt with (whatever became of them), of all of them. bytes: the same in the entries' stored
 * bytes (a stored entry's in 1 MB pieces as it is written). mod: the archive's file name (one being worked on; valid
 * during the callback only).
 * extract_done counts as bytes_done does (an entry dealt with, whatever became of it; a stored copy in 1 MB pieces), and
 * extract_files_done as files_done does: both reach their totals at the end of a whole run. */
typedef struct ff7_mods_prepare_opts {
    unsigned long long budget_bytes;      /* the setting's bytes (Task 7); 0: plan and report only */
    unsigned long long reserve_bytes;     /* free space kept on the card (default 1 GiB) -- 0: the default */
    int (*cancelled)(void *ctx);          /* polled between entries and every 1 MB, and between the files of a removal */
    void (*progress)(const ff7_mods_prepare_progress *p, void *ctx);   /* at most every 250 ms, and at the end */
    void *ctx;
    int (*exiting)(void *ctx);            /* the program is being closed (NULL: never). Alone stops the emptying of a stale
                                           * folder that could not be moved aside: the game does not run after it, so none of
                                           * the old files can be served. `cancelled` must say so too. */
} ff7_mods_prepare_opts;
typedef struct ff7_mods_prepare_result {
    unsigned mods, planned, present, extracted, over_budget, too_big, failed;
    unsigned long long bytes_extracted; int cancelled, space_stop, wiped; long long ms;
    unsigned in_place;                    /* files read from their archives in place: not planned, not in the counts above */
} ff7_mods_prepare_result;
/* 0, or -1 (no mods loaded, or the cache is not the game's mod cache: one line). o NULL: plan and report only. */
int ff7_mods_prepare(const ff7_mods_prepare_opts *o, ff7_mods_prepare_result *r);
/* Tests: Prepare's plan, the archive mods' entries in the merged queue's order, without a budget (mod: the archive's file
 * name; compressed: LZS or LZMA). */
typedef void (*ff7_mods_plan_cb)(const char *mod, const char *entry, unsigned long long stored, int compressed, void *ctx);
void ff7_mods_test_prepare_plan(ff7_mods_plan_cb cb, void *ctx);
/* Tests: the folders ff7_mods_prepare has listed on the card, all runs together. */
unsigned long long ff7_mods_test_prepare_listings(void);
/* Tests (S1c Task 16): the last ff7_mods_prepare run's file operations that went through its pace before the
 * extraction (the fast path's marker reads; the plan's stamps, LZMA head blocks, markers and listing steps); 0 when not
 * paced (FF7_PREPARE_PACE=0, or no budget). */
unsigned long long ff7_mods_test_prepare_plan_paced(void);
/* Tests: the LZMA heads ff7_mods_prepare has read, all runs together. */
unsigned long long ff7_mods_test_prepare_heads(void);

/* `rel` is a path relative to the game root ('/' separators, any case). If an active mod
 * replaces it, write the host path of the replacement into buf and return buf; else NULL. */
const char *ff7_mods_redirect(const char *rel, char *buf, unsigned n);

/* What the path mapping asks (src/hle/ff7_paths.c). write: an open that may write, a delete or a rename: always a file on
 * the card, never the iro: device (the entry's copy in the cache, made if it is not there). Every later open of that entry
 * gets the copy too, for the run.
 * own (may be NULL): where rel is in the game folder. For the game's save files, save/saveNN.ff7 (two digits, any letter
 * case), the player's own file wins: it is there, or the card cannot say so: NULL, whatever a mod brings. It is not there: a
 * read gets the mod's. A write makes the mod's file the player's own first (copied whole to own, or not at all) and gets
 * NULL either way, so own is what opens: the game never writes a mod's save. Only when a mod brings such a file is own
 * looked at. */
const char *ff7_mods_redirect_own(const char *rel, const char *own, int write, char *buf, unsigned n);

/* ---- The player's saves ----
 * Up to 0.2.1 the game wrote into the saveNN.ff7 that a mod brought: into its copy in the mod cache, or a folder mod's own
 * file. ff7_mods_load of the game's mod cache brings such progress back before it trusts or renews any cache folder: a copy
 * whose bytes are not the archive entry's is moved to <files>/game/save/, under its own number if that is free, else the
 * lowest free one of 00 to 09, else to <files>/save-trash/ (as below). One line each. The player's files stay as they are.
 * What deletes in the mod cache, here and in the launcher, does the same with each such file it meets (ff7_mods_rescue_save).
 * Where the card cannot say which numbers are free, the file stays. A move is a rename, or where that fails a whole copy that
 * was read back before the source goes. A folder mod's own file stays in the mod: when the player's own file of that number
 * hides it and the bytes differ, the load names both. */
/* N if the file name of path is saveNN.ff7 (two digits, any letter case), else -1. */
int ff7_mods_save_number(const char *path);
/* file, a saveNN.ff7 that is to be deleted, moved into the folder trash instead: as mod-saveNN.ff7, or -2, -3 and so on when
 * that name is taken (saveNN.ff7 itself is the launcher's: its next deleted save replaces it). One whose bytes are there
 * already is deleted. 1: they are in trash; 0: they cannot be, and file stays where it is (one line). */
int ff7_mods_keep_save(const char *file, const char *trash);
/* What a delete in a mod's cache folder does with file, a saveNN.ff7 in <files>/modcache/ (a set-aside folder's too). Its bytes
 * are the archive's own entry's, or one of the player's 00 to 09 has them: it is deleted. Else, also when it cannot be
 * compared (the archive is gone, changed, without that entry, or not readable), it is progress: moved to <files>/game/save/ as
 * at the load, and with no number free to save-trash. A file of a folder mod that was set aside, or outside modcache/: save-trash.
 * 1: it is not there any more; 0: it stays (it cannot be moved, or the card cannot say which numbers are free). One line. */
int ff7_mods_rescue_save(const char *file, const char *files);
/* Before an archive is removed, replaced or trimmed: the same for the copies of its saves, while they can still be compared.
 * Reads the archive's directory; a look on the card for each saveNN.ff7 in it. */
void ff7_mods_rescue_archive(const char *archive, const char *files);
/* Tests: asked before each step on a save file, with its path: "look" (is it there), "rename", "write", "place" (the whole
 * copy to its name), "delete" (the source of a copy). Non-zero: the step fails, as on a bad or full card. NULL: none does. */
void ff7_mods_test_save_fault(int (*fault)(const char *step, const char *path));

/* 1 if copy, a file's path in the mod cache as loaded now (<cache>/<folder>/<entry>), is an entry's that is read from its
 * archive in place: no open uses the copy any more, so it can be deleted (then .ff7r-prepared of its folder must go too: an
 * earlier version's says that the copies are there). 0: in use, or not known: a compressed entry's, one the game may
 * write, a marker, no archive's that is loaded, or nothing is read in place (FF7_MODS_DIRECT=0, no device, no mods). */
int ff7_mods_copy_unused(const char *copy);

/* 1: a load of the game's mod cache made now reads stored entries in place (FF7_MODS_DIRECT, and there is a device). */
int ff7_mods_direct(void);

/* The cache folders (their names in the cache) of the loaded archives whose stored entries are read in place, as far as
 * they can be; files: how many (0: none can be, now or later: all compressed, or only ones the game writes). trusted: its
 * stamp is this archive's. Not an archive that the device did not take: its files are copies, in this run. cb must not
 * call ff7_mods_*. */
typedef void (*ff7_mods_folder_cb)(const char *folder, int trusted, unsigned files, void *ctx);
void ff7_mods_in_place_folders(ff7_mods_folder_cb cb, void *ctx);

/* The file in the mod cache where the launcher keeps which folders it has cleared of unused copies (cache_refresh.cpp).
 * Deleted here before such a copy can be made again: by a load that leaves an archive's stored entries to the cache, and
 * by an open for writing of an entry read in place. A version from before it (0.2.1) deletes it at its load, as it does
 * every name in the cache that is no mod's. */
#define FF7_MODS_CACHE_CLEARED ".ff7r-cleared"

/* The path that opens the same archive entry now: path is one an earlier run gave for it, <cache>/<folder>/<entry> or
 * iro:/<folder>/<entry> (a save state's open file). The device's, or its copy's in the cache, extracted if it is not there.
 * NULL: not such a path, its archive is not loaded or has no such entry, it cannot be extracted, or buf is too small. */
const char *ff7_mods_path_now(const char *path, char *buf, unsigned n);

/* Where the mod cache's background work runs: the prune of unused cache folders (at ff7_mods_load), and the size limit's
 * scan (at ff7_mods_load) and eviction (in a redirect or Prepare). 1: on the caller's thread, before the call returns
 * (the launcher's Play: it hands over to the game straight after, so no thread may outlive it); 0: on detached threads
 * (the game); -1 (the default): FF7_MODS_PRUNE_SYNC=1 means 1, else 0. Returns the previous value (to put it back). */
int ff7_mods_cache_sync(int on);

/* Asked while that work runs (each file of the prune, of the scan and of the eviction): non-zero stops it at once, one line.
 * What is left goes on at a later load. Of a folder's own files .ff7r-prepared goes first (it is never taken for a whole
 * one) and .ff7r-stamp last (what is left of it still says which copy of the archive it came from). The launcher's Play
 * sets it (B, the exit); null (the default, the game) never stops. */
void ff7_mods_cache_stop(int (*stop)(void *ctx), void *ctx);

/* What is to be deleted is moved out of the way first, in one rename, into the mod cache under this name, a number and whose it is: by
 * the launcher (cache_refresh.cpp), and here a cache folder that holds another copy's files (at ff7_mods_load, which deletes
 * nothing, and in ff7_mods_prepare, which then deletes it). What is left of it the launcher deletes at the next Play: the
 * prune leaves these folders to it. */
#define FF7_MODS_CACHE_ASIDE ".ff7r-removed-"
/* What follows the number: "@" and the name of path when that is a mod's folder in cache, so that a save in it is still known
 * for that archive's (ff7_mods_rescue_save); "@" alone for anything else (a folder mod); "" when the name would be too long. */
void ff7_mods_aside_of(const char *path, const char *cache, char *buf, unsigned n);
/* The stamp of a cache folder with another copy's files that could not be moved: no archive's. While it is there only files
 * unpacked in the same run are served from the folder, and each load tries to move it again. */
#define FF7_MODS_STALE_STAMP "ff7r-modcache 0\n"

/* 1: FFNx's post shaders (shaders/FFNx.post.*) stay ours whatever the mods replace: they draw
 * Sharpen and the CRT filter, which a mod's copy does not have (#132). 0 (default): as any file. */
void ff7_mods_keep_post_shaders(int on);

/* What was read from the archives in place since the start, by all threads (a ff7_mods_load does not reset it): files opened,
 * which takes no request to the card; the requests, their bytes, and the time in them, added up over the threads. FF7_PERF
 * (nx_cardtime.c). */
typedef struct { unsigned long long opens, reads, bytes, ns; } ff7_mods_in_place_use;
void ff7_mods_in_place_stats(ff7_mods_in_place_use *use);

/* The mod cache's counted size in bytes while a size limit is set (<files>/modcache.txt
 * "limit_mb=N", issue #75), else 0. */
unsigned long long ff7_mods_cache_bytes(void);

/* The mod cache since the last ff7_mods_load: archive files looked for with a stat on the card (*stats), and answered
 * by the path index without one (*indexed: a trusted folder). Tests. */
void ff7_mods_cache_lookups(unsigned long long *stats, unsigned long long *indexed);
/* Tests: replaces the probe the load makes for a cache folder whose stamp cannot be read (1: a folder; NULL: stat). */
void ff7_mods_test_folder_probe(int (*probe)(const char *path));
/* Tests: replaces the free space ff7_mods_prepare reads (bytes on the card holding path, -1: unknown; NULL: the real). */
void ff7_mods_test_free_bytes(long long (*probe)(const char *path));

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
