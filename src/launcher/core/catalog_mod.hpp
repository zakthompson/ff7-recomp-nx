// catalog_mod.hpp: the catalog's mod record (ModCatalog.java:53-61) and what ConflictChecker asks of the catalog. Task 6
// fills these in from the catalogs.
#pragma once
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace ff7l {

struct CatalogMod {   // ModCatalog.java:53-61
    std::string id, name, author, category, description, info_link, catalog;
    std::vector<std::string> tags, links;
    std::vector<std::pair<std::string, std::string>> requirements;   // [ModID, Description]
    std::string version_text, release_date, release_notes, preview;
    double version = 0, meta_version = 0;
    long long size_kb = 0;
};

// What ConflictChecker asks of ModCatalog. A null function answers "nothing".
struct CatalogView {
    std::function<const CatalogMod *(const std::string &id)> by_id;              // ModCatalog.byId
    std::function<const CatalogMod *(const std::string &file)> installed_by_file; // the catalog mod installed as that file
    // optionNeeds (ConflictChecker.java:203-255) walks every catalog mod and asks where it is installed
    std::function<std::vector<const CatalogMod *>()> all;                         // ModCatalog.mods
    std::function<std::string(const std::string &id)> installed_file;             // installedOf(m).file, "" = not installed
};

}  // namespace ff7l
