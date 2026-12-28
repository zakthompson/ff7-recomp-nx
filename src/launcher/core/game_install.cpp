// game_install.cpp: see game_install.hpp. The Java's line numbers are GameInstall.java's.
#include "game_install.hpp"

#include <array>
#include <cerrno>
#include <cstdlib>

#include "ffnx_options.hpp"
#include "fsutil.hpp"
#include "log.hpp"

// The parser FFNx reads FFNx.toml with (cfg.cpp), in a namespace of its own: FFNx, in the same program, builds it with exceptions,
// which gives its classes other virtual functions under the same names. The linker keeps one copy, and the launcher crashed in FFNx's
#define TOML_EXCEPTIONS 0
#define toml ff7l_toml
#include <toml++/toml.h>

namespace ff7l {

const Language kLanguages[4] = {
    {1, "English", "en"}, {2, "Fran\xC3\xA7" "ais", "fr"}, {3, "Deutsch", "de"}, {4, "Espa\xC3\xB1ol", "es"},
};

namespace {
bool is_digit(char c) { return c >= '0' && c <= '9'; }
// NUMBER = -?\d+(\.\d+)? as a full match
bool is_number(const std::string &t) {
    size_t i = 0;
    if (i < t.size() && t[i] == '-') i++;
    size_t d = i;
    while (i < t.size() && is_digit(t[i])) i++;
    if (i == d) return false;
    if (i == t.size()) return true;
    if (t[i] != '.') return false;
    i++;
    d = i;
    while (i < t.size() && is_digit(t[i])) i++;
    return i > d && i == t.size();
}
// Java's \s: [ \t\n\x0B\f\r]
bool jspace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\x0B' || c == '\f' || c == '\r'; }
bool eq_nocase(const std::string &a, const char *b) { return lower_ascii(a) == b; }

// replaceAll("\\s*[\\r\\n]+\\s*", " "): each run of white space with a line break in it becomes one space
std::string join_lines(const std::string &t) {
    std::string o;
    for (size_t i = 0; i < t.size();) {
        size_t e = i;
        bool line_break = false;
        while (e < t.size() && jspace(t[e])) { line_break |= t[e] == '\r' || t[e] == '\n'; e++; }
        if (e == i) { o += t[i++]; continue; }
        if (line_break) o += ' ';
        else o.append(t, i, e - i);
        i = e;
    }
    return o;
}
// QUOTED = "(?:[^"\\]|\\.)*" as a full match: one whole TOML string, no bare quote inside
bool is_quoted(const std::string &t) {
    if (t.size() < 2 || t[0] != '"') return false;
    for (size_t i = 1; i < t.size(); i++) {
        if (t[i] == '\\') i++;
        else if (t[i] == '"') return i + 1 == t.size();
    }
    return false;
}
// Does `key = t` hold as a line of FFNx.toml? FFNx drops the whole file at one that does not
bool is_toml(const std::string &t) { return !toml::parse("v = " + t + "\n").failed(); }
// t as a TOML string. Bytes that are no UTF-8 are read as Latin-1
std::string toml_text(const std::string &t) {
    auto write = [&t](bool latin1) {
        std::string o = "\"";
        for (char ch : t) {
            const unsigned char c = static_cast<unsigned char>(ch);
            char u[8];
            if (ch == '\\') o += "\\\\";
            else if (ch == '"') o += "\\\"";
            else if ((c < 0x20 && ch != '\t') || c == 0x7F || (latin1 && c >= 0x80)) { std::snprintf(u, sizeof u, "\\u%04X", c); o += u; }
            else o += ch;
        }
        return o + "\"";
    };
    const std::string o = write(false);
    return is_toml(o) ? o : write(true);
}
// Split at the commas outside quotes; empty items (a trailing comma) are dropped
std::vector<std::string> split_list(const std::string &t) {
    std::vector<std::string> out;
    bool quoted = false;
    size_t from = 0;
    for (size_t i = 0; i <= t.size(); i++) {
        if (quoted && i + 1 < t.size() && t[i] == '\\') { i++; continue; }   // an escape: its quote does not end the string
        if (i < t.size() && t[i] == '"') quoted = !quoted;
        if (i < t.size() && (t[i] != ',' || quoted)) continue;
        std::string item = jtrim(t.substr(from, i - from));
        if (!item.empty()) out.push_back(item);
        from = i + 1;
    }
    return out;
}

// The items of a list in brackets, empty ones dropped; false when t is none: its first bracket's own one is not its last character
// ([Team] Some Name), or something in it stays open. Commas and brackets inside quotes, inner lists and inline tables belong to their
// item. A ' or { opens only at the start of one (Don't). At most 16 levels: the caller goes down one call each.
bool bracket_list(const std::string &t, std::vector<std::string> *items) {
    if (t.size() < 2 || t[0] != '[' || t.back() != ']') return false;
    std::string open;                       // the brackets that are open
    char quote = 0;
    size_t from = 1;
    bool start = true;                      // nothing of the item yet
    auto end_item = [&](size_t to) {
        const std::string item = jtrim(t.substr(from, to - from));
        if (!item.empty()) items->push_back(item);
        from = to + 1;
    };
    for (size_t i = 0; i < t.size(); i++) {
        const char c = t[i];
        if (quote) {
            if (c == '\\' && quote == '"') i++;
            else if (c == quote) quote = 0;
        } else if (c == '"' || (c == '\'' && start)) { quote = c; start = false; }
        else if (c == '[' || (c == '{' && start)) { open += c; start = true; if (open.size() > 16) return false; }
        else if (c == ']' || (c == '}' && open.back() == '{')) {
            if (open.back() != (c == ']' ? '[' : '{')) return false;
            open.pop_back();
            start = false;
            if (open.empty()) { end_item(i); return i + 1 == t.size(); }
        } else if (c == ',') { if (open.size() == 1) end_item(i); start = true; }
        else if (!jspace(c)) start = false;
    }
    return false;
}

// The first match of (?m)^<key>\s*=  : the index just past the '=' (npos when none), and the line start in *at.
// Java's ^ (multiline) is the input's start or just after a line terminator (\n, \r, \r\n as one).
size_t find_key(const std::string &toml, const std::string &key, size_t *at) {
    for (size_t i = 0; i <= toml.size(); i++) {
        bool bol = i == 0 || toml[i - 1] == '\n' || (toml[i - 1] == '\r' && !(i < toml.size() && toml[i] == '\n'));
        if (!bol || toml.compare(i, key.size(), key) != 0) continue;
        size_t j = i + key.size();
        while (j < toml.size() && jspace(toml[j])) j++;
        if (j < toml.size() && toml[j] == '=') { *at = i; return j + 1; }
    }
    return std::string::npos;
}
}  // namespace

std::string GameInstall::toml_value(const std::string &v) {   // :664-677 (1ab16a5)
    // Mods write lists bare (dds,png) or with each item quoted ("dds", "png", Some Name; #138): both become an array. One bad
    // line makes FFNx drop the whole file, so what is no TOML as it stands ([Team] Some Name, "C:\mods", 007) is text; in a list
    // in brackets ([dds, png]) only its bad items are. (A text's setting given a list, [Something], has FFNx's default then: as a
    // text it would be a folder of that name, which is not there.)
    const std::string t = join_lines(jtrim(v));
    if (eq_nocase(t, "true") || eq_nocase(t, "false")) return lower_ascii(t);
    const bool quoted = is_quoted(t);
    if (is_number(t) || quoted || (!t.empty() && t[0] == '[')) {
        if (is_toml(t)) return t;
        std::vector<std::string> items;
        if (bracket_list(t, &items)) {
            std::string b;
            for (const std::string &s : items) {
                std::string item = s;
                if (!is_toml("[" + s + "]")) item = s[0] == '[' || is_quoted(s) || eq_nocase(s, "true") || eq_nocase(s, "false") ? toml_value(s) : toml_text(s);
                b += (b.empty() ? "" : ", ") + item;
            }
            b = "[" + b + "]";
            if (is_toml(b)) {
                log("FFNx setting of a mod: %s is no TOML list, written as %s", t.c_str(), b.c_str());
                return b;
            }
        }
        log("FFNx setting of a mod: %s is no TOML value, written as text", t.c_str());
        return toml_text(quoted ? t.substr(1, t.size() - 2) : t);
    }
    const std::vector<std::string> parts = split_list(t);
    if (parts.size() > 1 || (parts.size() == 1 && parts[0] != t)) {   // one item and a comma ("dds,"): a list too, as before 1ab16a5
        std::string b;
        for (const std::string &s : parts) {
            std::string item = toml_value(s);
            if (!is_toml("[" + item + "]")) item = toml_text(s);        // [1] # x: a line of its own, but no item
            b += (b.empty() ? "" : ", ") + item;
        }
        return "[" + b + "]";
    }
    return toml_text(t);
}

std::string GameInstall::toml_set(const std::string &toml, const std::string &key, const std::string &value) {   // :601-606
    size_t at;
    size_t after = find_key(toml, key, &at);
    if (after != std::string::npos) {
        size_t end = toml.find_first_of("\r\n", after);   // .*$ : up to the line terminator
        if (end == std::string::npos) end = toml.size();
        return toml.substr(0, at) + key + " = " + value + toml.substr(end);
    }
    return toml + "\n" + key + " = " + value + "\n";
}

bool GameInstall::has_language(int code) const {   // :424
    for (const Language &l : kLanguages)
        if (l.code == code) return is_dir(paths_.game() + "/data/lang-" + l.dir);
    return false;
}

bool GameInstall::write_ffnx_toml(int fps_limiter, bool turbo, int aspect_ratio, bool show_fps, const std::vector<Mod> &mods,
                                  int scale_cap, std::string *err) {   // :468-531
    bool ok = false;
    std::string toml = read_file(paths_.game() + "/FFNx.template.toml", &ok);
    if (!ok) {
        if (err) *err = "cannot read FFNx.template.toml";
        return false;
    }
    auto set = [&](const char *k, const std::string &v) { toml = toml_set(toml, k, v); };
    set("renderer_backend", renderer_backend);   // the console's renderer (the Java: openGl ? 1 : 5)
    set("fullscreen", "true");
    // 2x speed: FFNx's speedhack at 2x from the start; 120 FPS at 2x is a 60 FPS game shown at 120
    if (turbo && fps_limiter > 3) fps_limiter = 3;
    set("ff7_fps_limiter", std::to_string(fps_limiter));
    set("speedhack_min", turbo ? "2.0" : "1.0");
    set("show_fps", show_fps ? "true" : "false");
    set("crt_filter", crt_filter ? "true" : "false");
    set("crt_style", std::to_string(crt_style));                         // :480 (#114)
    set("sharpen", std::to_string(sharpen));                             // :552 (upstream c8202c6, #132)
    set("crt_curvature", crt_curvature ? "true" : "false");              // :481
    set("crt_vignette", crt_vignette ? "true" : "false");                // :482
    set("show_version", "false");
    set("show_renderer_backend", "false");
    set("enable_steam_achievements", "false");   // NX (M4b-R9): the Java's steamAchievements; Steam sign-in is M6
    set("trace_achievement", "false");           // NX (M4b-R9)
    set("game_language", std::to_string(has_language(game_language) ? game_language : 1));
    set("aspect_ratio", std::to_string(aspect_ratio));
    set("enable_uncrop", aspect_ratio > 1 ? "true" : "false");
    if (analog_controls) {
        set("enable_analogue_controls", "true");
        set("enable_auto_run", "true");
    }
    for (size_t i = mods.size(); i-- > 0;) {   // later mods first, so the highest-priority mod's values win
        const Mod &m = mods[i];
        if (!m.enabled || !m.error.empty()) continue;
        for (const FfnxSetting &kv : m.ffnx) {
            // the frame rate is Settings > Frame rate's, whatever a mod asks for (GitHub #63, #70)
            if (eq_nocase(kv.key, "ff7_fps_limiter")) continue;
            if (m.options_match(kv.when)) toml = toml_set(toml, kv.key, toml_value(kv.value));
        }
    }
    for (const auto &o : ffnx_options) {
        // lighting/config.toml's (write_lighting_config). S1c Task 24: on Switch 1 here too, as the game has a default of its
        // own there and the table does not say whether its size was chosen (patches/ffnx/nx-0028)
        if (o.first == FfnxOptions::SHADOW_KEY && !(shadow_choice_to_ffnx && is_number(o.second))) continue;
        toml = toml_set(toml, o.first, o.second);
    }
    // NX (M4b-R9): the platform keys again, so no mod can pick another renderer (the stager's FFNX_OVERRIDES)
    set("renderer_backend", renderer_backend);
    set("fullscreen", "true");
    set("external_audio_sample_rate", "48000");
    if (resolution_scale > 0) {
        set("internal_resolution_scale", std::to_string(resolution_scale));
    } else if (scale_cap > 0) {
        // at most scale_cap times 640x480 (mods ask for 4x); (?m)^internal_resolution_scale\s*=\s*(\d+)
        int cur = 0;
        size_t at, p = find_key(toml, "internal_resolution_scale", &at);
        if (p != std::string::npos) {
            while (p < toml.size() && jspace(toml[p])) p++;
            size_t d = p;
            while (d < toml.size() && is_digit(toml[d])) d++;
            if (d > p) {
                long long v = std::strtoll(toml.substr(p, d - p).c_str(), nullptr, 10);
                cur = v > 2147483647LL ? 2147483647 : (int)v;   // (Java's parseInt would throw: never in a real template)
            }
        }
        if (cur == 0 || cur > scale_cap) set("internal_resolution_scale", std::to_string(scale_cap));
    }
    if (automatic_to_ffnx) set("ff7r_resolution_auto", resolution_scale > 0 ? "false" : "true");   // patches/ffnx/nx-0048
    for (const auto &o : ffnx_extra) toml = toml_set(toml, o.first, o.second);   // NX (M4b-R9) (4): last
    if (!write_atomic(paths_.game() + "/FFNx.toml", toml, err)) return false;
    return write_lighting_config(err);
}

bool GameInstall::write_lighting_config(std::string *err) {   // :540-551
    bool ok = false;
    std::string toml = read_file(paths_.game() + "/FFNx.lighting.toml", &ok);
    if (!ok) return true;   // no template: nothing to write
    auto it = ffnx_options.find(FfnxOptions::SHADOW_KEY);
    if (it != ffnx_options.end() && is_number(it->second)) toml = toml_set(toml, "shadowmap_resolution", it->second);
    std::string out = paths_.game() + "/lighting/config.toml";
    bool had = false;
    std::string cur = read_file(out, &had);
    if (had && cur == toml) return true;   // identical: not rewritten
    return write_atomic(out, toml, err);
}

bool GameInstall::write_boosters(const Boosters &b, std::string *err) {   // :560-571
    std::string s = "speed=" + b.speed + "\nspeedsteps=" + std::to_string(b.speed_steps) + "\nencounters=" +
                    (b.no_encounters ? "off" : "on") + "\nbattle=" + (b.battle_plus ? "on" : "off") + "\nframeskip=" +
                    (b.frameskip ? "on" : "off") + "\nsaveanywhere=" + (b.save_anywhere ? "on" : "off") + "\ngil=" +
                    std::to_string(b.gil) + "\nexp=" + std::to_string(b.exp) + "\nap=" + std::to_string(b.ap) + "\nautofire=" +
                    (b.autofire ? "on" : "off") + "\nrumble=" + std::to_string(b.rumble) + "\nalwaysrun=" +
                    (b.always_run ? "on" : "off") + "\ncatchup=" +
                    (b.catch_up ? "on" : "off") + "\n";   // :642 (upstream c8202c6, #124)
    bool any = false;   // hotkeys: only those there are (src/ffnx_port/quickmenu.cpp reads them; no line = off)
    for (int a = 0; a < FF7_HK_N; a++) {
        if (!b.hotkeys[a]) continue;
        any = true;
        s += std::string(ff7_hk_key(a)) + "=" + ff7_hk_text(b.hotkeys[a]) + "\n";
    }
    if (any && !b.hotkey_notes) s += "hotkey_notes=off\n";
    return write_atomic(paths_.at("boosters.txt"), s, err);
}

bool GameInstall::write_mod_cache_limit(int mb, std::string *err) {   // :574
    return write_atomic(paths_.at("modcache.txt"), "limit_mb=" + std::to_string(mb < 0 ? 0 : mb) + "\n", err);
}

bool GameInstall::write_quickboot(const std::string &mode, std::string *err) {   // :580
    std::string f = paths_.at("quickboot.txt");
    if (mode.empty()) {
        if (is_file(f) && !remove_tree(f)) {
            if (err) *err = "cannot remove " + f;
            return false;
        }
        return true;
    }
    return write_atomic(f, mode, err);
}

const char *const kButtonNames[10] = { "A", "B", "X", "Y", "L", "R", "ZL", "ZR", "Minus", "Plus" };

namespace {
// ButtonMap.read (:14-29) on a csv: ten distinct values 0-9, else the identity.
std::array<int, 10> read_button_csv(const std::string &csv) {
    std::array<int, 10> id, m;
    for (int i = 0; i < 10; i++) id[i] = i;
    size_t pos = 0;
    unsigned seen = 0;
    for (int i = 0; i < 10; i++) {
        if (pos >= csv.size() || csv[pos] < '0' || csv[pos] > '9') return id;
        int v = 0;
        while (pos < csv.size() && csv[pos] >= '0' && csv[pos] <= '9') {
            v = v * 10 + (csv[pos++] - '0');
            if (v > 99) return id;
        }
        if (v > 9 || (seen & (1u << v))) return id;
        seen |= 1u << v;
        m[i] = v;
        if (i < 9) {
            if (pos >= csv.size() || csv[pos] != ',') return id;
            pos++;
        }
    }
    return pos == csv.size() ? m : id;
}

std::string button_csv(const std::array<int, 10> &m) {
    std::string s;
    for (int v : m) s += (s.empty() ? "" : ",") + std::to_string(v);
    return s;
}
}  // namespace

bool write_button_map(const Paths &p, const std::string &csv, std::string *err) {
    const std::string f = p.config("buttons.txt");
    const std::string norm = button_csv(read_button_csv(csv));
    if (norm == "0,1,2,3,4,5,6,7,8,9") {
        if (is_file(f) && !remove_tree(f)) {
            if (err) *err = "cannot remove " + f;
            return false;
        }
        return true;
    }
    return write_atomic(f, "map=" + norm + "\n", err);
}

std::string button_map_choose(const std::string &csv, int button, int as) {
    std::array<int, 10> m = read_button_csv(csv);
    if (button < 0 || button > 9 || as < 0 || as > 9) return button_csv(m);
    for (int i = 0; i < 10; i++)
        if (m[i] == as) m[i] = m[button];
    m[button] = as;
    return button_csv(m);
}
}  // namespace ff7l
