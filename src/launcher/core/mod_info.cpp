// mod_info.cpp: see mod_info.hpp. mod_json and read_mod_file are ff7_launcher_jni.cpp's, JNI wrappers dropped.
#include "mod_info.hpp"

#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>

#include "cache_refresh.hpp"
#include "cancel.hpp"
#include "fsutil.hpp"
#include "iro.hpp"
#include "modinfo.hpp"
#include "mods.h"

namespace ff7l {
namespace {

// JSON string body. Bytes that are not UTF-8 become U+FFFD (the upstream copy passed them through, and a strict JSON
// reader would then refuse the whole mod over one Latin-1 letter in an author's name).
std::string esc(const std::string &s) {
    std::string o;
    const size_t n = s.size();
    for (size_t i = 0; i < n;) {
        unsigned char c = (unsigned char)s[i];
        if (c >= 0x80) {
            size_t len = c >= 0xF0 && c < 0xF5 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 && c < 0xE0 ? 2 : 0;
            bool ok = len != 0 && c < 0xF5 && i + len <= n;
            for (size_t k = 1; ok && k < len; k++) ok = ((unsigned char)s[i + k] & 0xC0) == 0x80;
            if (ok && len == 3) {   // no overlong forms or surrogates
                unsigned char c1 = (unsigned char)s[i + 1];
                if ((c == 0xE0 && c1 < 0xA0) || (c == 0xED && c1 >= 0xA0)) ok = false;
            }
            if (ok && len == 4) {
                unsigned char c1 = (unsigned char)s[i + 1];
                if ((c == 0xF0 && c1 < 0x90) || (c == 0xF4 && c1 >= 0x90)) ok = false;
            }
            if (ok) { o.append(s, i, len); i += len; }
            else { o += "\xEF\xBF\xBD"; i++; }
            continue;
        }
        switch (c) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': break;
        case '\t': o += "\\t"; break;
        default:
            if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
            else o += (char)c;
        }
        i++;
    }
    return o;
}

std::string slurp(const std::string &p) {
    bool ok = false;
    std::string s = read_file(p, &ok);
    return ok ? s : std::string();
}

bool is_directory(const std::string &p, bool *exists) {
    struct stat st;
    *exists = stat(p.c_str(), &st) == 0;
    return *exists && (st.st_mode & S_IFDIR);
}

}  // namespace

std::mutex &overlay_mutex() {
    static std::mutex m;
    return m;
}

ModsCacheSyncScope::ModsCacheSyncScope(const std::atomic<bool> *cancel) : was_(ff7_mods_cache_sync(1)) {
    ff7_mods_cache_stop(&ModsCacheSyncScope::stop, const_cast<std::atomic<bool> *>(cancel));
}
ModsCacheSyncScope::~ModsCacheSyncScope() {
    ff7_mods_cache_stop(nullptr, nullptr);
    ff7_mods_cache_sync(was_);
}
int ModsCacheSyncScope::stop(void *cancel) {
    return shutdown_requested() || (cancel && static_cast<const std::atomic<bool> *>(cancel)->load());
}

std::string mod_json(const std::string &path) {
    using namespace ff7mods;
    std::string xml, err, kind;
    size_t files = 0;
    bool exists;
    const bool dir = is_directory(path, &exists);
    if (!exists) return "{\"error\":\"not found\"}";
    if (dir) {
        kind = "folder";
        xml = slurp(path + "/mod.xml");
        if (xml.empty()) xml = slurp(path + "/Mod.xml");
    } else {
        kind = "iro";
        IroArchive a;
        if (!a.open(path)) return "{\"error\":\"" + esc(a.error()) + "\"}";
        files = a.entries().size();
        std::vector<uint8_t> v;
        if (a.read("mod.xml", v)) xml.assign(v.begin(), v.end());
    }
    if (xml.size() >= 3 && (uint8_t)xml[0] == 0xEF && (uint8_t)xml[1] == 0xBB && (uint8_t)xml[2] == 0xBF) xml.erase(0, 3);
    ModInfo m;
    bool has_xml = !xml.empty();
    if (has_xml && !parse_mod_xml(xml, m, err)) return "{\"error\":\"" + esc(err) + "\"}";
    std::string j = "{\"kind\":\"" + kind + "\",\"hasModXml\":" + (has_xml ? "true" : "false") +
                    ",\"files\":" + std::to_string(files) +
                    ",\"id\":\"" + esc(m.id) + "\",\"name\":\"" + esc(m.name) + "\",\"author\":\"" + esc(m.author) +
                    "\",\"version\":\"" + esc(m.version) + "\",\"category\":\"" + esc(m.category) +
                    "\",\"description\":\"" + esc(m.description) + "\",\"link\":\"" + esc(m.link) + "\",\"options\":[";
    for (size_t i = 0; i < m.options.size(); i++) {
        const ConfigOption &o = m.options[i];
        j += std::string(i ? "," : "") + "{\"id\":\"" + esc(o.id) + "\",\"name\":\"" + esc(o.name) + "\",\"type\":\"" +
             esc(o.type) + "\",\"default\":" + std::to_string(o.default_value) + ",\"description\":\"" + esc(o.description) +
             "\",\"values\":[";
        for (size_t k = 0; k < o.values.size(); k++)
            j += std::string(k ? "," : "") + "{\"value\":" + std::to_string(o.values[k].first) + ",\"name\":\"" + esc(o.values[k].second) +
                 "\",\"preview\":\"" + esc(k < o.value_previews.size() ? o.value_previews[k] : std::string()) + "\"}";
        j += "]}";
    }
    j += "],\"ffnx\":[";
    for (size_t i = 0; i < m.ffnx_config.size(); i++) {
        std::string when;
        if (i < m.ffnx_config_when.size())
            for (const auto &w : m.ffnx_config_when[i])
                when += (when.empty() ? "" : ";") + w.first + "=" + w.second;
        j += std::string(i ? "," : "") + "{\"key\":\"" + esc(m.ffnx_config[i].first) + "\",\"value\":\"" + esc(m.ffnx_config[i].second)
           + "\",\"when\":\"" + esc(when) + "\"}";
    }
    j += "],\"requires\":[";
    for (size_t i = 0; i < m.compat_requires.size(); i++)
        j += std::string(i ? "," : "") + "{\"id\":\"" + esc(m.compat_requires[i].mod_id) + "\",\"why\":\"" + esc(m.compat_requires[i].description) + "\"}";
    j += "],\"forbids\":[";
    for (size_t i = 0; i < m.compat_forbids.size(); i++)
        j += std::string(i ? "," : "") + "{\"id\":\"" + esc(m.compat_forbids[i].mod_id) + "\",\"why\":\"" + esc(m.compat_forbids[i].description) + "\"}";
    // <OrderConstraints>: the mods this one goes above / below (7th Heaven's auto-sort)
    j += "],\"before\":[";
    for (size_t i = 0; i < m.order_before.size(); i++) j += std::string(i ? "," : "") + "\"" + esc(m.order_before[i]) + "\"";
    j += "],\"after\":[";
    for (size_t i = 0; i < m.order_after.size(); i++) j += std::string(i ? "," : "") + "\"" + esc(m.order_after[i]) + "\"";
    j += "],\"unsupported\":[";
    for (size_t i = 0; i < m.windows_code.size(); i++) j += std::string(i ? "," : "") + "\"" + esc(m.windows_code[i]) + "\"";
    j += "]}";
    return j;
}

bool read_mod_file(const std::string &mod_path, const std::string &name_in, std::vector<uint8_t> &out) {
    out.clear();
    std::string name = name_in;
    bool exists;
    if (name.empty() || name.find("..") != std::string::npos) return false;
    const bool dir = is_directory(mod_path, &exists);
    if (!exists) return false;
    std::vector<uint8_t> v;
    if (dir) {
        for (char &c : name) if (c == '\\') c = '/';
        std::string s = slurp(mod_path + "/" + name);
        v.assign(s.begin(), s.end());
    } else {
        ff7mods::IroArchive a;
        if (!a.open(mod_path) || !a.read(name, v)) return false;
    }
    if (v.empty() || v.size() > (32u << 20)) return false;
    out = std::move(v);
    return true;
}

ModOverlay::ModOverlay(const std::string &profile, const std::string &cache_dir) : lk_(overlay_mutex()) {
    ff7_mods_load(profile.c_str(), cache_dir.c_str());
}
ModOverlay::~ModOverlay() {
    ff7_mods_load(nullptr, nullptr);
    CacheRefresh::note_change();   // what the load pruned and the lookups unpacked
}
std::vector<std::string> ModOverlay::files(const std::vector<std::string> &rels) const {
    std::vector<std::string> out(rels.size());
    for (size_t i = 0; i < rels.size(); i++) {
        char buf[4096];
        const char *hit = ff7_mods_redirect(rels[i].c_str(), buf, sizeof buf);
        if (hit) out[i] = hit;
    }
    return out;
}

std::vector<std::string> mod_files(const std::string &profile, const std::string &cache_dir,
                                   const std::vector<std::string> &rels) {
    return ModOverlay(profile, cache_dir).files(rels);
}

}  // namespace ff7l
