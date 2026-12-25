// settings_tab.cpp: Settings (design §2.5): one cell per settings_rows() row, in its order, under its section's header.
// Each change is written to config/launcher.json at once (M4b-R20); the engine files are written only at Play. The
// actions: the button map (a Dropdown per button, ButtonMap.choose, and a Reset: fillButtonMap :3573-3587), the mod
// catalogs (catalogSettings :1675-1711: the list, Remove for a catalog that is not a default one, and "Add a catalog…"
// through the in-app keyboard), the mod cache's size and its clear (modCacheSettings :2336-2360).
#include <borealis.hpp>

#include <cstring>
#include <memory>

#include "cache_refresh.hpp"
#include "game_install.hpp"
#include "fsutil.hpp"
#include "log.hpp"
#include "mod_downloader.hpp"
#include "settings_rows.hpp"
#include "ui/app.hpp"
#include "ui/launcher_host.hpp"
#include "ui/ui_util.hpp"

namespace ff7l::ui {

namespace {

// ButtonMap.read through Task 12's parser: button_map_choose with no change gives the map as it reads, "i0,...,i9"
std::vector<int> button_map_now() {
    const std::string csv = button_map_choose(core().settings.get_string("button_map"), -1, -1);
    std::vector<int> m;
    size_t pos = 0;
    while (pos <= csv.size() && m.size() < 10) {
        size_t c = csv.find(',', pos);
        if (c == std::string::npos) c = csv.size();
        m.push_back(std::atoi(csv.substr(pos, c - pos).c_str()));
        pos = c + 1;
    }
    while (m.size() < 10) m.push_back((int)m.size());
    return m;
}

void open_button_map() {   // fillButtonMap (:3573-3587)
    const std::vector<int> map = button_map_now();
    std::vector<std::string> rows;
    for (int b = 0; b < 10; b++)
        rows.push_back(std::string(kButtonNames[b]) + (map[b] == b ? "" : std::string("  works as  ") + kButtonNames[map[b]]));
    rows.push_back("Reset the buttons");
    pick("Buttons", rows, 0, [map](int b) {
        if (b == 10) {
            core().settings.set_string("button_map", "");   // ButtonMap.reset: the usual layout (no buttons.txt at Play)
            save_settings();
            log("launcher: setting button_map reset");
            open_button_map();
            return;
        }
        std::vector<std::string> names(kButtonNames, kButtonNames + 10);
        pick(std::string(kButtonNames[b]) + " works as", names, map[b], [b](int as) {
            const std::string csv = button_map_choose(core().settings.get_string("button_map"), b, as);
            core().settings.set_string("button_map", csv);
            save_settings();
            log("launcher: setting button_map = %s", csv.c_str());
            open_button_map();
        });
    });
}

// catalogSettings' "Add a catalog…" (:1689-1709): the link, then a name (optional), each from the in-app keyboard
// (host::text_input, M4b-R32), then ModCatalog::add_subscription, rebuild and a refresh of the new one on the pool
void add_catalog() {
    host::text_input("Add a mod catalog: iros://Url/https$... or https://...catalog.xml", "", 300, [](const std::string &url) {
        if (jtrim(url).empty()) return;
        host::text_input("Name (optional)", "", 60, [url](const std::string &name) {
            if (busy().catalog) { message("Not now: the mod catalogs are being checked. Try again in a moment."); return; }
            ModCatalog &c = core().catalog;
            const std::string err = c.add_subscription(url, name);
            if (!err.empty()) { message(err); return; }
            c.rebuild();   // the catalogs as cached (the new one has none yet): every CatalogMod * taken before has gone
            changed(Change::Catalog);
            log("launcher: catalog %s added", c.subs.back().name.c_str());
            refresh_catalogs(false, true);   // "Checking the new catalog": only it is older than a day
        });
    });
}

void open_subscriptions() {   // catalogSettings (:1675-1711)
    ModCatalog &cat = core().catalog;
    std::vector<std::string> rows;
    for (const Subscription &s : cat.subs) {
        std::string line = s.name + ": " + std::to_string(s.count) + " mods" + (s.last_check > 0 ? "" : ", not checked yet");
        if (!s.error.empty()) line += " (" + s.error + ")";
        rows.push_back(line);
    }
    rows.push_back("Add a catalog\xE2\x80\xA6");   // :1689
    pick("Mod catalogs", rows, 0, [](int i) {
        ModCatalog &c = core().catalog;
        if (i == (int)c.subs.size()) { add_catalog(); return; }
        if (i < 0 || i >= (int)c.subs.size()) return;
        const Subscription s = c.subs[i];
        bool is_default = false;
        for (const Subscription &d : ModCatalog::defaults()) is_default = is_default || d.url == s.url;
        if (is_default) {
            toast(s.name + " is one of the launcher's own catalogs: it stays");
            return;
        }
        confirm("Remove " + s.name + "?", "Remove", [s]() {
            // a refresh on the pool writes subscriptions.json and replaces subs when it ends: a remove now would be undone
            if (busy().catalog) { message("Not now: the mod catalogs are being checked. Try again in a moment."); return; }
            ModCatalog &c2 = core().catalog;
            if (!c2.remove_subscription(s.url)) return;
            c2.rebuild();   // remove_subscription needs the caller's rebuild; every CatalogMod * taken before has gone
            changed(Change::Catalog);
            log("launcher: catalog %s removed", s.name.c_str());
        });
    });
}

class SettingsPage : public Page {
public:
    SettingsPage() {
        brls::Box *col = column();
        std::string section;
        for (const SettingsRow &row : settings_rows()) {
            if (row.section[0] && section != row.section) {
                section = row.section;
                auto *h = new brls::Header();
                h->setTitle(section);
                col->addView(h);
            }
            brls::View *cell = make_row(row);
            // a row's description under its title, the separator below it (as Home's and Save states' rows, Q-M4b-4 F6)
            if (cell && row.detail[0]) add_row_with_note(col, cell, text_line(row.detail, true, 15));
            else if (cell) col->addView(cell);
            else if (row.detail[0]) col->addView(text_line(row.detail, true, 15));
        }
        listen_ = listen([this](Change c) { if (c == Change::CacheSize) show_size(); });
        show_cache_size(true);
        show_size();
    }
    ~SettingsPage() override {
        unlisten(listen_);
        show_cache_size(false);
    }

private:
    int listen_ = 0;
    std::vector<std::pair<std::string, brls::SelectorCell *>> hotkey_cells_;   // Hotkeys: each row's key and cell
    brls::DetailCell *size_cell_ = nullptr;
    brls::DetailCell *clear_cell_ = nullptr;   // the Clear row: why a clear did not start (L4)
    bool reason_poll_ = false;                 // clear_reason_when_free is waiting

    // The row's cell (nullptr: none, a choice with nothing to choose from here)
    brls::View *make_row(const SettingsRow &row) {
        const std::string key = row.key;
        LauncherSettings &s = core().settings;
        if (row.kind == 't') {
            auto *cell = new brls::BooleanCell();
            cell->init(row.title, settings_value(s, row) == "true", [key](bool on) {
                const SettingsRow &r = *settings_row(key);
                settings_set(core().settings, r, on ? "true" : "false");
                save_settings();   // M4b-R20
                log("launcher: setting %s = %s", key.c_str(), on ? "true" : "false");
                if (key == "menu_sounds") {
                    host::set_menu_sounds(on);
                    follow_menu_sounds();   // :1735's loadSounds
                }
            });
            return cell;
        }
        if (row.kind == 'c') {
            // the language: only those this game folder has (:1741-1752)
            std::vector<std::pair<std::string, std::string>> choices;
            GameInstall gi(core().paths);
            for (const auto &c : row.choices)
                if (key != "game_language" || gi.has_language(std::atoi(c.first.c_str()))) choices.push_back(c);
            if (choices.empty()) return nullptr;
            const std::string cur = settings_value(s, row);
            int selected = 0;
            std::vector<std::string> labels;
            for (size_t i = 0; i < choices.size(); i++) {
                labels.push_back(choices[i].second);
                if (choices[i].first == cur) selected = (int)i;
            }
            auto *cell = new brls::SelectorCell();
            cell->init(row.title, labels, selected, [this, key, choices](int i) {
                if (i < 0 || i >= (int)choices.size()) return;
                settings_set(core().settings, *settings_row(key), choices[i].first);
                save_settings();   // M4b-R20
                log("launcher: setting %s = '%s'", key.c_str(), choices[i].first.c_str());
                // a hotkey's button is taken from the row that had it: that row shows it now
                if (ff7_hk_action(key.c_str()) >= 0)
                    for (const auto &h : hotkey_cells_) {
                        const SettingsRow &r = *settings_row(h.first);
                        if (h.first != key) h.second->setSelection(settings_choice_index(core().settings, r), true);
                    }
            });
            if (ff7_hk_action(key.c_str()) >= 0) hotkey_cells_.emplace_back(key, cell);
            return cell;
        }
        auto *cell = new brls::DetailCell();   // an action
        cell->setText(row.title);
        if (key == "button_map") {
            cell->registerClickAction([](brls::View *) { open_button_map(); return true; });
        } else if (key == "subscriptions") {
            cell->setDetailText(std::to_string(core().catalog.subs.size()));
            cell->registerClickAction([](brls::View *) { open_subscriptions(); return true; });
        } else if (key == "modcache_size") {
            size_cell_ = cell;
            cell->setDetailText("counting\xE2\x80\xA6");
            cell->registerClickAction([](brls::View *) { count_cache_again(); return true; });
        } else if (key == "modcache_clear") {
            clear_cell_ = cell;
            cell->registerClickAction([this](brls::View *) {
                confirm("Clear the mod cache? Your mods stay installed. The first time you play afterwards, places may load "
                        "a little slower while their files are unpacked again.", "Clear", [this]() { clear_cache(); });
                return true;
            });
        }
        return cell;
    }

    // Size: the mod cache (modcache/ and cache/modfiles/), counted on the pool (app.hpp cache_size)
    void show_size() {
        if (!size_cell_ || busy().cache_clear) return;   // "clearing..." stays until the clear has ended
        const long long n = cache_size();
        size_cell_->setDetailText(n < 0 ? "counting\xE2\x80\xA6" : ModDownloader::human(n));
    }

    // L4 fix round 1: the Clear row's reason goes once its cause has ended (looked at twice a second, while shown)
    void clear_reason_when_free() {
        if (reason_poll_) return;
        reason_poll_ = true;
        std::weak_ptr<bool> tok = life().token();
        brls::delay(500, [this, tok]() {
            auto a = tok.lock();
            if (!a || !*a) return;
            reason_poll_ = false;
            if (busy().cache_clear_wait_reason()) { clear_reason_when_free(); return; }
            if (clear_cell_ && !busy().cache_clear) clear_cell_->setDetailText("");
        });
    }

    void clear_cache() {
        // Play's engine files refresh the same cache folders: Play waits while this runs (app.cpp play, Busy::cache_clear).
        // No toggle: two pool jobs deleting in one folder is never wanted.
        if (busy().cache_clear) return;
        // the menu sounds' load unpacks into cache/modfiles (Task 16), and Play's write refreshes the cache (L4): the clear
        // does not start while either runs, and its row says why. No toggle, as above.
        if (const char *why = busy().cache_clear_wait_reason()) {
            if (clear_cell_) clear_cell_->setDetailText(why);
            toast(std::string(why) + " Try again in a moment.");
            clear_reason_when_free();
            return;
        }
        if (clear_cell_) clear_cell_->setDetailText("");
        busy().cache_clear = true;
        drop_cache_count();   // no count beside it
        if (size_cell_) size_cell_->setDetailText("clearing\xE2\x80\xA6");
        run_job(life(), []() {
            const bool whole = CacheRefresh::clear(core().paths);   // the exit stops it
            log("launcher: mod cache cleared%s", whole ? "" : " in part: stopped");
        }, []() {
            busy().cache_clear = false;
            follow_cache_count();   // the page shown now, this one or a later one, gets the new size
        }, nullptr);
    }
};
}  // namespace

brls::View *settings_tab() { return new SettingsPage(); }

// FF7L_SMOKE: every row reads its value, and launcher.json can be written
std::string settings_refresh() {
    if (!started()) return "the launcher has not started";
    for (const SettingsRow &r : settings_rows()) {
        if (r.kind == 'c' && r.choices.empty()) return std::string("a choice row with no choices: ") + r.key;
        (void)settings_value(core().settings, r);
    }
    std::string e;
    if (!core().settings.save(&e)) return "launcher.json: " + e;
    return "";
}

}  // namespace ff7l::ui
