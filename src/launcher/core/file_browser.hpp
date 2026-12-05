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

}  // namespace ff7l
