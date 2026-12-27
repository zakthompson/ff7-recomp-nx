// cache_refresh.hpp: LauncherActivity.java's refreshCaches (upstream/main :2400-2448; at 562e903 :2236-2290), the mod cache's
// size and its clearing. Keyed on the kit's version string instead of Android's versionCode (M4b-R22). Every delete is under
// modcache/, cache/modfiles/ or cache/sfx/ of the app's root.
#pragma once
#include <functional>
#include <string>

#include "mod_library.hpp"
#include "paths.hpp"
#include "settings.hpp"

namespace ff7l {
namespace CacheRefresh {

// Every delete here can be tens of thousands of files (minutes on an SD card): off the UI thread, and stopped at its next
// file once shutdown_requested() or `stop` (may be null) says so. What is left goes on later and is never trusted
// meanwhile. A mod's folder is first moved aside in one rename (modcache/.ff7r-removed-<n>@<whose>, FF7_MODS_CACHE_ASIDE) and
// deleted from there; the next refresh deletes what a stop left of it. Where it cannot be moved it is emptied in its place,
// marked as nobody's (FF7_MODS_STALE_STAMP), and only the exit stops that. A clear of the whole cache works in place: of
// each folder .ff7r-prepared goes first and .ff7r-stamp last, so what a stop leaves is still known for the copy it is from.
// No delete here takes the player's progress: a saveNN.ff7 it meets comes back to the player's saves, or goes to save-trash/ when
// no number is free (mods.h ff7_mods_rescue_save); one that cannot be moved stays, with the folders it is in, and the next
// delete tries again.
using Stop = std::function<bool()>;

// The mod cache's format (S1c Task 15): what this build's unpacking makes in modcache/. A build that unpacks differently
// bumps it, and the first Play after that update empties the whole mod cache once. Stored as "modcache_format".
constexpr int kModCacheFormat = 1;

// Issue #106: caches made by an older kit or from an older copy of a mod are not reused.
// - The mod cache's format, always (a cache in another format is wrong, whatever the setting): "modcache_format" absent
//   (an install from before it) is taken as kModCacheFormat and stored, nothing cleared; another value empties modcache/
//   and cache/modfiles/ (as clear()), one line, and stores kModCacheFormat (saved).
// - With "cache_refresh" on, a changed kit version empties the menu caches only, cache/modfiles/ and cache/sfx/ (S1c Task
//   15: the mod cache is kept across updates: each mod's folder is stamped by the mods' load), and stores it in
//   "cache_app_version" (saved). A mod whose stamp changed since modcache.stamps (or that is new to an existing one) loses
//   modcache/<key> and cache/modfiles/<key>. modcache.stamps is then rewritten: one "key<TAB>stamp" line per installed mod.
// Run it at Play, before the game starts, off the UI thread (a changed mod's folder can be gigabytes). status (may be
// null): a line for Play's dialog before each slow delete ("Removing old files of <mod>…", "Clearing the mod cache…").
// Its deletes go file by file with short pauses (kDeleteBurstMs of deleting, then kDeletePauseMs of none), so the
// console's file system is never kept busy without a break for the length of a big delete (see cache_refresh.cpp).
// First it deletes what an earlier stop left set aside. Whatever "cache_refresh" says, it also deletes the folders in modcache/
// of mods that are gone, once the game's prune has emptied them but for a save: the save comes back to the player. Stopped,
// each step not finished is done again at the next one.
void refresh(const Paths &p, LauncherSettings &s, const ModLibrary &lib, const std::string &kit_version,
             const std::function<void(const std::string &)> &status = nullptr, const Stop &stop = nullptr);
constexpr int kDeleteBurstMs = 20;
constexpr int kDeletePauseMs = 5;
constexpr unsigned long long kDeleteLogEvery = 5000;   // a "launcher: removing <path>: N entries, ..." line every so many
// modcache/ and cache/modfiles/, from the folders' listings (list_entries: no lookup per file), paced and at the background
// file priority as Prepare is, one log line. -1: stopped, by the exit or `stop`, at its next file. Off the UI thread.
long long cache_bytes(const Paths &p, const Stop &stop = nullptr);
// Grows with each change of what cache_bytes counts, so a total is known to be old: every delete and move here (when it starts
// and when it ends) and every load of the mods outside Play (note_change). Play's own changes: the UI drops the total there.
unsigned changes();
void note_change();
bool clear(const Paths &p, const Stop &stop = nullptr);   // "Clear the mod cache": modcache/ and cache/modfiles/; false: stopped
// M4b-R21: "Clear it when the game closes" is done at the launcher's next start: modcache/ emptied when
// modcache_clear_on_close is on. _wanted: it is, and there is something in the folder (a quick look, for the UI thread).
bool clear_on_start_wanted(const Paths &p, const LauncherSettings &s);
void clear_on_start_if_set(const Paths &p, const LauncherSettings &s, const Stop &stop = nullptr);

// path (a mod, or its cache folder) moved out of the way in one rename, to be deleted by remove_set_aside: quick, for the UI
// thread. True when nothing is at path any more; false (logged) when it could not be moved.
bool set_aside(const Paths &p, const std::string &path);
// path, a mod or an old copy of one that could not be set aside, deleted where it is; the saves in it first go to save-trash/.
// True: gone. When one of them cannot be moved nothing else is deleted.
bool remove_in_place(const Paths &p, const std::string &path);
bool has_set_aside(const Paths &p);
bool remove_set_aside(const Paths &p, const Stop &stop = nullptr);   // false: stopped (the next Play goes on)
// modcache/<key> and cache/modfiles/<key> (cache_name), moved aside and deleted. False: stopped (the next Play goes on)
bool remove_mod_cache(const Paths &p, const std::string &key, const Stop &stop = nullptr);

// The copies that versions up to 0.2.1 unpacked and that no open uses any more, because the game reads those files from
// their archives in place (mods.h ff7_mods_copy_unused, the one rule for what goes). With the game's mod cache loaded
// (overlay_mutex held). Only the loaded archives' folders in modcache/ are looked at, from their listings; links are not
// followed. All folders are listed first, then the files deleted, paced and at the background file priority; of each folder
// .ff7r-prepared goes before its first copy: 0.2.1, put back, would take it for whole. Subfolders left empty go too. A mod's
// folder and its stamp stay, but one that is not trusted and holds nothing else is deleted: the next load makes and stamps it.
// A folder that is done is kept in modcache/.ff7r-cleared (mods.h FF7_MODS_CACHE_CLEARED) with its archive's
// ModLibrary::stamp, and not listed again while both hold. progress (may be null): files deleted, of all; 0 of 0 once while
// it still looks, from the first one found. false: stopped, by `stop` or the exit, at its next file; the next Play goes on.
bool remove_unused_copies(const Paths &p, const ModLibrary &lib, const std::function<void(unsigned long long, unsigned long long)> &progress = nullptr,
                          const Stop &stop = nullptr);
// Without the mods loaded: there is a mod on whose cache folder is not in .ff7r-cleared (a few small lookups)
bool may_have_unused_copies(const Paths &p, const ModLibrary &lib);

}  // namespace CacheRefresh
}  // namespace ff7l
