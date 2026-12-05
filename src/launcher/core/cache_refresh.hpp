// cache_refresh.hpp: LauncherActivity.java's refreshCaches (upstream/main :2400-2448; at 562e903 :2236-2290), the mod cache's
// size and its clearing. Keyed on the kit's version string instead of Android's versionCode (M4b-R22). Every delete is under
// modcache/, cache/modfiles/ or cache/sfx/ of the app's root.
#pragma once
#include <string>

#include "mod_library.hpp"
#include "paths.hpp"
#include "settings.hpp"

namespace ff7l {
namespace CacheRefresh {

// Issue #106: caches made by an older kit or from an older copy of a mod are not reused. With "cache_refresh" on: a changed
// kit version empties modcache/, cache/modfiles/ and cache/sfx/ (and stores it in "cache_app_version", saved); a mod whose
// stamp changed since modcache.stamps (or that is new to an existing one) loses modcache/<key> and cache/modfiles/<key>.
// modcache.stamps is then rewritten: one "key<TAB>stamp" line per installed mod. Run it at Play, before the game starts.
void refresh(const Paths &p, LauncherSettings &s, const ModLibrary &lib, const std::string &kit_version);
long long cache_bytes(const Paths &p);   // modcache/ and cache/modfiles/
void clear(const Paths &p);              // "Clear the mod cache": modcache/ and cache/modfiles/
// M4b-R21: "Clear it when the game closes" is done at the launcher's next start: modcache/ emptied when
// modcache_clear_on_close is on.
void clear_on_start_if_set(const Paths &p, const LauncherSettings &s);

}  // namespace CacheRefresh
}  // namespace ff7l
