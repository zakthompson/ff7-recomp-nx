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
void refresh(const Paths &p, LauncherSettings &s, const ModLibrary &lib, const std::string &kit_version,
             const std::function<void(const std::string &)> &status = nullptr);
constexpr int kDeleteBurstMs = 20;
constexpr int kDeletePauseMs = 5;
constexpr unsigned long long kDeleteLogEvery = 5000;   // a "launcher: removing <path>: N entries, ..." line every so many
long long cache_bytes(const Paths &p);   // modcache/ and cache/modfiles/
void clear(const Paths &p);              // "Clear the mod cache": modcache/ and cache/modfiles/
// M4b-R21: "Clear it when the game closes" is done at the launcher's next start: modcache/ emptied when
// modcache_clear_on_close is on.
void clear_on_start_if_set(const Paths &p, const LauncherSettings &s);

}  // namespace CacheRefresh
}  // namespace ff7l
