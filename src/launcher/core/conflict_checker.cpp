// conflict_checker.cpp: see conflict_checker.hpp. The Java's line numbers are ConflictChecker.java's.
#include "conflict_checker.hpp"

#include <algorithm>
#include <regex>
#include <set>

#include "fsutil.hpp"
#include "json.hpp"
#include "mod_info.hpp"
#include "mods.h"

namespace ff7l::ConflictChecker {
namespace {

// One side of a comparison: a catalog mod or an installed one.
struct Who {
    std::string id, name, category;
    std::vector<std::string> tags;
    std::vector<std::pair<std::string, std::string>> forbids;
    std::vector<std::string> needs;   // a set, in first-seen order
    bool installed = false;
    void need(const std::string &s) { if (std::find(needs.begin(), needs.end(), s) == needs.end()) needs.push_back(s); }
    bool needs_id(const std::string &s) const { return std::find(needs.begin(), needs.end(), s) != needs.end(); }
};

Who of(const CatalogMod &m) {
    Who w;
    w.id = lower_ascii(m.id);
    w.name = m.name;
    w.category = m.category;
    w.tags = m.tags;
    for (const auto &r : m.requirements) w.need(lower_ascii(r.first));
    return w;
}

Who of(const Mod &m, const CatalogView &cat) {
    Who w;
    w.installed = true;
    w.id = m.id;
    w.name = m.title();
    w.category = m.category;
    const CatalogMod *cm = cat.installed_by_file ? cat.installed_by_file(m.file) : nullptr;
    if (cm) {
        if (w.id.empty()) w.id = lower_ascii(cm->id);
        if (w.category.empty()) w.category = cm->category;
        w.tags.insert(w.tags.end(), cm->tags.begin(), cm->tags.end());
        for (const auto &r : cm->requirements) w.need(lower_ascii(r.first));
    }
    w.forbids = m.forbids;
    for (const auto &r : m.requires_) w.need(lower_ascii(r.first));
    return w;
}

bool has_word(const std::string &k, const char *alternatives) {   // Java's .*\b(a|b)\b.*
    return std::regex_search(k, std::regex(std::string("\\b(") + alternatives + ")\\b"));
}

// What a mod replaces, as far as its category, tags and name say.
std::vector<std::string> slots(const Who &w) {
    std::vector<std::string> s;
    auto add = [&](const std::string &x) { if (std::find(s.begin(), s.end(), x) == s.end()) s.push_back(x); };
    const std::string cat = lower_ascii(w.category);
    std::string k = lower_ascii(w.name);
    for (const std::string &t : w.tags) k += " " + lower_ascii(t);
    if (cat == "gameplay") add("gameplay");
    else if (cat == "field models") add("field models");
    else if (cat == "battle models") add("battle models");
    else if (cat == "animations") add("animations");
    else if (cat == "field textures") add("field textures");
    else if (cat == "world textures") add("world map textures");
    else if (cat == "battle textures") add("battle textures");
    else if (cat == "spell textures") add(k.find("limit") != std::string::npos ? "limit break effects" : "spell effects");
    else if (cat == "minigames") add("minigames");
    else if (cat == "shaders") add("shaders");
    if (cat == "media" || cat == "miscellaneous" || cat == "user interface") {
        if (has_word(k, "music|soundtrack|ost|arranged|remake|orchestra")) add("music");
        if (has_word(k, "fmv|movies?|videos?|cutscenes?")) add("movies");
        if (has_word(k, "voice|voices|voiced")) add("voices");
        if (has_word(k, "sfx|sounds?")) add("sound effects");
        if (has_word(k, "avatars?")) add("character portraits");
        if (has_word(k, "fonts?")) add("the font");
        if (has_word(k, "backgrounds?|menu") && cat == "user interface") add("menu graphics");
    }
    return s;
}

std::string what(const std::string &slot) { return slot == "gameplay" ? "game data (stats, enemies, items)" : slot; }

bool jspace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\x0B' || c == '\f' || c == '\r'; }

// Java's d.split("[.\\n*]+(\\s|$)")
std::vector<std::string> split_sentences(const std::string &d) {
    std::vector<std::string> out;
    const size_t n = d.size();
    auto in_set = [](char c) { return c == '.' || c == '\n' || c == '*'; };
    size_t from = 0, i = 0;
    while (i < n) {
        if (!in_set(d[i])) { i++; continue; }
        size_t j = i;
        while (j < n && in_set(d[j])) j++;
        size_t cut = std::string::npos;
        for (size_t k = j; k > i; k--)   // greedy, backing off
            if (k == n || jspace(d[k])) { cut = k + (k < n ? 1 : 0); break; }
        if (cut == std::string::npos) { i = j; continue; }
        out.push_back(d.substr(from, i - from));
        from = i = cut;
    }
    out.push_back(d.substr(from));
    return out;
}

// the catalog name without its "[tag] " prefixes, lower case, trimmed: replaceAll("\\[[^\\]]*\\]\\s*", "").trim()
std::string plain_name(const std::string &name) {
    const std::string s = lower_ascii(name);
    std::string o;
    for (size_t i = 0; i < s.size();) {
        size_t close = s[i] == '[' ? s.find(']', i + 1) : std::string::npos;
        if (close == std::string::npos) { o += s[i++]; continue; }
        i = close + 1;
        while (i < s.size() && jspace(s[i])) i++;
    }
    return jtrim(o);
}

}  // namespace

void Report::note(const std::string &file, const std::string &s) { per_mod[lower_ascii(file)].push_back(s); }

std::vector<std::string> notes_of(const Report *r, const std::string &file) {
    if (!r) return {};
    const auto it = r->per_mod.find(lower_ascii(file));
    return it == r->per_mod.end() ? std::vector<std::string>() : it->second;
}

std::vector<Warning> before_install(const CatalogView &cat, const ModLibrary &lib,
                                    const std::vector<const CatalogMod *> &wanted) {   // :115-149
    std::vector<Who> have;
    for (const Mod &m : lib.mods) if (m.enabled && m.error.empty()) have.push_back(of(m, cat));
    std::vector<Warning> out;
    std::set<std::string> said;
    for (const CatalogMod *cm : wanted) {
        Who c = of(*cm);
        bool update = false;
        for (const Who &h : have) if (!h.id.empty() && h.id == c.id) update = true;
        if (update) continue;   // an update replaces itself
        for (const Who &h : have) {
            if (h.needs_id(c.id) || c.needs_id(h.id)) continue;   // meant to go together
            for (const auto &f : h.forbids)
                if (lower_ascii(f.first) == lower_ascii(c.id) && said.insert("F" + h.id + c.id).second)
                    out.push_back({h.name + " says it does not work with " + c.name + (f.second.empty() ? "." : ": " + f.second), true});
            const std::vector<std::string> hs = slots(h);
            for (const std::string &s : slots(c)) {
                if (std::find(hs.begin(), hs.end(), s) == hs.end()) continue;
                if (!said.insert(s + h.id + c.id).second) continue;
                if (s == "gameplay")
                    out.push_back({c.name + " and " + h.name + " both change the " + what(s) +
                                       ". Two gameplay mods usually replace the same files, so one of them will mostly not apply" +
                                       " -- use one unless " + c.name + "'s page says it works with " + h.name + ".", true});
                else
                    out.push_back({c.name + " and " + h.name + " both replace " + what(s) + ". " + c.name +
                                       " goes to the bottom of your Mods list, so " + h.name +
                                       "'s files win where they overlap (move " + c.name + " up to prefer it).", false});
            }
        }
        c.installed = true;
        have.push_back(c);   // the rest of the batch sees it
    }
    return out;
}

std::string area(const std::string &a) {   // :154-181
    const std::string k = lower_ascii(a);
    if (k == "char") return "field models";
    if (k == "battle") return "battle models and data";
    if (k == "flevel") return "field maps";
    if (k == "field") return "field files";
    if (k == "kernel") return "game data";
    if (k == "vgmstream" || k == "music") return "music";
    if (k == "movies") return "movies";
    if (k == "magic") return "spell effects";
    if (k == "wm" || k == "world") return "world map";
    if (k == "menu") return "menus";
    if (k == "cr") return "credits";
    if (k == "disc") return "disc change screens";
    if (k == "snowboard-us" || k == "high-us") return "minigames";
    if (k == "sfx") return "sound effects";
    if (k == "voice") return "voice acting";
    if (k == "ambient") return "ambient sound";
    if (k == "textures") return "textures";
    if (k == "high" || k == "chocobo" || k == "condor" || k == "coaster" || k == "snowboard" || k == "sub" || k == "minigame")
        return "minigames";
    if (k == "exe") return "engine data";
    if (k == "time") return "day/night";
    if (k == "shaders") return "shaders";
    if (k == "(root)") return "game folder files";
    return a;
}

void option_needs(Report &r, const ModLibrary &lib, const CatalogView &cat) {   // :203-255
    if (!cat.all) return;
    const std::vector<const CatalogMod *> all = cat.all();
    for (const Mod &m : lib.mods) {
        if (!m.enabled || !m.error.empty()) continue;
        for (const ModOption &o : m.options) {
            if (m.value(o) == 0) continue;
            const std::string d = lower_ascii(o.description);
            auto has = [&](const std::string &s, const char *x) { return s.find(x) != std::string::npos; };
            if (!has(d, "required") && !has(d, "requires") && !has(d, "needs ")) continue;
            for (const CatalogMod *cm : all) {
                const std::string n = plain_name(cm->name);
                if (n.size() < 6 || !has(d, n.c_str())) continue;
                // only a sentence that names it as a need, not one choice of several ("Requires either ESUI Field Icons
                // enabled, or ECHOS or New Threat 2.0 for ...")
                bool needed = false;
                for (const std::string &sentence : split_sentences(d)) {
                    if (!has(sentence, n.c_str())) continue;
                    if (!has(sentence, "requir") && !has(sentence, "needs ")) continue;
                    if (has(sentence, "either") || has(sentence, " or ")) continue;
                    needed = true;
                }
                if (!needed) continue;
                const std::string file = cat.installed_file ? cat.installed_file(cm->id) : std::string();
                const bool installed = !file.empty();
                bool on = false;
                if (installed)
                    for (const Mod &x : lib.mods) if (x.enabled && lower_ascii(x.file) == lower_ascii(file)) on = true;
                if (on) continue;
                r.lines.insert(r.lines.begin(),
                               {m.title() + ": the option \"" + o.name + "\" needs " + cm->name +
                                    (installed ? ", which is not enabled" : ", which is not installed") +
                                    ". Turn the option off (Options) or " + (installed ? "enable" : "install") +
                                    " it; without it the game may crash.", true});
                r.note(m.file, "Option \"" + o.name + "\" needs " + cm->name);
                r.problems++;
            }
        }
    }
}

void interface_order(Report &r, const ModLibrary &lib) {   // :232-255 (see the header)
    for (size_t i = 0; i < r.pairs.size(); i++) {
        const Mod *w = lib.by_file(r.pairs[i][0]), *l = lib.by_file(r.pairs[i][1]);
        if (!w || !l || w->is_ui() || !l->is_ui()) continue;
        const std::vector<std::string> &a = r.pair_areas[i];
        if (std::find(a.begin(), a.end(), "menus") == a.end() && std::find(a.begin(), a.end(), "textures") == a.end()) continue;
        const std::string &wn = r.pair_names[i][0], &ln = r.pair_names[i][1];
        r.lines.insert(r.lines.begin(),
                       {wn + " is above " + ln + ", so its font replaces " + ln + "'s while the letter spacing stays " + ln +
                            "'s: text looks squeezed. Put interface mods first.", true});
        r.note(r.pairs[i][1], "Its menu textures are hidden by " + wn + ": move it up");
        r.problems++;
        r.interface_below = true;
    }
}

// the native JSON's part of the report (:257-329); an unreadable or empty JSON adds nothing
static void from_json(Report &r, const std::string &conflicts_json, const CatalogView &cat) {
    nlohmann::json j = nlohmann::json::parse(conflicts_json, nullptr, false);
    if (!j.is_object()) return;
    auto arr = [&](const char *k) -> const nlohmann::json * {
        auto it = j.find(k);
        return it != j.end() && it->is_array() ? &*it : nullptr;
    };
    auto str = [](const nlohmann::json &o, const char *k, const std::string &def = "") {
        auto it = o.find(k);
        return it != o.end() && it->is_string() ? it->get<std::string>() : def;
    };
    auto num = [](const nlohmann::json &o, const char *k) {
        auto it = o.find(k);
        return it != o.end() && it->is_number() ? (int)it->get<double>() : 0;
    };
    auto flag = [](const nlohmann::json &o, const char *k) {
        auto it = o.find(k);
        return it != o.end() && it->is_boolean() && it->get<bool>();
    };
    const nlohmann::json *mods = arr("mods");
    if (!mods) return;
    std::vector<std::string> file, name;
    for (const auto &m : *mods) {
        file.push_back(m.is_object() ? str(m, "file") : "");
        name.push_back(m.is_object() ? str(m, "name", file.back()) : "");
    }
    auto ok = [&](int i) { return i >= 0 && (size_t)i < file.size(); };
    if (const auto *fb = arr("forbids"))
        for (const auto &f : *fb) {
            const int a = num(f, "mod"), b = num(f, "other");
            if (!ok(a) || !ok(b)) continue;
            const std::string why = str(f, "why");
            r.lines.push_back({name[a] + " says it does not work with " + name[b] + (why.empty() ? "." : ": " + why), true});
            r.note(file[a], "Does not work with " + name[b]);
            r.note(file[b], name[a] + " does not work with it");
            r.problems++;
        }
    if (const auto *rq = arr("requires"))
        for (const auto &q : *rq) {
            const int a = num(q, "mod");
            if (!ok(a)) continue;
            const CatalogMod *need = cat.by_id ? cat.by_id(str(q, "id")) : nullptr;
            const std::string need_name = need ? need->name : "another mod (" + str(q, "id") + ")";
            const std::string why = str(q, "why");
            r.lines.push_back({name[a] + " needs " + need_name + ", which is not enabled" + (why.empty() ? "." : ": " + why), true});
            r.note(file[a], "Needs " + need_name);
            r.problems++;
        }
    // mods whose mod.xml says where they go relative to another (Finishing Touch above Enhanced Stock UI): the game loads
    // them that way whatever the list says, as 7th Heaven's sort does
    if (const auto *ro = arr("reordered"))
        for (const auto &o : *ro) {
            const int a = num(o, "mod"), b = num(o, "other");
            if (!ok(a) || !ok(b)) continue;
            const std::string where = flag(o, "below") ? "below " : "above ";
            r.lines.push_back({name[a] + " must be " + where + name[b] + " (its own load order), so the game loads it there." +
                                   " Move it " + where + name[b] + " in the list to match.", false});
            r.note(file[a], "Loaded " + where + name[b] + " (its load order)");
        }
    // options another mod's mod.xml sets for compatibility (as 7th Heaven does at launch)
    if (const auto *st = arr("settings"))
        for (const auto &o : *st) {
            const int a = num(o, "mod");
            if (!ok(a)) continue;
            r.lines.push_back({name[a] + ": \"" + str(o, "option") + "\" is set to \"" + str(o, "value") +
                                   "\" in game, as another enabled mod asks for compatibility.", false});
            r.note(file[a], str(o, "option") + ": " + str(o, "value") + " (set by another mod)");
        }
    if (const auto *ov = arr("overlaps"))
        for (const auto &o : *ov) {
            const int w = num(o, "winner"), l = num(o, "loser"), n = num(o, "files");
            if (!ok(w) || !ok(l)) continue;
            std::vector<std::string> areas;
            if (auto it = o.find("areas"); it != o.end() && it->is_array())
                for (const auto &a : *it) {
                    const std::string f = area(a.is_object() ? str(a, "area") : "");
                    if (std::find(areas.begin(), areas.end(), f) == areas.end()) areas.push_back(f);
                }
            std::string where;
            if (!areas.empty()) {
                where = " (";
                for (size_t i = 0; i < areas.size(); i++) where += (i ? ", " : "") + areas[i];
                where += ")";
            }
            const std::string files = std::to_string(n) + (n == 1 ? " game file" : " game files");
            r.lines.push_back({name[w] + " and " + name[l] + " both replace " + files + where + ". " + name[w] +
                                   " is higher in the list, so its version is used" +
                                   (flag(o, "conditional") ? " (some only at certain times)" : "") + ".", false});
            r.pairs.push_back({file[w], file[l]});
            r.pair_names.push_back({name[w], name[l]});
            r.pair_areas.push_back(areas);
            r.note(file[w], "Overrides " + name[l] + " in " + std::to_string(n) + (n == 1 ? " file" : " files"));
            r.note(file[l], std::to_string(n) + (n == 1 ? " file" : " files") + " overridden by " + name[w]);
            r.overlaps++;
        }
}

Report report(const std::string &conflicts_json, const CatalogView &cat, const ModLibrary &lib) {
    Report r;
    from_json(r, conflicts_json, cat);
    // the Java caller always runs both, whatever the native JSON gave (LauncherActivity.java:870-872)
    option_needs(r, lib, cat);
    interface_order(r, lib);
    return r;
}

std::string conflicts_json(const std::string &profile_path) {
    std::lock_guard<std::mutex> lk(overlay_mutex());
    char *json = ff7_mods_conflicts_json(profile_path.c_str());
    std::string s = json ? json : "{}";
    std::free(json);
    ff7_mods_load(nullptr, nullptr);   // the archives closed (overlay_mutex)
    return s;
}

}  // namespace ff7l::ConflictChecker
