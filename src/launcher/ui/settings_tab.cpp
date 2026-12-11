// settings_tab.cpp: Settings (design §2.5): one cell per settings_rows() row, in its order, under its section's header.
// Each change is written to config/launcher.json at once (M4b-R20); the engine files are written only at Play. The
// actions: the button map (a Dropdown per button, ButtonMap.choose, and a Reset: fillButtonMap :3573-3587), the mod
// catalogs (catalogSettings :1675-1710: the list, and Remove for a catalog that is not a default one; adding one needs a
// text field, which the Get mods work brings), the mod cache's size and its clear (modCacheSettings :2336-2360).
#include <borealis.hpp>

#include <cstring>
#include <memory>

#include "cache_refresh.hpp"
#include "game_install.hpp"
#include "log.hpp"
#include "mod_downloader.hpp"
#include "settings_rows.hpp"
#include "ui/app.hpp"
#include "ui/launcher_host.hpp"
#include "ui/ui_util.hpp"

namespace ff7l::ui {

namespace {

// A Dropdown on top; on_pick runs once it has gone (a Dropdown calls its first callback before it pops itself, so a
// dialog or another Dropdown opened from there would be the one popped). Cancel (B) calls nothing.
void pick(const std::string &title, const std::vector<std::string> &values, int selected, std::function<void(int)> on_pick) {
    auto *dd = new brls::Dropdown(title, values, [](int) {}, selected, [on_pick](int i) {
        if (i >= 0 && on_pick) on_pick(i);
    });
    brls::Application::pushActivity(new brls::Activity(dd));
}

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

void open_subscriptions() {   // catalogSettings (:1675-1710)
    ModCatalog &cat = core().catalog;
    std::vector<std::string> rows;
    for (const Subscription &s : cat.subs) {
        std::string line = s.name + ": " + std::to_string(s.count) + " mods" + (s.last_check > 0 ? "" : ", not checked yet");
        if (!s.error.empty()) line += " (" + s.error + ")";
        rows.push_back(line);
    }
    if (rows.empty()) {
        toast("No catalogs");
        return;
    }
    pick("Mod catalogs", rows, 0, [](int i) {
        ModCatalog &c = core().catalog;
        if (i < 0 || i >= (int)c.subs.size()) return;
        const Subscription s = c.subs[i];
        bool is_default = false;
        for (const Subscription &d : ModCatalog::defaults()) is_default = is_default || d.url == s.url;
        if (is_default) {
            toast(s.name + " is one of the launcher's own catalogs: it stays");
            return;
        }
        confirm("Remove " + s.name + "?", "Remove", [s]() {
            ModCatalog &c2 = core().catalog;
            if (!c2.remove_subscription(s.url)) return;
            c2.rebuild();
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
            add_row(col, row);
            if (row.detail[0]) col->addView(text_line(row.detail, true, 15));
        }
        count_cache();
    }

private:
    brls::DetailCell *size_cell_ = nullptr;

    void add_row(brls::Box *col, const SettingsRow &row) {
        const std::string key = row.key;
        LauncherSettings &s = core().settings;
        if (row.kind == 't') {
            auto *cell = new brls::BooleanCell();
            cell->init(row.title, settings_value(s, row) == "true", [key](bool on) {
                const SettingsRow &r = *settings_row(key);
                settings_set(core().settings, r, on ? "true" : "false");
                save_settings();   // M4b-R20
                log("launcher: setting %s = %s", key.c_str(), on ? "true" : "false");
                if (key == "menu_sounds") host::set_menu_sounds(on);
            });
            col->addView(cell);
            return;
        }
        if (row.kind == 'c') {
            // the language: only those this game folder has (:1741-1752)
            std::vector<std::pair<std::string, std::string>> choices;
            GameInstall gi(core().paths);
            for (const auto &c : row.choices)
                if (key != "game_language" || gi.has_language(std::atoi(c.first.c_str()))) choices.push_back(c);
            if (choices.empty()) return;
            const std::string cur = settings_value(s, row);
            int selected = 0;
            std::vector<std::string> labels;
            for (size_t i = 0; i < choices.size(); i++) {
                labels.push_back(choices[i].second);
                if (choices[i].first == cur) selected = (int)i;
            }
            auto *cell = new brls::SelectorCell();
            cell->init(row.title, labels, selected, [key, choices](int i) {
                if (i < 0 || i >= (int)choices.size()) return;
                settings_set(core().settings, *settings_row(key), choices[i].first);
                save_settings();   // M4b-R20
                log("launcher: setting %s = '%s'", key.c_str(), choices[i].first.c_str());
            });
            col->addView(cell);
            return;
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
            cell->registerClickAction([this](brls::View *) { count_cache(); return true; });
        } else if (key == "modcache_clear") {
            cell->registerClickAction([this](brls::View *) {
                confirm("Clear the mod cache? Your mods stay installed. The first time you play afterwards, places may load "
                        "a little slower while their files are unpacked again.", "Clear", [this]() { clear_cache(); });
                return true;
            });
        }
        col->addView(cell);
    }

    // Size: the mod cache (modcache/ and cache/modfiles/), counted on the pool
    void count_cache() {
        if (!size_cell_) return;
        size_cell_->setDetailText("counting\xE2\x80\xA6");
        auto n = std::make_shared<long long>(0);
        brls::DetailCell *cell = size_cell_;
        run_bg(life(), [n]() { *n = CacheRefresh::cache_bytes(core().paths); },
               [n, cell]() { cell->setDetailText(ModDownloader::human(*n)); });
    }

    void clear_cache() {
        if (size_cell_) size_cell_->setDetailText("clearing\xE2\x80\xA6");
        run_bg(life(), []() {
            CacheRefresh::clear(core().paths);
            log("launcher: mod cache cleared");
        }, [this]() { count_cache(); });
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
