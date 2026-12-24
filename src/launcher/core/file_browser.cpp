#include "file_browser.hpp"

#include <algorithm>

#include "fsutil.hpp"
#include "pace_gate.hpp"
#include "psx_saves.hpp"

namespace ff7l {

std::vector<BrowseEntry> browse(const std::string &dir) {
    std::vector<BrowseEntry> dirs, files;
    ff7mods::PaceGate gate(true);   // any folder of the card, one of thousands of files too
    for (const DirEntry &e : sorted_entries(dir, &gate)) {
        const std::string &n = e.name;
        // names starting with '.' are hidden (._card.mcr, .Trashes, .fseventsd), as PsxSaves::unzip skips them: a ruling
        // of the Task 9 review, the Java has no browser
        if (n[0] == '.') continue;
        if (e.type == 'd') {
            dirs.push_back({n, true, 0});
        } else if (e.type == 'f') {
            const std::string l = lower_ascii(n);
            const bool zip = l.size() >= 4 && l.compare(l.size() - 4, 4, ".zip") == 0;
            if (zip || PsxSaves::save_name(n)) files.push_back({n, false, (int64_t)e.size});
        }
    }
    auto by_name = [](const BrowseEntry &a, const BrowseEntry &b) { return lower_ascii(a.name) < lower_ascii(b.name); };
    std::stable_sort(dirs.begin(), dirs.end(), by_name);
    std::stable_sort(files.begin(), files.end(), by_name);
    dirs.insert(dirs.end(), files.begin(), files.end());
    return dirs;
}

namespace {
std::string with_slash(const std::string &d) { return !d.empty() && d.back() == '/' ? d : d + "/"; }

// dir as root + steps (no trailing '/'), or root (with its '/') when dir is not a plain folder under it
std::string confine(const std::string &root, const std::string &dir) {
    const std::string r = with_slash(root), d = with_slash(dir);
    if (d.compare(0, r.size(), r) != 0) return r;
    const std::string rest = d.substr(r.size());   // "a/b/" or ""
    for (size_t p = 0; p < rest.size();) {
        const size_t s = rest.find('/', p);
        const std::string step = rest.substr(p, s - p);
        if (step.empty() || step == "." || step == "..") return r;
        p = s + 1;
    }
    return rest.empty() ? r : r + rest.substr(0, rest.size() - 1);
}
}  // namespace

bool browse_is_root(const std::string &root, const std::string &dir) { return confine(root, dir) == with_slash(root); }

std::string browse_up(const std::string &root, const std::string &dir) {
    const std::string d = confine(root, dir);
    if (d == with_slash(root)) return d;
    return confine(root, d.substr(0, d.find_last_of('/')));
}

std::string browse_into(const std::string &root, const std::string &dir, const std::string &name) {
    const std::string d = confine(root, dir);
    if (name.empty() || name == "." || name == ".." || name.find('/') != std::string::npos) return d;
    return confine(root, with_slash(d) + name);
}
}  // namespace ff7l
