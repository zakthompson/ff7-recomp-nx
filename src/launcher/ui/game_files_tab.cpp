// game_files_tab.cpp: Game files (design §2.2): the status from nx_first_missing (Play is refused while a file is missing:
// app.cpp's play), and the language, offered only where data/lang-xx exists. Verifying against Steam is M6.
#include <borealis.hpp>

#include "game_install.hpp"
#include "log.hpp"
#include "nx_files.h"
#include "settings_rows.hpp"
#include "ui/app.hpp"
#include "ui/ui_util.hpp"

namespace ff7l::ui {

namespace {
// The languages this game folder has (GameInstall.hasLanguage), as (code, name)
std::vector<std::pair<int, std::string>> languages() {
    std::vector<std::pair<int, std::string>> out;
    GameInstall gi(core().paths);
    for (const Language &l : kLanguages)
        if (gi.has_language(l.code)) out.emplace_back(l.code, l.name);
    return out;
}

std::string status_line(const char *missing) {
    if (missing) return "Missing game file: " + core().paths.game() + "/" + missing + ". Run the builder again.";   // the stub's
    return "The game files are all there.";
}

class GameFilesPage : public Page {
public:
    GameFilesPage() {
        brls::Box *col = column();
        auto *head = new brls::Header();
        head->setTitle("Your FINAL FANTASY VII");   // gamePage (:2500)
        col->addView(head);
        const char *missing = nx_first_missing(core().paths.game().c_str());
        col->addView(text_line(status_line(missing), false, 20));
        col->addView(text_line("Game files: " + core().paths.game(), true, 16));

        const SettingsRow &row = *settings_row("game_language");
        auto *lh = new brls::Header();
        lh->setTitle(row.section);
        col->addView(lh);
        col->addView(text_line(row.detail, true, 16));
        const auto langs = languages();
        if (langs.empty()) {
            col->addView(text_line("No language folder (data/lang-xx) yet. Run the builder again.", true, 16));
            return;
        }
        std::vector<std::string> names;
        int selected = 0;
        const int cur = core().settings.get_int("game_language");
        for (size_t i = 0; i < langs.size(); i++) {
            names.push_back(langs[i].second);
            if (langs[i].first == cur) selected = (int)i;
        }
        auto *cell = new brls::SelectorCell();
        cell->init(row.title, names, selected, [langs](int i) {
            if (i < 0 || i >= (int)langs.size()) return;
            core().settings.set_int("game_language", langs[i].first);
            save_settings();   // M4b-R20
            log("launcher: setting game_language = %d", langs[i].first);
        });
        col->addView(cell);
    }
};
}  // namespace

brls::View *game_files_tab() { return new GameFilesPage(); }

// FF7L_SMOKE: the status and the languages (no error unless the launcher has not started; a missing file is a status)
std::string game_files_refresh() {
    if (!started()) return "the launcher has not started";
    const char *missing = nx_first_missing(core().paths.game().c_str());
    log("smoke: game_files: %s; %zu language(s)", status_line(missing).c_str(), languages().size());
    return "";
}

}  // namespace ff7l::ui
