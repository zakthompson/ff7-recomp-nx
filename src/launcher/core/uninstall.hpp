// uninstall.hpp: removing a mod from the launcher (LauncherActivity.java removeMod :824-840 and uninstall :1539-1555)
// with everything kept for it: its file or folder in mods/, its mod cache, the catalog's record of it, its profile line.
#pragma once
#include <string>

#include "paths.hpp"

namespace ff7l {

class ModLibrary;
class ModCatalog;

// A mod's folder in the mod cache, as mods.cpp names it: its file name in ASCII lower case, '/', '\' and ':' as '_';
// "", "." and ".." are "_"   (LauncherActivity.java:2150 cacheName)
std::string cache_name(const std::string &file);

// Takes away mods/<file> (an .iro or a folder), modcache/<cache_name(file)> and cache/modfiles/<cache_name(file)>, drops
// file's catalog_installed.json entry, then re-reads the library and saves it (the profile loses the mod's line). A
// file with a '/' or that is "", "." or ".." is refused (:825). Its trimmed.json entry goes too (ModTrimmer::forget), after the mod is gone.
// Quick, for the UI thread: the mod and its cache folders are only moved aside (CacheRefresh::set_aside), and the caller
// then deletes them on the pool (CacheRefresh::remove_set_aside); what is not deleted then goes at the next Play. One that
// cannot be moved is deleted here.
// false with *err when refused, when the mod could not be deleted, or when the profile could not be saved.
bool uninstall(const Paths &p, ModLibrary &lib, ModCatalog &cat, const std::string &file, std::string *err);

}  // namespace ff7l
