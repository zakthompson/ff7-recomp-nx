// saves_tab.cpp: Save states (LauncherActivity.statesPage and saveFilesSection, :3300-3412): the save-state slots (where,
// the play time, when; A: Play from here, which is Play with "resume N" (:3409-3411), Make current, Delete), then the game's
// save files (Save 1-10 described; A: Move… (a swap when the number is in use), Delete into save-trash), then Import saves…
// (the SD browser, file_browser.cpp). Every read and change of the files runs on the pool as a save job (app.hpp's
// save_job: one at a time, and Play waits for it); the list is read after an interrupted swap is recovered (Task 9).
// Export saves (:3309) is not here: the Switch has no share sheet.
#include <borealis.hpp>

#include <algorithm>
#include <memory>
#include <optional>

#include "log.hpp"
#include "nx_files.h"
#include "save_files.hpp"
#include "save_states.hpp"
#include "ui/app.hpp"
#include "ui/ui_util.hpp"

namespace ff7l::ui {

namespace {

const char *const DOT = "  \xC2\xB7  ";   // the Java's "  ·  "

// What the page shows, read on the pool
struct Model {
    std::vector<SaveSlot> slots;                    // slot 1..SLOTS
    int current = 1;
    std::vector<std::optional<std::string>> files;   // Save 1..FILES: SaveFiles::describe (nullopt: none)
    bool has_game = false;                           // install.hasGame() (:3342): no game file is missing
    std::string recover_err;                         // SaveFiles::recover_swap's ("" = nothing to recover, or recovered)
};

Model read_model(const Paths &p, bool recover) {
    Model m;
    std::string err;
    // Task 9: an interrupted swap's swap.tmp back into the list first (a free number, else save-trash)
    if (recover && !SaveFiles::recover_swap(p.saves(), p.trash(), &err)) m.recover_err = err;
    SaveStates st(p);
    m.current = st.current();
    for (int n = 1; n <= SaveStates::SLOTS; n++) m.slots.push_back(st.read(n));
    for (int n = 1; n <= SaveFiles::FILES; n++) m.files.push_back(SaveFiles::describe(p.saves(), n));
    m.has_game = nx_first_missing(p.game().c_str()) == nullptr;
    return m;
}

std::string slot_line(const SaveSlot &sl) {   // :3334-3337
    if (!sl.exists) return "Empty";
    if (!sl.readable) return "From an older version of the app (cannot be loaded)";
    return (sl.location.empty() ? "?" : sl.location) + DOT + sl.play_time() + DOT + "saved " + sl.when;
}

brls::Header *header(const std::string &title) {
    auto *h = new brls::Header();
    h->setTitle(title);
    return h;
}

class SavesPage : public Page {
public:
    SavesPage() {
        brls::Box *col = column();
        col->addView(header("Save states"));   // :3303
        // :3304-3305, with the Switch's buttons (final review M5, a stated departure): the Java names Android's Select+L1,
        // Select+R1 and Select+Left / Right; on the Switch they are Minus (−) with L, R and the D-pad (nx_platform.c's
        // save-state shortcuts, quickmenu.cpp's "Minus+L / Minus+R")
        col->addView(text_line("In game: \xE2\x88\x92+L saves to the current slot, \xE2\x88\x92+R loads it, \xE2\x88\x92+Left / Right "
                               "picks another slot. \"Play from here\" starts the game at that moment.", true, 16));
        body_ = new brls::Box(brls::Axis::COLUMN);
        col->addView(body_);
        body_->addView(text_line("Reading the saves\xE2\x80\xA6", true, 17));   // :3087's progress

        import_ = new brls::DetailCell();
        import_->setText("Import saves\xE2\x80\xA6");   // :3308
        import_->registerClickAction([this](brls::View *) {
            std::weak_ptr<bool> tok = life().token();
            open_import_browser([this, tok]() {
                auto a = tok.lock();
                if (a && *a) load();
            });
            return true;
        });
        col->addView(import_);
        // :3311-3320, the Android-only parts left out (Export saves, Downloads, Steam Cloud, the Android folders), and the
        // picker's "several files at once" (the SD browser picks one)
        col->addView(text_line("Import saves takes one file at a time, or a zip of several.", true, 15));
        col->addView(text_line("PC: a save file (save00.ff7\xE2\x80\xA6save09.ff7) from the current Steam release (in "
                               "%LOCALAPPDATA%\\FINAL FANTASY VII Steam Edition on the PC), the 2013 Steam release "
                               "(Documents\\Square Enix\\FINAL FANTASY VII Steam\\user_\xE2\x80\xA6), the original PC release or a "
                               "7th Heaven install. PlayStation: a memory card from DuckStation (.mcd), ePSXe (.mcr), "
                               "RetroArch (.srm), DexDrive (.gme) or PSP (.vmp). Copy the file to the SD card first. The saves "
                               "go into a new save file (Save 2, Save 3\xE2\x80\xA6 in the game), so none of yours are "
                               "overwritten.", true, 15));
        load();
    }

private:
    struct Row { std::string key; brls::View *cell; };
    brls::Box *body_ = nullptr;
    brls::DetailCell *import_ = nullptr;
    std::vector<Row> rows_;
    Model model_;
    bool rebuild_waits_ = false;   // a rebuild waits for a menu or a dialog over the page to close

    // The list read again (a save job: it waits for one that runs, which a page left meanwhile may have started)
    void load() {
        auto m = std::make_shared<Model>();
        const Paths paths = core().paths;
        std::weak_ptr<bool> tok = life().token();
        const bool started = save_job(false, [m, paths]() { *m = read_model(paths, true); }, [this, tok, m]() {
            auto a = tok.lock();
            if (!a || !*a) return;
            model_ = *m;
            rebuild();
        });
        if (!started)
            brls::delay(250, [this, tok]() {
                auto a = tok.lock();
                if (a && *a) load();
            });
    }

    // A change (on the pool, as a save job), then `failed` shown when it set an error, then the list read again
    void change(std::function<bool(std::string *)> fn, const std::string &failed) {
        auto err = std::make_shared<std::string>();
        auto ok = std::make_shared<bool>(true);
        std::weak_ptr<bool> tok = life().token();
        save_job(true, [fn, err, ok]() { *ok = fn(err.get()); }, [this, tok, err, ok, failed]() {
            if (!*ok) {
                log("launcher: saves: %s%s", failed.c_str(), err->c_str());
                message(failed + *err);
            }
            auto a = tok.lock();
            if (a && *a) load();
        });
    }

    bool focused_key(std::string *key) const {
        const brls::View *f = brls::Application::getCurrentFocus();
        for (const Row &r : rows_)
            if (r.cell == f) {
                *key = r.key;
                return true;
            }
        return false;
    }

    void add_row(const std::string &key, const std::string &title, const std::string &line, std::function<void()> act) {
        auto *cell = new brls::DetailCell();
        cell->setText(title);
        cell->registerClickAction([act](brls::View *) {
            act();
            return true;
        });
        // the slot's or the file's line under its title, the separator below it (Q-M4b-4 F6: "Empty" sat against the line)
        add_row_with_note(body_, cell, text_line(line, true, 14));
        rows_.push_back({key, cell});
    }

    void rebuild() {
        // never while a menu or a dialog is over the page: closing it gives the focus back to the row that opened it
        // (borealis' focus stack), which the rebuild would have freed. After it has gone, then.
        brls::View *f = brls::Application::getCurrentFocus();
        if (f && f->getParentActivity() != getParentActivity()) {
            if (rebuild_waits_) return;
            rebuild_waits_ = true;
            std::weak_ptr<bool> tok = life().token();
            brls::delay(150, [this, tok]() {
                auto a = tok.lock();
                if (!a || !*a) return;
                rebuild_waits_ = false;
                rebuild();
            });
            return;
        }
        std::string key;
        const bool had = focused_key(&key);
        if (had) brls::Application::giveFocus(import_);   // a stable view while the rows go
        body_->clearViews(true);
        rows_.clear();

        body_->addView(header("Save state slots"));   // :3324
        for (int n = 1; n <= (int)model_.slots.size(); n++) {
            const SaveSlot &sl = model_.slots[(size_t)n - 1];
            add_row("slot" + std::to_string(n), "Slot " + std::to_string(n) + (n == model_.current ? "  (current)" : ""),
                    slot_line(sl), [this, n]() { slot_actions(n); });
        }

        body_->addView(header("Save files"));   // :3358
        body_->addView(text_line("The save files the game's Continue menu shows (each holds up to 15 saves). Move puts one "
                                 "under another number, swapping the two when that number is in use; Delete removes one "
                                 "(its last deleted copy is kept in save-trash).", true, 15));   // :3359-3361
        if (!model_.recover_err.empty()) body_->addView(color_line(model_.recover_err, warn_color(), 15));
        bool any = false;
        for (int n = 1; n <= (int)model_.files.size(); n++) {
            const std::optional<std::string> &d = model_.files[(size_t)n - 1];
            if (!d) continue;
            any = true;
            add_row("save" + std::to_string(n), "Save " + std::to_string(n), *d, [this, n]() { file_actions(n); });
        }
        if (!any) body_->addView(text_line("No save files yet.", true, 16));   // :3384

        if (had) {
            for (const Row &r : rows_)
                if (r.key == key) {
                    brls::Application::giveFocus(r.cell);
                    return;
                }
            if (!rows_.empty()) brls::Application::giveFocus(rows_.front().cell);
        }
    }

    // ---- a slot (:3338-3349) ----------------------------------------------------------------------------------------

    void slot_actions(int n) {
        const SaveSlot &sl = model_.slots[(size_t)n - 1];
        std::vector<std::string> labels;
        std::vector<int> what;   // 0 play, 1 make current, 2 delete
        if (sl.readable && model_.has_game) { labels.push_back("Play from here"); what.push_back(0); }
        if (n != model_.current) { labels.push_back("Make current"); what.push_back(1); }
        if (sl.exists) { labels.push_back("Delete"); what.push_back(2); }
        if (labels.empty()) return;   // the current slot, empty: nothing to do
        std::weak_ptr<bool> tok = life().token();
        pick("Slot " + std::to_string(n), labels, 0, [this, tok, n, what](int i) {
            auto a = tok.lock();
            if (!a || !*a || i < 0 || i >= (int)what.size()) return;
            switch (what[(size_t)i]) {
            case 0:   // playFrom (:3409-3411): Play's own path (app.cpp play: the checks, the gate, the files, the commit)
                ui::play("resume " + std::to_string(n));
                break;
            case 1: {
                const Paths p = core().paths;
                change([p, n](std::string *e) { return SaveStates(p).set_current(n, e); }, "Could not set the slot: ");   // :3345
                break;
            }
            case 2:
                confirm("Delete save state slot " + std::to_string(n) + "? This cannot be undone.", "Delete", [this, tok, n]() {
                    auto b = tok.lock();
                    if (!b || !*b) return;
                    const Paths p = core().paths;
                    change([p, n](std::string *) {
                        SaveStates(p).remove(n);   // the Java ignores the result (:3347)
                        return true;
                    }, "");
                });
                break;
            }
        });
    }

    // ---- a save file (:3368-3407) -----------------------------------------------------------------------------------

    void file_actions(int n) {
        std::weak_ptr<bool> tok = life().token();
        pick("Save " + std::to_string(n), {"Move\xE2\x80\xA6", "Delete"}, 0, [this, tok, n](int i) {
            auto a = tok.lock();
            if (!a || !*a) return;
            if (i == 0) move_dialog(n);
            else delete_file(n);
        });
    }

    void move_dialog(int from) {   // moveSaveFile (:3389-3406)
        std::vector<std::string> items;
        std::vector<int> to;
        for (int n = 1; n <= SaveFiles::FILES; n++) {
            if (n == from) continue;
            to.push_back(n);
            const bool used = (size_t)n <= model_.files.size() && model_.files[(size_t)n - 1].has_value();
            items.push_back("Save " + std::to_string(n) + (used ? "  (swap with it)" : "  (empty)"));
        }
        std::weak_ptr<bool> tok = life().token();
        pick("Move Save " + std::to_string(from) + " to", items, 0, [this, tok, from, to](int w) {
            auto a = tok.lock();
            if (!a || !*a || w < 0 || w >= (int)to.size()) return;
            const int dest = to[(size_t)w];
            const Paths p = core().paths;
            change([p, from, dest](std::string *e) {
                return SaveFiles::move(p.saves(), from, dest, e, p.trash());   // Task 9: a stale swap.tmp goes to save-trash
            }, "Could not move Save " + std::to_string(from) + ": ");
        });
    }

    void delete_file(int n) {
        const std::optional<std::string> &d = model_.files[(size_t)n - 1];
        // :3373-3374; no Steam Cloud on the Switch, so not its sentence
        const std::string q = "Delete Save " + std::to_string(n) + " (" + (d ? *d : std::string()) + ")?";
        std::weak_ptr<bool> tok = life().token();
        confirm(q, "Delete", [this, tok, n]() {
            auto a = tok.lock();
            if (!a || !*a) return;
            const Paths p = core().paths;
            change([p, n](std::string *e) {
                return SaveFiles::remove(p.saves(), n, p.trash(), e);   // into save-trash (:3376)
            }, "Could not delete Save " + std::to_string(n) + ": ");
        });
    }
};

}  // namespace

brls::View *saves_tab() { return new SavesPage(); }

// FF7L_SMOKE: the slots and the save files read (no recovery: the smoke changes nothing)
std::string saves_refresh() {
    if (!started()) return "the launcher has not started";
    const Model m = read_model(core().paths, false);
    log("smoke: saves: slot %d current, %zu save file(s)", m.current,
        (size_t)std::count_if(m.files.begin(), m.files.end(), [](const std::optional<std::string> &d) { return d.has_value(); }));
    return "";
}

}  // namespace ff7l::ui
