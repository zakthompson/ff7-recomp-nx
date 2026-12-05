// mod_catalog.cpp: ModCatalog.java, line for line where it matters. XML is pugixml, JSON is nlohmann (M4b-R6), every
// write is write_atomic (M4b-R19).
#include "mod_catalog.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <pugixml.hpp>

#include "fsutil.hpp"
#include "json.hpp"
#include "log.hpp"

namespace ff7l {
namespace {

constexpr size_t MAX_CATALOG_BYTES = 16u * 1024 * 1024;   // a bigger body is not a catalog

using Json = nlohmann::json;

std::string replace_all(std::string s, const std::string &from, const std::string &to) {
    size_t at = 0;
    while ((at = s.find(from, at)) != std::string::npos) { s.replace(at, from.size(), to); at += to.size(); }
    return s;
}
bool starts(const std::string &s, const char *p) { return s.compare(0, std::char_traits<char>::length(p), p) == 0; }

// ModDownloader.safe (:459-462): path-hostile characters and controls to '_', trimmed, "mod" if empty, at most 80 chars
std::string safe_name(const std::string &s) {
    std::string t;
    for (unsigned char c : s) t += (c < 32 || c == 127 || std::string("\\/:*?\"<>|").find((char)c) != std::string::npos) ? '_' : (char)c;
    t = jtrim(t);
    if (t.empty()) return "mod";
    if (t.size() > 80) {
        size_t n = 80;
        while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) n--;   // not in the middle of a UTF-8 sequence
        t.resize(n);
    }
    return t;
}

std::string host_of(const std::string &url) {   // new URL(url).getHost()
    size_t a = url.find("://");
    if (a == std::string::npos) return "Catalog";
    std::string rest = url.substr(a + 3);
    rest = rest.substr(0, rest.find_first_of("/?#"));
    size_t at = rest.rfind('@');
    if (at != std::string::npos) rest = rest.substr(at + 1);
    if (!rest.empty() && rest[0] != '[') rest = rest.substr(0, rest.find(':'));
    return rest.empty() ? "Catalog" : rest;
}

// Element.getTextContent(): every text node below, in order. Iterative (pugi's tree walker): the XML is remote, and a deeply
// nested body must not run the small thread stacks out.
struct TextWalker : pugi::xml_tree_walker {
    std::string text;
    bool for_each(pugi::xml_node &n) override {
        if (n.type() == pugi::node_pcdata || n.type() == pugi::node_cdata) text += n.value();
        return true;
    }
};
std::string text_of(pugi::xml_node n) {
    TextWalker w;
    n.traverse(w);
    return jtrim(w.text);
}
std::string child_text(const pugi::xml_node &e, const char *name) {
    pugi::xml_node c = e.child(name);
    return c ? text_of(c) : std::string();
}

// getElementsByTagName("Mod") whose parent is <Mods> (Requirement etc. hold <ModID>, not <Mod>), in document order
struct ModWalker : pugi::xml_tree_walker {
    std::vector<pugi::xml_node> found;
    bool for_each(pugi::xml_node &n) override {
        if (n.type() == pugi::node_element && std::string(n.name()) == "Mod" && std::string(n.parent().name()) == "Mods")
            found.push_back(n);
        return true;
    }
};

std::string jstr(const Json &o, const char *key) {
    auto it = o.find(key);
    return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
}
long long jnum(const Json &o, const char *key) {
    auto it = o.find(key);
    if (it == o.end() || !it->is_number()) return 0;
    if (it->is_number_integer()) return it->get<long long>();
    const double d = it->get<double>();
    return std::isfinite(d) && std::fabs(d) < 9e18 ? (long long)d : 0;   // a double outside the range: not a valid cast
}

bool ieq(const std::string &a, const std::string &b) { return lower_ascii(a) == lower_ascii(b); }

}  // namespace

std::string resolve_link(const std::string &link) {
    const std::string l = jtrim(link);
    const std::string lower = lower_ascii(l);
    if (starts(lower, "http://") || starts(lower, "https://")) return replace_all(l, " ", "%20");
    if (starts(lower, "iros://url/")) {
        const std::string rest = l.substr(11);
        const std::string rl = lower_ascii(rest);
        std::string u;
        if (starts(rl, "http://") || starts(rl, "https://")) u = rest;
        else if (starts(rl, "http$") || starts(rl, "https$")) {
            const size_t d = rest.find('$');
            u = rest.substr(0, d) + "://" + rest.substr(d + 1);
        } else u = "https://" + rest;
        return replace_all(replace_all(replace_all(replace_all(u, " ", "%20"), "[", "%5B"), "]", "%5D"), "&amp;", "&");
    }
    if (starts(lower, "iros://gdrive/")) return "https://docs.google.com/uc?id=" + l.substr(14) + "&export=download";
    return std::string();
}

const std::vector<Subscription> &ModCatalog::defaults() {
    static const std::vector<Subscription> d = [] {
        std::vector<Subscription> v;
        for (const char *n : {"Qhimm Catalog", "Sega Catalog"}) {
            Subscription s;
            s.name = n;
            s.url = std::string("iros://Url/https$github.com/tsunamods-codes/7th-Heaven-Catalogs/releases/download/canary/") +
                    (n[0] == 'Q' ? "qhimm.xml" : "sega.xml");
            v.push_back(s);
        }
        return v;
    }();
    return d;
}

const std::vector<std::string> &ModCatalog::categories() {
    static const std::vector<std::string> c = {
        "Miscellaneous", "Animations", "Battle Models", "Battle Textures", "Field Models", "Field Textures", "Gameplay",
        "Media", "Minigames", "Spell Textures", "User Interface", "World Models", "World Textures", "Shaders"};
    return c;
}

ModCatalog::ModCatalog(const Paths &p, Fetcher fetch) : p_(p), fetch_(std::move(fetch)) {
    make_dirs(p_.catalogs());
    load_subs();
    load_installed();
}

std::string ModCatalog::subs_path() const { return p_.catalogs() + "/subscriptions.json"; }
std::string ModCatalog::installed_path() const { return p_.mods() + "/catalog_installed.json"; }
std::string ModCatalog::cache_path(const Subscription &s) const { return p_.catalogs() + "/" + cache_name(s.name); }

// ---- subscriptions ----------------------------------------------------------------------------------------------------

void ModCatalog::load_subs() {
    subs.clear();
    if (is_file(subs_path())) {
        bool ok = false;
        const std::string txt = read_file(subs_path(), &ok);
        Json a = ok ? Json::parse(txt, nullptr, false) : Json();
        if (!a.is_array()) log("launcher: subscriptions.json unreadable");
        else for (const Json &o : a) {
            if (!o.is_object()) { log("launcher: subscriptions.json unreadable (entry is not an object)"); break; }
            Subscription s;
            s.name = jstr(o, "name");
            s.url = jstr(o, "url");
            s.last_check = jnum(o, "lastCheck");
            s.error = jstr(o, "error");
            s.count = (int)jnum(o, "count");
            subs.push_back(s);
        }
    }
    // the defaults are always there, at their built-in address (as 7th Heaven does)
    for (const Subscription &d : defaults()) {
        Subscription *found = nullptr;
        for (Subscription &s : subs) if (ieq(s.name, d.name)) found = &s;
        if (!found) { subs.emplace_back(); found = &subs.back(); found->name = d.name; }
        found->url = d.url;
    }
}

bool ModCatalog::save_subs(std::string *err) {
    Json a = Json::array();
    for (const Subscription &s : subs) {
        Json o = {{"name", s.name}, {"url", s.url}, {"lastCheck", s.last_check}, {"count", s.count}};
        if (!s.error.empty()) o["error"] = s.error;
        a.push_back(o);
    }
    std::string e;
    if (write_atomic(subs_path(), a.dump(2), &e)) return true;
    log("launcher: cannot save subscriptions.json: %s", e.c_str());
    if (err) *err = e;
    return false;
}

std::string ModCatalog::add_subscription(const std::string &link, const std::string &name) {
    const std::string url = resolve_link(link);
    if (url.empty()) return "not a catalog link (iros://Url/... or https://...)";
    for (const Subscription &s : subs) if (url == resolve_link(s.url)) return "already subscribed: " + s.name;
    Subscription s;
    s.name = jtrim(name).empty() ? host_of(url) : jtrim(name);
    s.url = jtrim(link);
    subs.push_back(s);
    save_subs(nullptr);
    return std::string();
}

bool ModCatalog::remove_subscription(const std::string &link) {
    const std::string want = resolve_link(link);
    for (size_t i = 0; i < subs.size(); i++) {
        const Subscription &s = subs[i];
        if (!(s.url == link || (!want.empty() && want == resolve_link(s.url)))) continue;
        for (const Subscription &d : defaults()) if (ieq(d.name, s.name)) return false;   // a default stays
        remove_tree(cache_path(s));
        subs.erase(subs.begin() + (long)i);
        save_subs(nullptr);
        return true;
    }
    return false;
}

// ---- refresh and parse ------------------------------------------------------------------------------------------------

std::string ModCatalog::refresh(bool force, long long now) {
    std::string problems;
    auto problem = [&](const Subscription &s) {
        if (!problems.empty()) problems += '\n';
        problems += s.name + ": " + s.error;
        log("launcher: catalog problem: %s: %s", s.name.c_str(), s.error.c_str());
    };
    for (Subscription &s : subs) {
        const std::string cache = cache_path(s);
        if (!force && is_file(cache) && now - s.last_check < 24LL * 3600 * 1000) continue;
        std::string err;
        const std::string url = resolve_link(s.url);
        std::string xml;
        std::vector<CatalogMod> check;
        if (url.empty()) err = "not a downloadable link";
        else if (!fetch_ || !fetch_(url, xml, &err)) { if (err.empty()) err = "download failed"; }
        else if (!parse(xml, s.name, check, &err)) {}                 // checked before the cache is replaced
        else if (std::string we; !write_atomic(cache, xml, &we)) {   // .part, then a rename
            err = "cannot write the cache" + (we.empty() ? std::string() : ": " + we);
            log("launcher: cannot write the catalog cache %s: %s", cache.c_str(), we.c_str());
        }
        else { s.last_check = now; s.error.clear(); continue; }
        s.error = err;
        problem(s);
    }
    rebuild();
    save_subs(nullptr);
    log("launcher: catalog refresh: %zu catalogs, %zu mods", subs.size(), mods.size());
    return problems;
}

void ModCatalog::rebuild() {
    std::vector<CatalogMod> merged;
    std::map<std::string, size_t> at;   // lower id -> index in merged (insertion order kept, as the LinkedHashMap)
    for (Subscription &s : subs) {
        const std::string cache = cache_path(s);
        if (!is_file(cache)) continue;
        std::vector<CatalogMod> list;
        std::string err;
        bool ok = false;
        const std::string xml = read_file(cache, &ok);
        if (!ok || !parse(xml, s.name, list, &err)) { s.error = "cached catalog unreadable: " + err; continue; }
        s.count = (int)list.size();
        for (CatalogMod &m : list) {
            const std::string k = lower_ascii(m.id);
            auto it = at.find(k);
            if (it == at.end()) { at[k] = merged.size(); merged.push_back(std::move(m)); }
            else {
                const CatalogMod &had = merged[it->second];
                if (m.version > had.version || (m.version == had.version && m.meta_version > had.meta_version))
                    merged[it->second] = std::move(m);
            }
        }
    }
    std::stable_sort(merged.begin(), merged.end(), [](const CatalogMod &a, const CatalogMod &b) {
        return lower_ascii(a.name) < lower_ascii(b.name);   // compareToIgnoreCase
    });
    mods = std::move(merged);
}

bool ModCatalog::parse(const std::string &xml, const std::string &catalog, std::vector<CatalogMod> &out, std::string *err) {
    if (xml.size() > MAX_CATALOG_BYTES) { if (err) *err = "catalog is over 16 MB"; return false; }
    pugi::xml_document doc;
    pugi::xml_parse_result r = doc.load_buffer(xml.data(), xml.size());
    if (!r) { if (err) *err = std::string("catalog is not valid XML: ") + r.description(); return false; }
    const pugi::xml_node root = doc.document_element();
    if (std::string(root.name()) != "Catalog") { if (err) *err = "not a 7th Heaven catalog"; return false; }
    ModWalker walker;
    doc.traverse(walker);
    for (const pugi::xml_node &e : walker.found) {
        CatalogMod m;
        m.id = child_text(e, "ID");
        if (m.id.empty()) continue;
        m.name = child_text(e, "Name");
        if (m.name.empty()) m.name = m.id;
        m.author = child_text(e, "Author");
        m.category = child_text(e, "Category");
        m.description = child_text(e, "Description");
        m.info_link = child_text(e, "Link");
        m.catalog = catalog;
        m.meta_version = number(child_text(e, "MetaVersion"));
        if (pugi::xml_node tags = e.child("Tags"))
            for (pugi::xml_node t : tags.children("string")) if (!text_of(t).empty()) m.tags.push_back(text_of(t));
        for (pugi::xml_node rq : e.children("Requirement")) m.requirements.emplace_back(child_text(rq, "ModID"), child_text(rq, "Description"));
        if (pugi::xml_node lv = e.child("LatestVersion")) {
            for (pugi::xml_node l : lv.children("Link")) if (!text_of(l).empty()) m.links.push_back(text_of(l));
            m.version_text = child_text(lv, "Version");
            m.version = number(m.version_text);
            m.release_date = child_text(lv, "ReleaseDate");
            m.release_notes = child_text(lv, "ReleaseNotes");
            m.preview = child_text(lv, "PreviewImage");
            const double kb = number(child_text(lv, "DownloadSize"));
            m.size_kb = std::isfinite(kb) && std::fabs(kb) < 9e18 ? (long long)kb : 0;   // Java's (long) cast
        }
        out.push_back(std::move(m));
    }
    return true;
}

// ---- installed --------------------------------------------------------------------------------------------------------

int ModCatalog::inst_index(const std::string &id) const {
    const std::string k = lower_ascii(id);
    for (size_t i = 0; i < inst_.size(); i++) if (lower_ascii(inst_[i].id) == k) return (int)i;
    return -1;
}

void ModCatalog::load_installed() {
    inst_.clear();
    if (!is_file(installed_path())) return;
    bool ok = false;
    const std::string txt = read_file(installed_path(), &ok);
    Json o = ok ? Json::parse(txt, nullptr, false) : Json();
    if (!o.is_object()) { log("launcher: catalog_installed.json unreadable"); return; }
    for (auto it = o.begin(); it != o.end(); ++it) {
        if (!it.value().is_object()) { log("launcher: catalog_installed.json unreadable (entry %s)", it.key().c_str()); break; }
        Entry e;
        e.id = it.key();
        e.in.file = jstr(it.value(), "file");
        e.in.version = jstr(it.value(), "version");
        e.in.name = jstr(it.value(), "name");
        const int at = inst_index(e.id);
        if (at >= 0) inst_[(size_t)at] = e; else inst_.push_back(e);
    }
}

bool ModCatalog::save_installed(std::string *err) {
    Json o = Json::object();
    for (const Entry &e : inst_) o[e.id] = {{"file", e.in.file}, {"version", e.in.version}, {"name", e.in.name}};
    std::string e;
    if (write_atomic(installed_path(), o.dump(2), &e)) return true;
    log("launcher: cannot save catalog_installed.json: %s", e.c_str());
    if (err) *err = e;
    return false;
}

void ModCatalog::mark_installed(const CatalogMod &m, const std::string &file) {
    Entry e{m.id, {file, m.version_text, m.name}};
    const int at = inst_index(m.id);
    if (at >= 0) inst_[(size_t)at] = e; else inst_.push_back(e);
    save_installed(nullptr);
}

void ModCatalog::forget(const std::string &file) {
    const size_t before = inst_.size();
    inst_.erase(std::remove_if(inst_.begin(), inst_.end(), [&](const Entry &e) { return ieq(e.in.file, file); }), inst_.end());
    if (inst_.size() != before) save_installed(nullptr);
}

void ModCatalog::prune(const std::vector<std::string> &files) {
    const size_t before = inst_.size();
    inst_.erase(std::remove_if(inst_.begin(), inst_.end(), [&](const Entry &e) {
        return std::find(files.begin(), files.end(), e.in.file) == files.end();
    }), inst_.end());
    if (inst_.size() != before) save_installed(nullptr);
}

const Installed *ModCatalog::installed_of(const CatalogMod &m) const {
    const int at = inst_index(m.id);
    return at < 0 ? nullptr : &inst_[(size_t)at].in;
}

const Installed *ModCatalog::installed_entry_by_file(const std::string &file) const {
    for (const Entry &e : inst_) if (ieq(e.in.file, file)) return &e.in;
    return nullptr;
}

const CatalogMod *ModCatalog::installed_by_file(const std::string &file) const {
    for (const Entry &e : inst_) if (ieq(e.in.file, file)) return by_id(e.id);
    return nullptr;
}

const CatalogMod *ModCatalog::by_id(const std::string &id) const {
    for (const CatalogMod &m : mods) if (ieq(m.id, id)) return &m;
    return nullptr;
}

bool ModCatalog::update_available(const CatalogMod &m) const {
    const Installed *in = installed_of(m);
    return in && m.version > number(in->version);
}

std::vector<const CatalogMod *> ModCatalog::updates() const {
    std::vector<const CatalogMod *> u;
    for (const CatalogMod &m : mods) if (update_available(m)) u.push_back(&m);
    return u;
}

std::string ModCatalog::date_key(const std::string &date) {
    const std::string d = jtrim(date);
    auto dig = [&](size_t i) { return d[i] >= '0' && d[i] <= '9'; };
    if (d.size() < 10 || !(dig(0) && dig(1) && dig(2) && dig(3) && d[4] == '-' && dig(5) && dig(6) && d[7] == '-' && dig(8) && dig(9)))
        return std::string();
    if (d.find_first_of("\n\r") != std::string::npos) return std::string();   // Java's "." stops at a line end
    return d.substr(0, std::min<size_t>(19, d.size()));
}

std::vector<const CatalogMod *> ModCatalog::search(const std::string &query, const std::string &category) const {
    std::vector<std::string> words;
    {
        const std::string q = jtrim(lower_ascii(query));
        std::string w;
        for (char c : q) {
            if (c <= ' ') { if (!w.empty()) words.push_back(w); w.clear(); }
            else w += c;
        }
        if (!w.empty()) words.push_back(w);
    }
    std::vector<const CatalogMod *> out;
    for (const CatalogMod &m : mods) {
        if (!category.empty() && !ieq(category, m.category)) continue;
        std::string hay = m.name + " " + m.author + " " + m.category + " ";
        for (size_t i = 0; i < m.tags.size(); i++) hay += (i ? " " : "") + m.tags[i];
        hay = lower_ascii(hay + " " + m.description);
        bool all = true;
        for (const std::string &w : words) if (hay.find(w) == std::string::npos) { all = false; break; }
        if (all) out.push_back(&m);
    }
    return out;
}

std::vector<const CatalogMod *> ModCatalog::latest() const {
    std::vector<const CatalogMod *> v;
    for (const CatalogMod &m : mods) v.push_back(&m);
    std::stable_sort(v.begin(), v.end(), [](const CatalogMod *a, const CatalogMod *b) {
        return date_key(b->release_date) < date_key(a->release_date);
    });
    return v;
}

std::vector<const CatalogMod *> ModCatalog::installed() const {
    std::vector<const CatalogMod *> v;
    for (const CatalogMod &m : mods) if (installed_of(m)) v.push_back(&m);
    return v;
}

std::vector<std::pair<std::string, int>> ModCatalog::category_counts() const {
    std::map<std::string, int> by;   // lower-case category -> count
    std::map<std::string, std::string> label;
    for (const CatalogMod &m : mods) {
        const std::string k = lower_ascii(m.category);
        by[k]++;
        if (!label.count(k)) label[k] = m.category;
    }
    std::vector<std::pair<std::string, int>> out;
    for (const std::string &c : categories()) {
        auto it = by.find(lower_ascii(c));
        if (it == by.end()) continue;
        out.emplace_back(c, it->second);
        by.erase(it);
    }
    for (const auto &kv : by) out.emplace_back(label[kv.first], kv.second);   // the rest, by name
    return out;
}

CatalogView ModCatalog::view() const {
    CatalogView v;
    v.by_id = [this](const std::string &id) { return by_id(id); };
    v.installed_by_file = [this](const std::string &file) { return installed_by_file(file); };
    v.all = [this] {
        std::vector<const CatalogMod *> a;
        for (const CatalogMod &m : mods) a.push_back(&m);
        return a;
    };
    v.installed_file = [this](const std::string &id) {
        const int at = inst_index(id);
        return at < 0 ? std::string() : inst_[(size_t)at].in.file;
    };
    return v;
}

std::string ModCatalog::cache_name(const std::string &sub) { return replace_all(safe_name(sub), " ", "_") + ".xml"; }

double ModCatalog::number(const std::string &str) {   // Double.parseDouble(s.trim().replace(',', '.')) or 0
    std::string s = jtrim(str);
    if (s.empty()) return 0;
    s = replace_all(s, ",", ".");
    if (s.find_first_not_of("0123456789+-.eE") != std::string::npos) {
        const char l = s.back();   // Java also accepts a trailing f/F/d/D type suffix
        if (l == 'f' || l == 'F' || l == 'd' || l == 'D') s.pop_back();
        if (s.empty() || s.find_first_not_of("0123456789+-.eE") != std::string::npos) return 0;
    }
    char *end = nullptr;
    const double d = std::strtod(s.c_str(), &end);
    return end && *end == 0 && end != s.c_str() ? d : 0;
}

}  // namespace ff7l
