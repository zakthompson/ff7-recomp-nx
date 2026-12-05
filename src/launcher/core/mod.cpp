// mod.cpp: ff7l::Mod's rules (ModLibrary.java:55, :82-100).
#include "mod.hpp"

#include <cerrno>
#include <cstdlib>

#include "fsutil.hpp"

namespace ff7l {

bool Mod::is_ui() const {   // :55 error == null && category != null && category.trim().equalsIgnoreCase("User Interface")
    return error.empty() && lower_ascii(jtrim(category)) == "user interface";
}

std::string Mod::title() const { return !name.empty() ? name : file; }   // :82

int Mod::value(const ModOption &o) const {   // :83-86
    auto it = chosen.find(lower_ascii(o.id));
    return it != chosen.end() ? it->second : o.default_value;
}

bool Mod::options_match(const std::string &when) const {   // :87-100
    if (when.empty()) return true;
    // Java's split(";"): empty pieces kept, trailing empty ones dropped
    std::vector<std::string> parts;
    size_t from = 0;
    for (;;) {
        size_t semi = when.find(';', from);
        if (semi == std::string::npos) { parts.push_back(when.substr(from)); break; }
        parts.push_back(when.substr(from, semi - from));
        from = semi + 1;
    }
    while (!parts.empty() && parts.back().empty()) parts.pop_back();
    for (const std::string &c : parts) {
        size_t eq = c.find('=');
        if (eq == std::string::npos || eq == 0) continue;   // eq <= 0
        std::string id = jtrim(c.substr(0, eq)), want = jtrim(c.substr(eq + 1));
        const ModOption *found = nullptr;
        for (const ModOption &o : options)
            if (lower_ascii(o.id) == lower_ascii(id)) found = &o;   // the last one, as the Java's loop
        if (!found) return false;
        int w;
        if (!jparse_int(want, &w)) return false;
        if (value(*found) != w) return false;
    }
    return true;
}

}  // namespace ff7l
