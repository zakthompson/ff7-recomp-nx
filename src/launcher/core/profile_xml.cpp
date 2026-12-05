// profile_xml.cpp: see profile_xml.hpp.
#include "profile_xml.hpp"

#include "fsutil.hpp"

namespace ff7l {

std::string xml_escape(const std::string &s) {   // ModLibrary.java:704, in the Java's order (& first)
    std::string o;
    for (char c : s) {
        switch (c) {
        case '&': o += "&amp;"; break;
        case '"': o += "&quot;"; break;
        case '<': o += "&lt;"; break;
        case '>': o += "&gt;"; break;
        default: o += c;
        }
    }
    return o;
}

bool write_mods(const std::string &profile_path, const std::string &language, const std::vector<Mod> &mods,
                std::string *err) {   // :425-440
    std::string w = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<Profile Language=\"" + xml_escape(language) + "\">\n";
    for (const Mod &m : mods) {
        w += "  <Mod Path=\"" + xml_escape(m.file) + "\" Enabled=\"" + (m.enabled ? "true" : "false") + "\"";
        if (m.chosen.empty()) { w += "/>\n"; continue; }
        w += ">\n";
        for (const auto &e : m.chosen)
            w += "    <Option ID=\"" + xml_escape(e.first) + "\" Value=\"" + std::to_string(e.second) + "\"/>\n";
        w += "  </Mod>\n";
    }
    w += "</Profile>\n";
    return write_atomic(profile_path, w, err);
}
}  // namespace ff7l
