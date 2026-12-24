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
// meanwhile. A mod's folder is first moved aside in one rename (modcache/.ff7r-removed-<n>, FF7_MODS_CACHE_ASIDE) and
// deleted from there; the next refresh deletes what a stop left of it. Where it cannot be moved it is emptied in its place,
// marked as nobody's (FF7_MODS_STALE_STAMP), and only the exit stops that. A clear of the whole cache works in place: of
// each folder .ff7r-prepared goes first and .ff7r-stamp last, so what a stop leaves is still known for the copy it is from.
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
// First it deletes what an earlier stop left set aside. Stopped, each step not finished is done again at the next one.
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
bool has_set_aside(const Paths &p);
bool remove_set_aside(const Paths &p, const Stop &stop = nullptr);   // false: stopped (the next Play goes on)
// modcache/<key> and cache/modfiles/<key> (cache_name), moved aside and deleted. False: stopped (the next Play goes on)
bool remove_mod_cache(const Paths &p, const std::string &key, const Stop &stop = nullptr);

}  // namespace CacheRefresh
}  // namespace ff7l
