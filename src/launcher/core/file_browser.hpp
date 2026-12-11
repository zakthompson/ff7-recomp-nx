// file_browser.hpp: the SD listing behind the import browser (the Switch has no Storage Access Framework picker): the
// folders in a folder, then its zips and save-named files, each group sorted ignoring case.
#pragma once
#include <string>
#include <vector>

namespace ff7l {

struct BrowseEntry {
    std::string name;
    bool dir = false;
    long long size = 0;   // bytes; 0 for a folder
};
// Folders first, then .zip and PsxSaves::save_name() files. An unreadable folder gives an empty list.
std::vector<BrowseEntry> browse(const std::string &dir);

// The browser's folder moves, kept inside root (browse() itself does no confinement: Task 9's ruling). A folder is
// root + its steps, without a trailing '/'; root itself always ends in '/' ("sdmc:/"). A folder that is not under root,
// or has a "..", "." or empty step, is taken as root.
bool browse_is_root(const std::string &root, const std::string &dir);
// "..": the folder above dir, never above root
std::string browse_up(const std::string &root, const std::string &dir);
// One folder down, into dir's entry `name`; a name that is not one step ("", ".", "..", one with a '/') stays in dir
std::string browse_into(const std::string &root, const std::string &dir, const std::string &name);

}  // namespace ff7l
