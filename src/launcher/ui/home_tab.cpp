// home_tab.cpp: Home (design §2.1): Play and Continue, the start option, the kit's version, the download queue's line and
// Quit to hbmenu (+ also quits: app.cpp).
#include <borealis.hpp>

#include "log.hpp"
#include "settings_rows.hpp"
#include "ui/app.hpp"
#include "ui/launcher_host.hpp"
#include "ui/ui_util.hpp"

namespace ff7l::ui {

namespace {
brls::Label *g_queue_label = nullptr;   // Home's queue line while Home is shown
brls::DetailCell *g_play_cell = nullptr;   // Home's Play row while Home is shown (show_play_row)

void show_queue_line() {
    if (!g_queue_label) return;
    const std::string line = queue_line();
    g_queue_label->setText(line.empty() ? "No downloads waiting" : line);
}

class HomePage : public Page {
public:
    HomePage() {
        brls::Box *col = column();
        auto *play = new brls::DetailCell();
        play->setText("Play");
        play->registerClickAction([](brls::View *) {
            ui::play("");
            return true;
        });
        col->addView(play);
        host::set_play_row(play);   // the Play gate's "one moment" mark (Q-M4b-3 Fix B)
        g_play_cell = play;          // U5: "One moment…" while Play waits for the menu sounds' load
        show_play_row();

        auto *cont = new brls::DetailCell();   // Continue: this start only, the Start setting unchanged (playFrom's way)
        cont->setText("Continue");
        cont->registerClickAction([](brls::View *) {
            ui::play("continue");
            return true;
        });
        // its description under it, not in the detail slot (Q-M4b-4 F4: the sentence ran left over "Continue")
        add_row_with_note(col, cont, text_line("Skips the credits and loads the first save of the first save file", true, 16));   // :2294

        // the start option (:2290-2296): Normal, newgame, continue and resume; design §2.1's three write quickboot.txt
        const SettingsRow &qb = *settings_row("quickboot");
        std::vector<std::string> labels;
        for (auto &c : qb.choices) labels.push_back(c.second);
        auto *start = new brls::SelectorCell();
        start->init(qb.title, labels, settings_choice_index(core().settings, qb), [](int i) {
            const SettingsRow &row = *settings_row("quickboot");
            if (i < 0 || i >= (int)row.choices.size()) return;
            settings_set(core().settings, row, row.choices[i].first);
            save_settings();   // M4b-R20
            log("launcher: setting quickboot = '%s'", row.choices[i].first.c_str());
        });
        add_row_with_note(col, start, text_line(qb.detail, true, 16));

        g_queue_label = text_line("", false, 18);
        add_note_row(col, g_queue_label);
        show_queue_line();
        set_queue_listener(show_queue_line);

        auto *quit = new brls::DetailCell();
        quit->setText("Quit to hbmenu");
        quit->registerClickAction([](brls::View *) {
            log("nx: launcher: Quit to hbmenu");
            host::quit();
            return true;
        });
        col->addView(quit);
        col->addView(text_line("Version " + core().kit_version, true, 16));
    }
    ~HomePage() override {
        set_queue_listener(nullptr);
        g_queue_label = nullptr;
        g_play_cell = nullptr;
        host::set_play_row(nullptr);
        // review Minor 2: leaving Home drops a Play that waits for the menu sounds (its poll sees it and stops); flags
        // only, as borealis' exit frees the page too
        if (started() && busy().play_waits) {
            busy().play_waits = false;
            log("nx: launcher: Play's wait for the menu sounds dropped: Home was left");
        }
    }
};
}  // namespace

brls::View *home_tab() { return new HomePage(); }

void show_play_row() {
    if (g_play_cell) g_play_cell->setDetailText(busy().play_row(host::play_gate_waiting()));
}

bool home_shown() { return g_play_cell != nullptr; }

// FF7L_SMOKE: what Home reads (the settings' start option, the queue's line)
std::string home_refresh() {
    if (!started()) return "the launcher has not started";
    const SettingsRow *qb = settings_row("quickboot");
    if (!qb) return "no quickboot row";
    (void)settings_choice_index(core().settings, *qb);
    (void)queue_line();
    return "";
}

}  // namespace ff7l::ui
