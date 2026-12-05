#include "file_browser.hpp"

#include <algorithm>

#include "fsutil.hpp"
#include "psx_saves.hpp"

namespace ff7l {

std::vector<BrowseEntry> browse(const std::string &dir) {
    std::vector<BrowseEntry> dirs, files;
    const std::string base = !dir.empty() && dir.back() == '/' ? dir : dir + "/";   // no "sdmc://x"
    for (const std::string &n : list_dir(dir)) {
        // names starting with '.' are hidden (._card.mcr, .Trashes, .fseventsd), as PsxSaves::unzip skips them: a ruling
        // of the Task 9 review, the Java has no browser
        if (n[0] == '.') continue;
        const std::string p = base + n;
        if (is_dir(p)) {
            dirs.push_back({n, true, 0});
        } else if (is_file(p)) {
            const std::string l = lower_ascii(n);
            const bool zip = l.size() >= 4 && l.compare(l.size() - 4, 4, ".zip") == 0;
            if (zip || PsxSaves::save_name(n)) files.push_back({n, false, file_size(p)});
        }
    }
    auto by_name = [](const BrowseEntry &a, const BrowseEntry &b) { return lower_ascii(a.name) < lower_ascii(b.name); };
    std::stable_sort(dirs.begin(), dirs.end(), by_name);
    std::stable_sort(files.begin(), files.end(), by_name);
    dirs.insert(dirs.end(), files.begin(), files.end());
    return dirs;
}

}  // namespace ff7l
