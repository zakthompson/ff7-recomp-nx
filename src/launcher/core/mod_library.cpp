// mod_library.cpp: see mod_library.hpp. The Java's line numbers are ModLibrary.java's.
#include "mod_library.hpp"

#include <algorithm>
#include <map>
#include <mutex>

#include <pugixml.hpp>

#include "cancel.hpp"
#include "fsutil.hpp"
#include "json.hpp"
#include "log.hpp"
#include "mod_trim.hpp"
#include "mod_trimmer.hpp"
#include "mod_info.hpp"
#include "profile_xml.hpp"

namespace ff7l {
namespace {

// Each mod's mod_json answer, by path, with the stamp it was read at (GitHub #57). Process-wide: the queue worker and the
// UI both read it.   (:121-144)
struct InfoCache {
    std::mutex mu;
    std::map<std::string, std::pair<std::string, std::string>> m;   // path -> (stamp, json)
};
InfoCache &cache() {
    static InfoCache c;
    return c;
}

// The mod's info JSON: from the cache when the file is unchanged, else read (slow: it opens the archive) unless
// only_cached, which gives false instead.
bool info(const std::string &path, bool only_cached, std::string *out) {
    const std::string st = ModLibrary::stamp(path);
    {
        std::lock_guard<std::mutex> lk(cache().mu);
        auto it = cache().m.find(path);
        if (it != cache().m.end() && it->second.first == st) { *out = it->second.second; return true; }
    }
    if (only_cached) return false;
    std::string json = mod_json(path);   // outside the lock: it opens the archive
    {
        std::lock_guard<std::mutex> lk(cache().mu);
        cache().m[path] = {st, json};
    }
    *out = std::move(json);
    return true;
}

bool ends_with_nocase(const std::string &s, const char *suf) {
    const size_t n = std::string(suf).size();
    return s.size() >= n && lower_ascii(s.substr(s.size() - n)) == suf;
}

// every .iro archive and folder in dir, in the folder's (sorted) order
std::vector<std::string> present_mods(const std::string &dir) {
    std::vector<std::string> out;
    for (const std::string &n : list_dir(dir))
        if (is_dir(dir + "/" + n) || ends_with_nocase(n, ".iro")) out.push_back(n);
    return out;
}

// Java's Document.getElementsByTagName(tag): every descendant element of that name, document order (case-sensitive)
void descendants(const pugi::xml_node &n, const char *tag, std::vector<pugi::xml_node> &out) {
    for (pugi::xml_node c : n.children()) {
        if (c.type() != pugi::node_element) continue;
        if (std::string(c.name()) == tag) out.push_back(c);
        descendants(c, tag, out);
    }
}

bool eq_nocase(const std::string &a, const std::string &b) { return lower_ascii(a) == lower_ascii(b); }

// Java's String.compareToIgnoreCase, for ASCII case
int cmp_nocase(const std::string &a, const std::string &b) {
    const std::string x = lower_ascii(a), y = lower_ascii(b);
    return x < y ? -1 : x > y ? 1 : 0;
}

// the options a <Mod> lists: id (lower case) -> value; one that is not a number is skipped
void read_chosen(const pugi::xml_node &mod, OptionValues &chosen) {
    std::vector<pugi::xml_node> opts;
    descendants(mod, "Option", opts);
    for (const pugi::xml_node &o : opts) {
        int v;
        if (jparse_int(o.attribute("Value").value(), &v)) chosen[lower_ascii(o.attribute("ID").value())] = v;
    }
}

// JSON accessors with org.json's optX behaviour: a missing or wrong-typed key reads as the default
std::string jstr(const nlohmann::json &j, const char *key, const std::string &def = "") {
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return def;
    if (it->is_string()) return it->get<std::string>();
    if (it->is_number() || it->is_boolean()) return it->dump();
    return def;
}
int jint(const nlohmann::json &j, const char *key) {
    auto it = j.find(key);
    if (it == j.end()) return 0;
    if (it->is_number()) return (int)it->get<double>();
    int v = 0;
    if (it->is_string() && jparse_int(it->get<std::string>(), &v)) return v;
    return 0;
}
const nlohmann::json *jarr(const nlohmann::json &j, const char *key) {
    auto it = j.find(key);
    return it != j.end() && it->is_array() ? &*it : nullptr;
}

// the first mod that is not a user interface mod, or -1
int first_content(const std::vector<Mod> &mods) {
    for (size_t i = 0; i < mods.size(); i++) if (!mods[i].is_ui()) return (int)i;
    return -1;
}

const char *const CATEGORY_ORDER[] = {"Miscellaneous", "Animations", "Battle Models", "Battle Textures",
    "Field Models", "Field Textures", "Gameplay", "Media", "Minigames", "Spell Textures", "User Interface",
    "World Models", "World Textures", "Shaders", "Unknown"};
constexpr int N_CATEGORIES = sizeof CATEGORY_ORDER / sizeof CATEGORY_ORDER[0];

}  // namespace

ModLibrary::ModLibrary(const Paths &p) : dir_(p.mods()), profiles_dir_(p.profiles()) { make_dirs(dir_); }

std::string ModLibrary::profile_path() const { return dir_ + "/profile.xml"; }

std::string ModLibrary::stamp(const std::string &path) {   // :125-132; Java's length() and lastModified() are 0 when absent
    auto ms = [](const std::string &p) { int64_t t = mtime_ms(p); return t < 0 ? 0 : t; };
    auto len = [](const std::string &p) { int64_t t = file_size(p); return t < 0 ? 0 : t; };
    if (is_dir(path)) {
        std::string x = path + "/mod.xml";
        if (!is_file(x)) x = path + "/Mod.xml";
        return "d" + std::to_string(ms(path)) + "/" + std::to_string(len(x)) + "/" + std::to_string(ms(x));
    }
    return "f" + std::to_string(len(path)) + "/" + std::to_string(ms(path));
}

void ModLibrary::warm() {   // :146-152
    for (const std::string &n : present_mods(dir_)) {
        if (shutdown_requested()) return;   // M4b-R25: on borealis' pool, which the exit joins
        std::string ignored;
        info(dir_ + "/" + n, false, &ignored);
    }
}

bool ModLibrary::load(bool only_cached) {   // :161-219
    recover_trim(dir_);   // a mod a stopped trim left at <mod>.iro.bak: back before the folder is read
    std::vector<Mod> loaded;
    std::vector<Mod> saved;   // the profile's order; a repeated path keeps its first place and its last values
    std::map<std::string, size_t> saved_at;
    if (file_size(profile_path()) >= 0) {
        bool ok = false;
        std::string text = read_file(profile_path(), &ok);
        pugi::xml_document doc;
        if (ok && doc.load_buffer(text.data(), text.size())) {
            std::vector<pugi::xml_node> list;
            descendants(doc, "Mod", list);
            for (const pugi::xml_node &e : list) {
                Mod m;
                m.file = e.attribute("Path").value();
                const std::string en = e.attribute("Enabled").value();
                m.enabled = !eq_nocase(en, "false") && en != "0";
                read_chosen(e, m.chosen);
                const std::string key = lower_ascii(m.file);
                auto it = saved_at.find(key);
                if (it != saved_at.end()) saved[it->second] = std::move(m);   // LinkedHashMap.put keeps the first slot
                else { saved_at[key] = saved.size(); saved.push_back(std::move(m)); }
            }
        } else {
            log("profile.xml unreadable, starting fresh");
        }
    }
    const std::vector<std::string> present = present_mods(dir_);
    for (Mod &m : saved) {   // saved order first
        for (const std::string &p : present)
            if (eq_nocase(p, m.file)) { m.file = p; loaded.push_back(std::move(m)); break; }
    }
    std::vector<std::string> added;   // then anything new
    for (const std::string &p : present) {
        if (saved_at.count(lower_ascii(p))) continue;
        Mod m;
        m.file = p;
        loaded.push_back(std::move(m));
        added.push_back(p);
    }
    bool complete = true;
    for (Mod &m : loaded) if (!read_info(m, only_cached)) complete = false;
    // A new user interface mod goes above the content loaded: its fonts and menu textures pair with its own hext (the
    // letter widths), so a content mod above it that ships the game's fonts too (Echo-S) would draw them with the wrong
    // widths. 7th Heaven's catalog order puts interface loaded first as well.
    for (const std::string &f : added) {
        size_t me = 0;
        while (me < loaded.size() && loaded[me].file != f) me++;
        if (me == loaded.size() || !loaded[me].is_ui()) continue;
        int at = first_content(loaded);
        if (at < 0 || (size_t)at >= me) continue;
        Mod m = std::move(loaded[me]);
        loaded.erase(loaded.begin() + me);
        loaded.insert(loaded.begin() + at, std::move(m));
    }
    ModTrimmer::lock_all(dir_, loaded);   // trimmed mods: their options are locked (#106)   (:215)
    mods = std::move(loaded);
    read_hext_status();
    return complete;
}

void ModLibrary::read_hext_status() {   // :223-260 one line per mod from the last run's hext_status.txt (TSV: mod, file,
                                        // state, data, lifted, interpreted, without effect)
    const std::string path = dir_ + "/hext_status.txt";
    if (!is_file(path)) return;
    bool ok = false;
    const std::string text = read_file(path, &ok);
    if (!ok) { log("hext_status.txt unreadable"); return; }
    std::map<std::string, std::vector<int>> sums;   // mod -> files, data, lifted, interpreted, none, problems
    size_t pos = 0;
    while (pos < text.size()) {   // BufferedReader.readLine: \n, \r or \r\n
        size_t e = text.find_first_of("\r\n", pos);
        std::string line = text.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        if (e == std::string::npos) pos = text.size();
        else pos = e + (text[e] == '\r' && e + 1 < text.size() && text[e + 1] == '\n' ? 2 : 1);
        std::vector<std::string> t;   // String.split("\t"): trailing empty pieces are dropped
        for (size_t from = 0;;) {
            size_t tab = line.find('\t', from);
            if (tab == std::string::npos) { t.push_back(line.substr(from)); break; }
            t.push_back(line.substr(from, tab - from));
            from = tab + 1;
        }
        while (!t.empty() && t.back().empty()) t.pop_back();
        if (t.size() < 7) continue;
        std::vector<int> &s = sums.try_emplace(lower_ascii(t[0]), 6, 0).first->second;
        s[0]++;
        for (int i = 0; i < 4; i++) {
            int v;
            if (jparse_int(t[3 + i], &v)) s[1 + i] += v;
        }
        if (t[2] != "applied" && t[2] != "delayed") s[5]++;
    }
    for (Mod &m : mods) {
        auto it = sums.find(lower_ascii(m.file));
        if (it == sums.end()) continue;
        const std::vector<int> &s = it->second;
        std::string b = std::to_string(s[0]) + (s[0] == 1 ? " hext patch" : " hext patches");
        std::vector<std::string> parts;
        if (s[1] > 0) parts.push_back(std::to_string(s[1]) + " data");
        if (s[2] > 0) parts.push_back(std::to_string(s[2]) + " code lifted");
        if (s[3] > 0) parts.push_back(std::to_string(s[3]) + " code interpreted");
        if (s[4] > 0) parts.push_back(std::to_string(s[4]) + " code without effect");
        if (s[5] > 0) parts.push_back(std::to_string(s[5]) + (s[5] == 1 ? " file stopped early" : " files stopped early"));
        if (!parts.empty()) {
            b += ": ";
            for (size_t i = 0; i < parts.size(); i++) b += (i ? ", " : "") + parts[i];
        }
        b += " (last run)";
        m.hext = b;
        m.hext_problem = s[4] > 0 || s[5] > 0;
    }
}

bool ModLibrary::read_info(Mod &m, bool only_cached) {   // :262-318; false if only_cached and the info is not cached
    std::string text;
    if (!info(dir_ + "/" + m.file, only_cached, &text)) { m.pending = true; return false; }
    try {
        nlohmann::json j = nlohmann::json::parse(text);
        if (!j.is_object()) throw std::runtime_error("mod info is not an object");
        auto er = j.find("error");
        if (er != j.end() && !er->is_null()) {
            m.error = jstr(j, "error");
            if (m.error.empty()) m.error = "error";   // Mod.error empty means none
            return true;
        }
        m.kind = jstr(j, "kind");
        m.name = jstr(j, "name");
        m.author = jstr(j, "author");
        m.version = jstr(j, "version");
        m.category = jstr(j, "category");
        m.description = jstr(j, "description");
        m.id = lower_ascii(jstr(j, "id"));
        if (const auto *rq = jarr(j, "requires"))
            for (const auto &e : *rq) m.requires_.emplace_back(jstr(e, "id"), jstr(e, "why"));
        if (const auto *fb = jarr(j, "forbids"))
            for (const auto &e : *fb) m.forbids.emplace_back(jstr(e, "id"), jstr(e, "why"));
        if (const auto *ob = jarr(j, "before"))
            for (const auto &e : *ob) m.order_before.push_back(lower_ascii(e.is_string() ? e.get<std::string>() : ""));
        if (const auto *oa = jarr(j, "after"))
            for (const auto &e : *oa) m.order_after.push_back(lower_ascii(e.is_string() ? e.get<std::string>() : ""));
        if (const auto *opts = jarr(j, "options"))
            for (const auto &o : *opts) {
                ModOption op;
                op.id = jstr(o, "id");
                op.name = jstr(o, "name", op.id);
                op.type = jstr(o, "type");
                op.description = jstr(o, "description");
                op.default_value = jint(o, "default");
                if (const auto *vals = jarr(o, "values"))
                    for (const auto &v : *vals) {
                        op.values.emplace_back(jint(v, "value"), jstr(v, "name"));
                        op.previews.push_back(jstr(v, "preview"));
                    }
                m.options.push_back(std::move(op));
            }
        if (const auto *un = jarr(j, "unsupported"))
            for (const auto &e : *un) m.unsupported.push_back(e.is_string() ? e.get<std::string>() : e.dump());
        if (const auto *fx = jarr(j, "ffnx"))
            for (const auto &e : *fx) m.ffnx.push_back({jstr(e, "key"), jstr(e, "value"), jstr(e, "when")});
    } catch (const std::exception &ex) {
        m.error = ex.what();
        if (m.error.empty()) m.error = "unreadable mod info";
    }
    return true;
}

const Mod *ModLibrary::by_file(const std::string &file) const {
    for (const Mod &m : mods) if (eq_nocase(m.file, file)) return &m;
    return nullptr;
}

std::string ModLibrary::title_of(const std::string &file) const {
    const Mod *m = by_file(file);
    return m ? m->title() : file;
}

bool ModLibrary::interface_first() {   // :341
    std::vector<Mod> ui, rest;
    for (const Mod &m : mods) (m.is_ui() ? ui : rest).push_back(m);
    bool same = true;
    std::vector<Mod> now = ui;
    now.insert(now.end(), rest.begin(), rest.end());
    for (size_t i = 0; i < now.size(); i++) if (now[i].file != mods[i].file) same = false;
    if (same) return false;
    mods = std::move(now);
    return true;
}

void ModLibrary::move(size_t from, size_t to) {   // :351
    if (from >= mods.size() || to >= mods.size()) return;
    Mod m = std::move(mods[from]);
    mods.erase(mods.begin() + from);
    mods.insert(mods.begin() + to, std::move(m));
}

int ModLibrary::category_rank(const std::string &category) {   // :358-360
    const std::string c = lower_ascii(jtrim(category));
    for (int i = 0; i < N_CATEGORIES; i++)
        if (lower_ascii(CATEGORY_ORDER[i]) == c) return i;
    return N_CATEGORIES - 1;
}

bool ModLibrary::auto_sort(const std::function<std::string(const Mod &)> &catalog_category) {   // :373-402
    auto cat = [&](const Mod &m) {
        std::string c = m.category;
        if (jtrim(c).empty() && catalog_category) c = catalog_category(m);
        return c;
    };
    std::vector<size_t> sorted(mods.size());   // indices into mods: the Java moves the same Mod objects
    for (size_t i = 0; i < sorted.size(); i++) sorted[i] = i;
    std::stable_sort(sorted.begin(), sorted.end(), [&](size_t a, size_t b) {
        int c = category_rank(cat(mods[a])) - category_rank(cat(mods[b]));
        if (c != 0) return c < 0;
        return cmp_nocase(mods[a].title(), mods[b].title()) < 0;
    });
    auto index_of = [&](const std::vector<size_t> &l, size_t m) {
        return (int)(std::find(l.begin(), l.end(), m) - l.begin());
    };
    auto index_of_id = [&](const std::string &id) {
        for (size_t i = 0; i < sorted.size(); i++) if (eq_nocase(id, mods[sorted[i]].id)) return (int)i;
        return -1;
    };
    const std::vector<size_t> snapshot = sorted;
    for (size_t mi : snapshot) {
        const Mod &m = mods[mi];
        if (m.id.empty()) continue;
        for (const std::string &after : m.order_after) {
            int other = index_of_id(after), me = index_of(sorted, mi);
            if (other < 0 || other <= me) continue;
            sorted.erase(sorted.begin() + me);
            sorted.insert(sorted.begin() + other, mi);   // the other shifted up one: m lands below it
        }
        for (const std::string &before : m.order_before) {
            int other = index_of_id(before), me = index_of(sorted, mi);
            if (other < 0 || other >= me) continue;
            sorted.erase(sorted.begin() + me);
            sorted.insert(sorted.begin() + other, mi);   // m lands just above it
        }
    }
    bool same = true;
    for (size_t i = 0; i < sorted.size(); i++) if (sorted[i] != i) same = false;
    if (same) return false;
    std::vector<Mod> now;
    now.reserve(mods.size());
    for (size_t i : sorted) now.push_back(std::move(mods[i]));
    mods = std::move(now);
    return true;
}

int ModLibrary::enabled_count() const {
    int n = 0;
    for (const Mod &m : mods) if (m.enabled && m.error.empty()) n++;
    return n;
}

bool ModLibrary::save(std::string *err) {   // write profile.xml (atomic: a half-written profile would drop every mod) and
                                            // the active profile's own copy
    return write_mods(profile_path(), language, mods, err) && save_active_profile(err);
}

// ------------------------------------------------------------------ profiles (2.0)

std::string ModLibrary::active_profile() const {   // :456
    bool ok = false;
    std::string n = jtrim(read_file(profiles_dir_ + "/active.txt", &ok));
    return ok && !n.empty() ? n : DEFAULT_PROFILE;
}

bool ModLibrary::set_active(const std::string &name, std::string *err) const {
    return write_atomic(profiles_dir_ + "/active.txt", name + "\n", err);
}

// :465-469. Java's [^\p{L}\p{N} _.()\[\]-] -> "_" keeps letters and digits; this port keeps every byte >= 0x80 (UTF-8
// letters) and ASCII letters, digits and " _.()[]-". Java also replaces non-letter Unicode symbols (a tick, an emoji);
// this port keeps those.
std::string ModLibrary::profile_file(const std::string &name) const {
    std::string f;
    for (unsigned char c : name) {
        const bool keep = c >= 0x80 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                          c == ' ' || c == '_' || c == '.' || c == '(' || c == ')' || c == '[' || c == ']' || c == '-';
        f += keep ? (char)c : '_';
    }
    f = jtrim(f);
    if (f.empty() || f[0] == '.') f = "_" + f;
    return profiles_dir_ + "/" + f + ".xml";
}

std::string ModLibrary::tidy_profile_name(const std::string &typed) {
    std::string n;
    for (char c : jtrim(typed)) {   // trim().replaceAll("\\s+", " ")
        const bool sp = c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
        if (sp) { if (!n.empty() && n.back() != ' ') n += ' '; }
        else n += c;
    }
    // U4 (Task 15 Minor 9): substring(0, 40) counts UTF-16 units, so a character is one unit and one past U+FFFF two;
    // the cut falls between characters, never inside a UTF-8 sequence (nor a pair: a character that would pass 40 goes)
    size_t i = 0, units = 0;
    while (i < n.size()) {
        const unsigned char c = (unsigned char)n[i];
        const size_t len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
        size_t end = i + 1;   // the lead byte, then the continuation bytes that are there (a bad sequence is cut short)
        while (end < n.size() && end < i + len && ((unsigned char)n[end] & 0xC0) == 0x80) end++;
        const size_t u = len == 4 ? 2 : 1;
        if (units + u > PROFILE_NAME_MAX) break;
        units += u;
        i = end;
    }
    if (i < n.size()) n = jtrim(n.substr(0, i));
    return n;
}

std::vector<std::string> ModLibrary::profile_names() const {
    std::vector<std::string> out;
    auto has = [&](const std::string &s) {
        for (const std::string &x : out) if (eq_nocase(x, s)) return true;
        return false;
    };
    for (const std::string &fn : list_dir(profiles_dir_)) {
        if (fn.size() < 4 || fn.compare(fn.size() - 4, 4, ".xml") != 0) continue;
        bool ok = false;
        std::string text = read_file(profiles_dir_ + "/" + fn, &ok);
        pugi::xml_document doc;
        if (!ok || !doc.load_buffer(text.data(), text.size())) continue;
        std::string n = doc.document_element().attribute("Name").value();
        if (!n.empty() && !has(n)) out.push_back(n);
    }
    const std::string a = active_profile();
    if (!has(a)) out.push_back(a);
    std::stable_sort(out.begin(), out.end(), [](const std::string &x, const std::string &y) { return cmp_nocase(x, y) < 0; });
    return out;
}

std::vector<ProfileEntry> ModLibrary::read_profile(const std::string &path) {
    std::vector<ProfileEntry> out;
    if (!is_file(path)) return out;
    bool ok = false;
    std::string text = read_file(path, &ok);
    pugi::xml_document doc;
    if (!ok || !doc.load_buffer(text.data(), text.size())) {
        log("profile %s unreadable", path.c_str());
        return out;
    }
    std::vector<pugi::xml_node> list;
    descendants(doc, "Mod", list);
    for (const pugi::xml_node &e : list) {
        ProfileEntry x;
        x.path = e.attribute("Path").value();
        x.id = lower_ascii(e.attribute("ID").value());
        x.name = e.attribute("Name").value();
        x.enabled = eq_nocase(e.attribute("Enabled").value(), "true");
        read_chosen(e, x.chosen);
        if (!x.path.empty() || !x.id.empty()) out.push_back(std::move(x));
    }
    return out;
}

bool ModLibrary::write_profile(const std::string &name, const std::vector<ProfileEntry> &entries, std::string *err) const {
    std::string w = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<Profile Name=\"" + xml_escape(name) + "\">\n";
    for (const ProfileEntry &e : entries) {
        w += "  <Mod";
        if (!e.path.empty()) w += " Path=\"" + xml_escape(e.path) + "\"";
        if (!e.id.empty()) w += " ID=\"" + xml_escape(e.id) + "\"";
        if (!e.name.empty()) w += " Name=\"" + xml_escape(e.name) + "\"";
        w += std::string(" Enabled=\"") + (e.enabled ? "true" : "false") + "\"";
        if (e.chosen.empty()) { w += "/>\n"; continue; }
        w += ">\n";
        for (const auto &o : e.chosen)
            w += "    <Option ID=\"" + xml_escape(o.first) + "\" Value=\"" + std::to_string(o.second) + "\"/>\n";
        w += "  </Mod>\n";
    }
    w += "</Profile>\n";
    return write_atomic(profile_file(name), w, err);
}

namespace {
ProfileEntry entry_of(const Mod &m) {
    ProfileEntry e;
    e.path = m.file;
    e.enabled = m.enabled;
    e.chosen = m.chosen;
    return e;
}

int index_of_entry(const std::vector<ProfileEntry> &l, const ProfileEntry &e) {
    for (size_t i = 0; i < l.size(); i++) {
        const ProfileEntry &x = l[i];
        if (!e.path.empty() ? eq_nocase(e.path, x.path) : (x.waiting() && eq_nocase(e.id, x.id))) return (int)i;
    }
    return -1;
}
}  // namespace

bool ModLibrary::save_active_profile(std::string *err) {   // :565-584
    const std::string name = active_profile();
    std::vector<ProfileEntry> old = read_profile(profile_file(name));
    std::vector<ProfileEntry> now;
    for (const Mod &m : mods) now.push_back(entry_of(m));
    for (size_t i = 0; i < old.size(); i++) {
        const ProfileEntry &w = old[i];
        if (!w.waiting()) continue;
        size_t at = 0;
        for (int k = (int)i - 1; k >= 0; k--) {
            int idx = index_of_entry(now, old[k]);
            if (idx >= 0) { at = idx + 1; break; }
        }
        now.insert(now.begin() + at, w);
    }
    return write_profile(name, now, err);
}

std::vector<ProfileEntry> ModLibrary::waiting_for(const std::string &name) const {
    std::vector<ProfileEntry> out;
    for (ProfileEntry &e : read_profile(profile_file(name))) if (e.waiting()) out.push_back(std::move(e));
    return out;
}

// Puts the list in a profile's order, states and options. A waiting entry whose mod is installed now (id_to_file: catalog
// id -> file, may be empty) takes its place and is written back with its file. Mods the profile never had go last, off.
bool ModLibrary::apply(const std::string &name, std::vector<ProfileEntry> entries,
                       const std::function<std::string(const std::string &)> &id_to_file, std::string *err) {
    std::vector<Mod> rest = std::move(mods), placed;
    bool resolved = false;
    for (ProfileEntry &e : entries) {
        std::string file = e.path;
        if (e.waiting() && id_to_file && !e.id.empty()) {
            std::string f = id_to_file(e.id);
            if (!f.empty()) file = f;
        }
        if (file.empty()) continue;
        size_t at = 0;
        while (at < rest.size() && !eq_nocase(rest[at].file, file)) at++;
        if (at == rest.size()) continue;
        Mod m = std::move(rest[at]);
        rest.erase(rest.begin() + at);
        const bool was_waiting = e.waiting();
        if (was_waiting) { e.path = m.file; resolved = true; }
        m.enabled = e.enabled;
        // a setup that sets no options leaves the mod's own; a saved profile has them all
        if (!was_waiting || !e.chosen.empty()) m.chosen = e.chosen;
        if (m.locked) m.lock(m.locked);   // trimmed: its options can't change (#106)   (:620)
        placed.push_back(std::move(m));
    }
    for (Mod &m : rest) { m.enabled = false; placed.push_back(std::move(m)); }
    mods = std::move(placed);
    return !resolved || write_profile(name, entries, err);
}

bool ModLibrary::switch_profile(const std::string &name, const std::function<std::string(const std::string &)> &id_to_file,
                                std::string *err) {
    return save_active_profile(err) && set_active(name, err) && apply(name, read_profile(profile_file(name)), id_to_file, err) &&
           save(err);
}

bool ModLibrary::new_profile(const std::string &name, bool copy, std::string *err) {
    if (!save_active_profile(err)) return false;
    std::vector<ProfileEntry> es = copy ? read_profile(profile_file(active_profile())) : std::vector<ProfileEntry>();
    if (!copy)
        for (const Mod &m : mods) { ProfileEntry e = entry_of(m); e.enabled = false; es.push_back(std::move(e)); }
    return write_profile(name, es, err) && set_active(name, err) && apply(name, es, nullptr, err) && save(err);
}

bool ModLibrary::rename_profile(const std::string &from, const std::string &to, std::string *err) {
    const bool active = eq_nocase(from, active_profile());
    if (active && !save_active_profile(err)) return false;
    const std::string old = profile_file(from);
    if (!write_profile(to, read_profile(old), err)) return false;
    // (the SD card's file system ignores case: renaming "a" to "A" must not delete what was just written)
    if (lower_ascii(old) != lower_ascii(profile_file(to))) remove_tree(old);
    return !active || set_active(to, err);
}

bool ModLibrary::delete_profile(const std::string &name, std::string *err) {
    if (eq_nocase(name, active_profile())) {
        if (err) *err = "the active profile cannot be deleted";
        return false;
    }
    if (!remove_tree(profile_file(name))) {
        if (err) *err = "cannot delete " + profile_file(name);
        return false;
    }
    return true;
}

void ModLibrary::enable_new(const std::string &file) {   // LauncherActivity.java:1533-1537
    load();
    for (Mod &m : mods) if (eq_nocase(m.file, file)) m.enabled = true;
    std::string err;
    if (!save(&err)) log("enable_new: %s", err.c_str());
}

}  // namespace ff7l
