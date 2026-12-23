// mods_tab.cpp: Mods (LauncherActivity.modsPage, modRow, options, trimMod, runTrim and the profile dialogs, :636-1098 and
// :3610-3782; design §2.4): the profile in use and its actions, Auto-sort, "Update all (n)", the conflict report, then
// every mod in the profile's order, each a row: A switches it on or off, X moves it (X on it, then X where it goes), Y
// opens its options (with their preview pictures; a trimmed mod's are shown read-only, with Trim… for the others), and −
// its other actions (the catalog's page, Update, Remove). Under each row: its note (version, update, options, "added
// from a file", trimmed) and what needs attention (Windows code skipped, an empty folder, its hext status line, in the
// warning colour when hext_problem is set).
//
// Every change is saved at once (saveProfile, :4056); the engine files are written at Play. Pool work: the mod-info
// warm-up (app.cpp's warm_mods), the conflict check's file reading (ConflictChecker::conflicts_json: the game's own loader;
// the Report itself is made on the main thread, since it reads the catalog), the option previews (read_mod_file and
// PreviewCache::decode_bytes) and the Mod Trimmer (run_trim). The rules are busy.hpp's: the readers (the warm-up, the
// conflict check, a trim's dry run) overlap; a trim's run waits for the warm-up and the conflict check, and they wait for
// it; a remove is refused while the mods are read; a remove and an update wait while their mod is trimmed; Play waits for
// a trim. The option previews are not counted: a read that meets a trim's rename fails, and the picture is left out.
#include <borealis.hpp>

#include <algorithm>
#include <atomic>
#include <memory>

#include "cache_refresh.hpp"
#include "conflict_checker.hpp"
#include "fsutil.hpp"
#include "json.hpp"
#include "log.hpp"
#include "mod_info.hpp"
#include "mod_library.hpp"
#include "mod_trim.hpp"
#include "mod_trimmer.hpp"
#include "uninstall.hpp"
#include "ui/app.hpp"
#include "ui/launcher_host.hpp"
#include "ui/ui_util.hpp"

namespace ff7l::ui {

namespace {

constexpr int OPTION_PREVIEW_MAX_W = 1024;   // loadOptionPreview (:1086): halved while half is still 1024 or more
NVGcolor good_color() { return nvgRGB(0x80, 0xD0, 0x90); }   // :682 0xFF80D090 (a function: nvgRGB is not constexpr)

// LauncherActivity.catalogFile (:3611-3615): a catalog mod's installed file, if it is still in the mod folder
std::string catalog_file(const std::string &mods_dir, const std::string &id) {
    const std::string f = core().catalog.view().installed_file(id);
    if (f.empty() || !(is_file(mods_dir + "/" + f) || is_dir(mods_dir + "/" + f))) return "";
    return f;
}

// profileName (:3700-3714): a name for a profile, or "" (and says why). except: the profile being renamed.
std::string profile_name(const ModLibrary &lib, const std::string &typed, const std::string &except) {
    const std::string n = ModLibrary::tidy_profile_name(typed);   // U4: cut on a character's boundary
    if (n.empty()) { message("Give the profile a name."); return ""; }
    auto base = [&](const std::string &x) {
        const std::string f = lib.profile_file(x);
        return lower_ascii(f.substr(f.find_last_of('/') + 1));
    };
    for (const std::string &x : lib.profile_names()) {
        if (!except.empty() && lower_ascii(x) == lower_ascii(except)) continue;
        if (lower_ascii(x) == lower_ascii(n) || base(x) == base(n)) {
            message("There is a profile called \xE2\x80\x9C" + x + "\xE2\x80\x9D already.");
            return "";
        }
    }
    return n;
}

// The Java's text for a trim's result and plan (trimMod :978-1008, runTrim :1050-1063) reads these JSON fields
long long jlong(const nlohmann::json &j, const char *k) { return j.contains(k) && j[k].is_number() ? j[k].get<long long>() : 0; }
std::string jstr(const nlohmann::json &j, const char *k) { return j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : ""; }

class ModsPage : public Page {
public:
    ModsPage() : lib_(core().paths) {
        brls::Box *col = column();
        auto *h = new brls::Header();
        h->setTitle("Mods");
        col->addView(h);
        profile_ = new brls::DetailCell();
        profile_->setText("Profile");
        profile_->registerClickAction([this](brls::View *) { profile_menu(); return true; });
        col->addView(profile_);
        col->addView(text_line("FF7Recomp loads the mods that are on, top first: when two change the same file, the higher one "
                               "wins. A switches a mod on or off, X moves it, Y opens its options, \xE2\x88\x92 has the rest.",
                               true, 15));   // :641-643's first sentence, then this page's buttons
        sort_ = new brls::DetailCell();
        sort_->setText("Auto-sort");
        sort_->registerClickAction([this](brls::View *) { auto_sort(); return true; });
        col->addView(sort_);
        update_all_ = new brls::DetailCell();
        update_all_->registerClickAction([](brls::View *) { install_mods(core().catalog.updates()); return true; });
        col->addView(update_all_);

        conflicts_ = new brls::Box(brls::Axis::COLUMN);   // the conflict report (:674-697)
        conflict_head_ = text_line("", false, 17);
        conflicts_->addView(conflict_head_);
        conflict_lines_ = text_line("", true, 15);
        conflicts_->addView(conflict_lines_);
        details_ = new brls::DetailCell();
        details_->setText("All details");
        details_->registerClickAction([this](brls::View *) { show_conflicts(); return true; });
        conflicts_->addView(details_);
        ui_first_ = new brls::DetailCell();
        ui_first_->setText("Put interface mods first");
        ui_first_->registerClickAction([this](brls::View *) {
            if (lib_.interface_first()) changed_here(true);
            return true;
        });
        conflicts_->addView(ui_first_);
        col->addView(conflicts_);

        list_ = new brls::Box(brls::Axis::COLUMN);
        col->addView(list_);
        reload();
        listen_ = listen([this](Change c) {
            // a mod installed, removed or trimmed (not by this page's own changes): the library read again
            if (c == Change::Library) reload_later();
            if (c == Change::Catalog && !busy().catalog) rebuild_later();   // the notes read the catalog
        });
    }
    ~ModsPage() override { unlisten(listen_); }

private:
    struct Row { std::string file; brls::DetailCell *cell; brls::Label *note; };
    ModLibrary lib_;
    brls::DetailCell *profile_ = nullptr, *sort_ = nullptr, *update_all_ = nullptr, *details_ = nullptr, *ui_first_ = nullptr;
    brls::Box *conflicts_ = nullptr, *list_ = nullptr;
    brls::Label *conflict_head_ = nullptr, *conflict_lines_ = nullptr;
    std::vector<Row> rows_;
    std::string moving_;           // X picked this mod; X on another row places it there
    bool loaded_ = false;          // lib_ holds every mod's info (no pending one)
    bool rebuild_pending_ = false, reload_pending_ = false;
    bool uncover_pending_ = false;   // a rebuild waits for the page to be on top again (covered())
    std::shared_ptr<ConflictChecker::Report> report_;
    bool checking_ = false, check_again_ = false;
    int listen_ = 0;

    // ---- the library ----------------------------------------------------------------------------------------------

    // lib_ read again (only the cached mod info on the main thread: :161-219's only_cached); when a mod's info is not
    // cached yet, the warm-up (app.cpp's warm_mods, shared with start()'s and an Install's) reads it on the pool, then
    // this runs again (warmed: a mod still not cached then, as one
    // whose file changes under it, is read here, so the page never waits on a second warm-up)
    void reload(bool warmed = false) {
        set_language(lib_);
        loaded_ = warmed ? lib_.load(false) : lib_.load(true);
        if (!loaded_ && !warmed) {
            std::weak_ptr<bool> tok = life().token();
            warm_mods([this, tok] {
                auto a = tok.lock();
                if (a && *a) reload(true);
            });
        }
        loaded_ = loaded_ || warmed;
        rebuild();
        if (loaded_) ensure_conflicts();
    }

    void reload_later() { later(reload_pending_, [this] { reload(); }); }
    void rebuild_later() { later(rebuild_pending_, [this] { rebuild(); }); }
    // f at the next frame, once however often asked, and only while the page lives: never inside a row's own callback,
    // since a rebuild frees the rows
    void later(bool &pending, std::function<void()> f) {
        if (pending) return;
        pending = true;
        std::weak_ptr<bool> tok = life().token();
        bool *flag = &pending;
        brls::sync([tok, flag, f]() {
            auto a = tok.lock();
            if (!a || !*a) return;
            *flag = false;
            f();
        });
    }

    // saveProfile (:4056-4058), then the conflicts checked again; structural: the rows rebuilt (order, membership)
    void changed_here(bool structural) {
        std::string err;
        if (!lib_.save(&err)) message("Could not save the mod list: " + err);
        ensure_conflicts();
        if (structural) rebuild_later();
        else renumber();
    }

    const Mod *mod_of(const std::string &file) const { return lib_.by_file(file); }
    Mod *mod_mut(const std::string &file) {
        for (Mod &m : lib_.mods) if (lower_ascii(m.file) == lower_ascii(file)) return &m;
        return nullptr;
    }

    // ---- the page ---------------------------------------------------------------------------------------------------

    void show_header() {
        profile_->setDetailText(lib_.active_profile());
        sort_->setVisibility(loaded_ && lib_.mods.size() > 1 ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
        const size_t ups = core().catalog.updates().size();
        update_all_->setText("Update all (" + std::to_string(ups) + ")");
        update_all_->setVisibility(ups > 0 ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
        show_conflict_box();
    }

    bool focus_in_list(std::string *file) const {
        brls::View *f = brls::Application::getCurrentFocus();
        for (const Row &r : rows_)
            if (r.cell == f) { if (file) *file = r.file; return true; }
        return false;
    }

    // Another activity (a dialog, a Dropdown, a pushed page) is over this page. borealis then holds the view that had the
    // focus when it opened (Application's focus stack) and gives it the focus back when it closes; a row freed meanwhile
    // was given the focus after it was freed: the data abort after a trim (R4-1: the "Trimmed ..." message was open when
    // Change::Library rebuilt the rows, and its OK gave the freed row the focus). Not covered before the page is shown.
    bool covered() {
        brls::Activity *mine = getParentActivity();
        if (!mine) return false;
        const std::vector<brls::Activity *> stack = brls::Application::getActivitiesStack();
        return !stack.empty() && stack.back() != mine;
    }

    // The rows are rebuilt only while the page is on top: until then every 100 ms. By then the closing activity has given
    // the row its focus back (popActivity does that first), and rebuild's own `had` moves it off the rows before they go.
    void rebuild_when_uncovered() {
        if (uncover_pending_) return;
        uncover_pending_ = true;
        std::weak_ptr<bool> tok = life().token();
        brls::delay(100, [this, tok]() {
            auto a = tok.lock();
            if (!a || !*a) return;
            uncover_pending_ = false;
            rebuild();
        });
    }

    void rebuild() {
        if (covered()) {
            show_header();
            rebuild_when_uncovered();
            return;
        }
        std::string focus_file;
        const bool had = focus_in_list(&focus_file);
        if (had) brls::Application::giveFocus(profile_);   // a stable view while the rows go
        list_->clearViews(true);
        rows_.clear();
        show_header();
        if (!loaded_) {
            list_->addView(text_line("Reading the mods\xE2\x80\xA6", true, 17));
            return;
        }
        if (lib_.mods.empty())
            list_->addView(text_line("No mods installed yet. Get mods lists 7th Heaven's catalogs.", true, 17));   // :699
        for (const Mod &m : lib_.mods) add_row(m);
        renumber();
        if (had) {
            for (const Row &r : rows_) if (lower_ascii(r.file) == lower_ascii(focus_file)) { brls::Application::giveFocus(r.cell); return; }
            if (!rows_.empty()) brls::Application::giveFocus(rows_.front().cell);
        }
    }

    // modRow's note (:711-720)
    std::string note_of(const Mod &m) const {
        const ModCatalog &cat = core().catalog;
        const Installed *from = cat.installed_entry_by_file(m.file);
        const CatalogMod *cm = cat.installed_by_file(m.file);
        const bool update = cm && cat.update_available(*cm);
        std::string note;
        auto add = [&](const std::string &s) { note += (note.empty() ? "" : ", ") + s; };
        const std::string ver = from && !from->version.empty() ? from->version : m.version;
        if (!ver.empty()) add((ver[0] == 'v' || ver[0] == 'V') ? ver : "v" + ver);
        if (update) add("update " + cm->version_text);
        if (!m.options.empty()) add(std::to_string(m.options.size()) + (m.options.size() == 1 ? " option" : " options"));
        if (!cm) add("added from a file");
        if (m.locked) add("trimmed");
        return note;
    }

    // what needs attention under the row (:761-774), and its hext status line (shown always; warning colour on a problem)
    void add_notes(brls::Box *into, const Mod &m) {
        if (!m.error.empty()) {
            into->addView(color_line("Cannot read: " + m.error, nvgRGB(0xFF, 0x80, 0x80), 15));
            return;
        }
        std::string warn;
        for (const std::string &u : m.unsupported) warn += (warn.empty() ? "" : "\n") + ("Warning: " + u + " (Windows code, skipped)");
        const std::string path = lib_.mods_dir() + "/" + m.file;
        if (is_dir(path) && list_dir(path).empty())
            warn += (warn.empty() ? "" : "\n") + std::string("Warning: This folder is empty, so it changes nothing. Remove it.");
        if (!warn.empty()) into->addView(color_line(warn, note_color(), 15));
        if (!m.hext.empty()) into->addView(m.hext_problem ? color_line("Warning: " + m.hext, warn_color(), 15) : text_line(m.hext, true, 15));
    }

    void add_row(const Mod &m) {
        auto *cell = new brls::DetailCell();
        const std::string file = m.file;
        cell->registerClickAction([this, file](brls::View *) { toggle(file); return true; });
        cell->registerAction("Move", brls::BUTTON_X, [this, file](brls::View *) { move(file); return true; });
        if (!m.options.empty())
            cell->registerAction("Options", brls::BUTTON_Y, [this, file](brls::View *) { options(file); return true; });
        cell->registerAction("More", brls::BUTTON_BACK, [this, file](brls::View *) { more(file); return true; });
        // the mod's line and its warnings under its title, the separator below them (as Save states' rows, Q-M4b-4 F6)
        brls::Label *note = text_line(note_of(m), true, 14);
        add_notes(add_row_with_note(list_, cell, note), m);
        rows_.push_back({file, cell, note});
    }

    // The load-order numbers and the on/off state, in place (a switch changes no row, only numbers)
    void renumber() {
        int pos = 0;
        for (const Row &r : rows_) {
            const Mod *m = mod_of(r.file);
            if (!m) continue;
            const bool on = m->enabled && m->error.empty();
            std::string t = (on ? std::to_string(++pos) + ".  " : "") + m->title();
            if (lower_ascii(r.file) == lower_ascii(moving_)) t = "Moving: " + t;   // being moved
            r.cell->setText(t);
            r.cell->setDetailText(!m->error.empty() ? "" : on ? "On" : "Off");
            r.cell->setDetailTextColor(brls::Application::getTheme().getColor(on ? "brls/list/listItem_value_color" : "brls/text_disabled"));
            r.note->setText(note_of(*m));
        }
    }

    // ---- the row's actions -----------------------------------------------------------------------------------------

    void toggle(const std::string &file) {   // the on/off box (:732)
        Mod *m = mod_mut(file);
        if (!m || !m->error.empty()) return;
        m->enabled = !m->enabled;
        log("launcher: mods: %s %s", file.c_str(), m->enabled ? "on" : "off");
        changed_here(false);
    }

    void move(const std::string &file) {   // X: pick, then place (the Java's ▲▼, :780-794, as one move)
        if (moving_.empty() || lower_ascii(moving_) == lower_ascii(file)) {
            moving_ = moving_.empty() ? file : "";
            if (!moving_.empty()) toast("Moving " + lib_.title_of(file) + ": press X where it goes");   // L6: never null
            renumber();
            return;
        }
        size_t from = lib_.mods.size(), to = lib_.mods.size();
        for (size_t i = 0; i < lib_.mods.size(); i++) {
            if (lower_ascii(lib_.mods[i].file) == lower_ascii(moving_)) from = i;
            if (lower_ascii(lib_.mods[i].file) == lower_ascii(file)) to = i;
        }
        const std::string moved = moving_;
        moving_.clear();
        if (from >= lib_.mods.size() || to >= lib_.mods.size()) { renumber(); return; }
        lib_.move(from, to);
        log("launcher: mods: %s moved from %zu to %zu", moved.c_str(), from + 1, to + 1);
        changed_here(true);
        // the moved mod keeps the focus (the rows are rebuilt at the next frame)
        std::weak_ptr<bool> tok = life().token();
        brls::sync([this, tok, moved]() {
            auto a = tok.lock();
            if (!a || !*a) return;
            for (const Row &r : rows_) if (lower_ascii(r.file) == lower_ascii(moved)) brls::Application::giveFocus(r.cell);
        });
    }

    void more(const std::string &file) {   // modRow's other buttons (:744-753): Info, Update, Remove
        const Mod *m = mod_of(file);
        if (!m) return;
        const ModCatalog &cat = core().catalog;
        const CatalogMod *cm = cat.installed_by_file(file);
        std::vector<std::string> labels;
        std::vector<int> what;   // 0 info, 1 update, 2 remove
        if (cm) { labels.push_back("Info"); what.push_back(0); }
        if (cm && cat.update_available(*cm) && !pending_item(core().queue->snapshot(), cm->id)) {
            labels.push_back("Update to " + cm->version_text);
            what.push_back(1);
        }
        labels.push_back("Remove");
        what.push_back(2);
        const std::string id = cm ? cm->id : "";
        std::weak_ptr<bool> tok = life().token();
        pick(m->title(), labels, 0, [this, tok, file, id, what](int i) {
            auto a = tok.lock();
            if (!a || !*a || i < 0 || i >= (int)what.size()) return;
            const CatalogMod *c = id.empty() ? nullptr : core().catalog.by_id(id);
            if (what[(size_t)i] == 0 && c) open_mod_page(id);
            else if (what[(size_t)i] == 1 && c) install_mods({c});
            else if (what[(size_t)i] == 2) remove(file);
        });
    }

    void remove(const std::string &file) {   // removeMod (:825-843)
        const Mod *m = mod_of(file);
        if (!m || file.empty() || file.find('/') != std::string::npos || file == "." || file == "..") return;
        const std::string title = m->title();
        const CatalogMod *cm = core().catalog.installed_by_file(file);
        if (cm && pending_item(core().queue->snapshot(), cm->id)) { message(title + " is in Downloads; cancel it there first."); return; }
        std::weak_ptr<bool> tok = life().token();
        confirm("Remove " + title + "?\n\nThe launcher's copy (" + file + ") is deleted from the device. "
                "A file or folder you added it from is not touched.", "Remove", [this, tok, file, title]() {
            auto a = tok.lock();
            if (!a || !*a) return;
            if (busy().is_trimming(file)) { message("Not now: " + title + " is being trimmed."); return; }
            if (busy().reading_mods > 0) { message("Not now: the launcher is reading your mods. Try again in a moment."); return; }
            if (busy().cache_clear) { message("Not now: the mod cache is being cleared. Try again in a moment."); return; }
            std::string err;
            // ff7l::uninstall: the file, its caches, its trimmed.json and catalog records, then load and save (:832-837);
            // the files themselves go on the pool (delete_removed)
            if (!uninstall(core().paths, lib_, core().catalog, file, &err)) message("Could not remove " + title + ": " + err);
            delete_removed(title);
            changed(Change::Library);   // this page reloads with the others
        });
    }

    void auto_sort() {   // :657-669
        const bool ch = lib_.auto_sort([](const Mod &m) -> std::string {
            const CatalogMod *c = m.id.empty() ? nullptr : core().catalog.by_id(m.id);
            return c ? c->category : "";
        });
        if (ch) changed_here(true);
        toast(ch ? "Sorted like 7th Heaven: by category, then each mod's own load order" : "Already in 7th Heaven's order");
    }

    // ---- profiles (:3619-3780) --------------------------------------------------------------------------------------

    void profile_menu() {
        const std::vector<std::string> names = lib_.profile_names();
        std::vector<std::string> labels;
        std::vector<int> what;   // 0 switch, 1 new, 2 rename, 3 delete (:3643-3646)
        if (names.size() > 1) { labels.push_back("Switch\xE2\x80\xA6"); what.push_back(0); }
        labels.push_back("New\xE2\x80\xA6");
        what.push_back(1);
        labels.push_back("Rename\xE2\x80\xA6");
        what.push_back(2);
        if (names.size() > 1) { labels.push_back("Delete\xE2\x80\xA6"); what.push_back(3); }
        std::weak_ptr<bool> tok = life().token();
        pick("Profile  " + lib_.active_profile(), labels, 0, [this, tok, what](int i) {
            auto a = tok.lock();
            if (!a || !*a || i < 0 || i >= (int)what.size()) return;
            switch (what[(size_t)i]) {
            case 0: switch_dialog(); break;
            case 1: new_dialog(); break;
            case 2: rename_dialog(lib_.active_profile()); break;
            case 3: delete_dialog(); break;
            }
        });
    }

    void switch_dialog() {   // :3678-3688
        const std::vector<std::string> names = lib_.profile_names();
        const std::string active = lib_.active_profile();
        std::vector<std::string> items;
        int at = 0;
        for (size_t i = 0; i < names.size(); i++) {
            const bool is = lower_ascii(names[i]) == lower_ascii(active);
            items.push_back(names[i] + (is ? "   (current)" : ""));
            if (is) at = (int)i;
        }
        std::weak_ptr<bool> tok = life().token();
        pick("Switch profile", items, at, [this, tok, names](int i) {
            auto a = tok.lock();
            if (a && *a && i >= 0 && i < (int)names.size()) switch_to(names[(size_t)i]);
        });
    }

    void switch_to(const std::string &name) {   // :3690-3698
        if (lower_ascii(name) == lower_ascii(lib_.active_profile())) return;
        std::string err;
        const std::string dir = lib_.mods_dir();
        if (!lib_.switch_profile(name, [dir](const std::string &id) { return catalog_file(dir, id); }, &err)) {
            message("Could not switch the profile: " + err);
            return;
        }
        log("launcher: profile switched to %s", name.c_str());
        ensure_conflicts();
        rebuild_later();
        toast("Profile: " + name);
    }

    void new_dialog() {   // :3726-3746 (the name from the in-app keyboard, M4b-R32)
        std::weak_ptr<bool> tok = life().token();
        host::text_input("New profile", "", 40, [this, tok](const std::string &typed) {
            auto a = tok.lock();
            if (!a || !*a) return;
            const std::string n = profile_name(lib_, typed, "");
            if (n.empty()) return;
            auto *d = ui::text_dialog("Start from the mods of \xE2\x80\x9C" + lib_.active_profile() +
                                       "\xE2\x80\x9D, or with every mod off. Your mods stay installed either way.");
            d->addButton("Cancel", []() {});
            d->addButton("Copy this one", [this, tok, n]() { auto b = tok.lock(); if (b && *b) make_profile(n, true); });
            d->addButton("All mods off", [this, tok, n]() { auto b = tok.lock(); if (b && *b) make_profile(n, false); });
            d->open();
        });
    }

    void make_profile(const std::string &n, bool copy) {
        std::string err;
        if (!lib_.new_profile(n, copy, &err)) { message("Could not make the profile: " + err); return; }
        log("launcher: profile %s made (%s)", n.c_str(), copy ? "a copy" : "every mod off");
        ensure_conflicts();
        rebuild_later();
    }

    void rename_dialog(const std::string &from) {   // :3748-3763
        std::weak_ptr<bool> tok = life().token();
        host::text_input("Rename \xE2\x80\x9C" + from + "\xE2\x80\x9D", from, 40, [this, tok, from](const std::string &typed) {
            auto a = tok.lock();
            if (!a || !*a) return;
            const std::string n = profile_name(lib_, typed, from);
            if (n.empty() || n == from) return;
            std::string err;
            if (!lib_.rename_profile(from, n, &err)) { message("Could not rename the profile: " + err); return; }
            log("launcher: profile %s renamed %s", from.c_str(), n.c_str());
            rebuild_later();
        });
    }

    void delete_dialog() {   // :3765-3782
        const std::string active = lib_.active_profile();
        std::vector<std::string> others;
        for (const std::string &x : lib_.profile_names()) if (lower_ascii(x) != lower_ascii(active)) others.push_back(x);
        if (others.empty()) return;
        std::weak_ptr<bool> tok = life().token();
        pick("Delete a profile", others, 0, [this, tok, others](int i) {
            auto a = tok.lock();
            if (!a || !*a || i < 0 || i >= (int)others.size()) return;
            const std::string x = others[(size_t)i];
            confirm("Delete the profile \xE2\x80\x9C" + x + "\xE2\x80\x9D? Only its list goes: the mods stay installed.", "Delete",
                    [this, tok, x]() {
                        auto b = tok.lock();
                        if (!b || !*b) return;
                        std::string err;
                        if (!lib_.delete_profile(x, &err)) message("Could not delete the profile: " + err);
                        rebuild_later();
                    });
        });
    }

    // ---- conflicts (ensureConflicts :858-886, showConflicts :888-898) -----------------------------------------------

    void ensure_conflicts() {
        if (!loaded_ || lib_.enabled_count() <= 1) { report_.reset(); publish(nullptr); show_conflict_box(); return; }
        // the published report is for the mods as they were: dropped now, since this page may be freed before its check
        // ends (run_job then skips done), and a mod's page shows nothing rather than notes for a mod set gone (fix round 1)
        publish(nullptr);
        // after this one, or after the trim's run (its Change::Library reloads the page, which checks again); a trim's dry
        // run does not hold it up (busy.hpp)
        if (checking_ || !busy().reading_may_start()) { check_again_ = true; return; }
        checking_ = true;
        check_again_ = false;
        show_conflict_box();
        busy().reading_mods++;
        auto json = std::make_shared<std::string>();
        const std::string profile = lib_.profile_path();
        run_job(life(), [json, profile] { *json = ConflictChecker::conflicts_json(profile); },
                [] { busy().reading_mods--; },
                [this, json] {
                    checking_ = false;
                    // the Report reads the catalog: here, on the main thread (ModCatalog's contract)
                    report_ = std::make_shared<ConflictChecker::Report>(ConflictChecker::report(*json, core().catalog.view(), lib_));
                    if (!check_again_) publish(report_);   // changed meanwhile: the next check's report is published
                    show_conflict_box();
                    if (check_again_) ensure_conflicts();   // changed meanwhile
                });
    }

    // core().conflicts replaced (null: none): a mod's catalog page lists its notes from there, also once this page is
    // freed (mod_page.cpp; LauncherActivity's one conflictReport). Only a report made for the mods as they are now.
    void publish(std::shared_ptr<const ConflictChecker::Report> r) {
        if (core().conflicts == r) return;
        core().conflicts = std::move(r);
        changed(Change::Conflicts);
    }

    void show_conflict_box() {   // :674-697
        const bool any = loaded_ && lib_.enabled_count() > 1;
        conflicts_->setVisibility(any ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
        if (!any) return;
        const ConflictChecker::Report *r = report_.get();
        details_->setVisibility(brls::Visibility::GONE);
        ui_first_->setVisibility(brls::Visibility::GONE);
        conflict_lines_->setVisibility(brls::Visibility::GONE);
        conflict_head_->setTextColor(brls::Application::getTheme().getColor("brls/text"));
        if (!r || (r->lines.empty() && checking_)) {
            conflict_head_->setText("Checking which files the enabled mods share\xE2\x80\xA6");
            return;
        }
        if (r->lines.empty()) {
            conflict_head_->setText("No conflicts: the enabled mods replace different game files.");
            conflict_head_->setTextColor(good_color());
            return;
        }
        std::string head = (r->problems > 0 ? "Warning: " + std::to_string(r->problems) + (r->problems == 1 ? " problem" : " problems") : "") +
                           (r->problems > 0 && r->overlaps > 0 ? ", " : "") +
                           (r->overlaps > 0 ? std::to_string(r->overlaps) + (r->overlaps == 1 ? " overlap" : " overlaps") + " between mods" : "") +
                           (checking_ ? "  (checking\xE2\x80\xA6)" : "");
        conflict_head_->setText(head);
        conflict_head_->setTextColor(r->problems > 0 ? warn_color() : note_color());
        std::string lines;
        for (size_t i = 0; i < r->lines.size() && i < 2; i++) lines += (i ? "\n" : "") + r->lines[i].text;
        conflict_lines_->setText(lines);
        conflict_lines_->setVisibility(brls::Visibility::VISIBLE);
        details_->setVisibility(brls::Visibility::VISIBLE);
        if (r->interface_below) ui_first_->setVisibility(brls::Visibility::VISIBLE);
    }

    void show_conflicts() {
        if (!report_) return;
        auto *col = new brls::Box(brls::Axis::COLUMN);
        col->setPadding(20, 30, 10, 30);
        col->addView(text_line("Mod conflicts", false, 22));
        for (const ConflictChecker::Warning &w : report_->lines)   // warningList (:1619-1628)
            col->addView(w.serious ? color_line("Warning: " + w.text, warn_color(), 17) : text_line("\xE2\x80\xA2 " + w.text, false, 17));
        col->addView(text_line("Where two mods replace the same game file, the one higher in the Mods list is used (X moves a "
                               "mod). Overlaps are often fine, such as a texture pack over a model pack; a Warning line means a "
                               "mod itself says something is wrong.", true, 15));   // :892-894, the Java's ▲▼ as this page's X
        auto *d = new brls::Dialog(dialog_content(col, report_->lines.size() > 3));
        d->addButton("OK", []() {});
        d->open();
    }

    // ---- options (:900-962) -----------------------------------------------------------------------------------------

    void options(const std::string &file) {
        const Mod *mp = mod_of(file);
        if (!mp || mp->options.empty()) return;
        const Mod m = *mp;
        const bool locked = m.locked.has_value();
        auto chosen = std::make_shared<OptionValues>(m.chosen);   // a working copy: Done keeps it, B drops it
        auto *col = new LifeBox(brls::Axis::COLUMN);
        col->setPadding(20, 30, 10, 30);
        col->addView(text_line(m.title(), false, 22));
        if (locked)
            col->addView(color_line("Trimmed: the files for the other choices were deleted to save space, so these options "
                                    "can't be changed. To change them, remove the mod and install it again.", note_color(), 15));
        const std::string mod_path = lib_.mods_dir() + "/" + m.file;
        for (const ModOption &o : m.options) {
            if (!o.description.empty()) col->addView(text_line(o.description, true, 14));
            const bool is_bool = o.values.empty() || lower_ascii(o.type) == "bool";
            std::vector<std::string> names;
            std::vector<int> vals;
            if (is_bool) { names = {"Off", "On"}; vals = {0, 1}; }
            else for (const auto &v : o.values) { names.push_back(v.second); vals.push_back(v.first); }
            const int now = m.value(o);
            int at = 0;
            for (size_t k = 0; k < vals.size(); k++) if (is_bool ? ((now != 0) == (vals[k] != 0)) : vals[k] == now) at = (int)k;
            brls::Image *pic = nullptr;
            bool has_previews = false;
            for (const std::string &p : o.previews) has_previews = has_previews || !p.empty();
            if (has_previews) {
                pic = new FitImage();   // FIT_START (:918), nothing beside it (Q-M4b-4 F8)
                pic->setHeight(240);   // :918 setMaxHeight(dp(240))
                pic->setScalingType(brls::ImageScalingType::FIT);
            }
            auto preview_for = [o](int value) {   // ModLibrary.Option.previewFor
                for (size_t k = 0; k < o.values.size() && k < o.previews.size(); k++) if (o.values[k].first == value) return o.previews[k];
                return std::string();
            };
            if (locked) {
                auto *cell = new brls::DetailCell();   // read-only
                cell->setText(o.name);
                cell->setDetailText(names[(size_t)at]);
                col->addView(cell);
            } else {
                auto *cell = new brls::SelectorCell();
                const std::string key = lower_ascii(o.id);
                cell->init(o.name, names, at, [chosen, key, vals, pic, preview_for, col, mod_path](int i) {
                    if (i < 0 || i >= (int)vals.size()) return;
                    (*chosen)[key] = vals[(size_t)i];
                    if (pic) load_option_preview(col, pic, mod_path, preview_for(vals[(size_t)i]));
                });
                col->addView(cell);
            }
            if (pic) {
                col->addView(pic);
                load_option_preview(col, pic, mod_path, preview_for(vals[(size_t)at]));
            }
        }
        bool previews = false;
        for (const ModOption &o : m.options) for (const std::string &p : o.previews) previews = previews || !p.empty();
        const bool long_form = m.options.size() > 3 || previews || locked;
        auto *d = new brls::Dialog(dialog_content(col, long_form));
        // R5-3 breadcrumbs: the dialog's actions in nx.log (B and the focus moves: app.cpp's focus line)
        log("launcher: mods: options of %s opened (%zu option(s), %s form%s)", file.c_str(), m.options.size(),
            long_form ? "scrolling" : "short", locked ? ", trimmed" : "");
        std::weak_ptr<bool> tok = life().token();
        d->addButton("Done", [this, tok, file, chosen]() {   // :959 saveProfile
            log("launcher: mods: options of %s: Done", file.c_str());
            auto a = tok.lock();
            if (!a || !*a) return;
            if (Mod *mm = mod_mut(file)) {
                if (!mm->locked) mm->chosen = *chosen;
                changed_here(false);
            }
        });
        if (!locked)
            d->addButton("Trim\xE2\x80\xA6", [this, tok, file, chosen]() {   // :960 saveProfile, then trimMod
                log("launcher: mods: options of %s: Trim", file.c_str());
                auto a = tok.lock();
                if (!a || !*a) return;
                Mod *mm = mod_mut(file);
                if (!mm) return;
                mm->chosen = *chosen;
                changed_here(false);
                trim(file);
            });
        d->open();
    }

    // loadOptionPreview (:1070-1098): read from inside the mod and decoded on the pool; hidden when the value has none.
    // The image's dialog may close first: its LifeBox says so.
    static void load_option_preview(LifeBox *box, brls::Image *img, const std::string &mod_path, const std::string &name) {
        if (name.empty()) { img->setVisibility(brls::Visibility::GONE); return; }
        auto px = std::make_shared<Rgba>();
        auto ok = std::make_shared<bool>(false);
        auto want = std::make_shared<std::string>(name);
        img->setVisibility(brls::Visibility::VISIBLE);
        run_bg(box->life(), [mod_path, name, px, ok]() {
            std::vector<uint8_t> bytes;
            if (!read_mod_file(mod_path, name, bytes)) return;
            *ok = PreviewCache::decode_bytes(std::string(bytes.begin(), bytes.end()), OPTION_PREVIEW_MAX_W, *px);
        }, [img, px, ok, name]() {
            log("launcher: mods: option preview %s %s", name.c_str(), *ok ? "shown" : "left out");
            if (*ok) set_rgba(img, px->w, px->h, px->px.data());
            else img->setVisibility(brls::Visibility::GONE);
        });
    }

    // ---- the Mod Trimmer (trimMod :964-1015, runTrim :1017-1068) ----------------------------------------------------

    void trim(const std::string &file) {
        const Mod *m = mod_of(file);
        if (!m || file.empty() || file.find('/') != std::string::npos) return;
        const std::string title = m->title();
        const CatalogMod *cm = core().catalog.installed_by_file(file);
        if (cm && pending_item(core().queue->snapshot(), cm->id)) { message(title + " is in Downloads; wait for it to finish first."); return; }
        // the dry run only reads: it overlaps the conflict check the options' own save has just started (review
        // Important 1); only another trim holds it up (busy.hpp)
        if (!busy().trim_dry_run_may_start()) { message("Not now: another mod is being trimmed."); return; }
        OptionValues values;   // every option's value (:974)
        for (const ModOption &o : m->options) values[lower_ascii(o.id)] = m->value(o);
        const std::string dir = lib_.mods_dir(), path = dir + "/" + file;
        busy().trimming = file;   // the dry run reads the mod: its remove and its update wait too
        trim_begin();
        toast("Checking which of " + title + "'s files your options use\xE2\x80\xA6");   // :976 (a note: nothing to press)
        auto plan = std::make_shared<std::string>();
        log("launcher: trim %s: dry run started", file.c_str());
        run_job(life(), [plan, path, values, dir] { *plan = run_trim(path, values, dir, false); },
                [plan, file] {
                    busy().trimming.clear();
                    log("launcher: trim %s: dry run answered (%zu bytes of JSON)", file.c_str(), plan->size());
                },
                [this, plan, file, title, values] { trim_confirm(*plan, file, title, values); });
    }

    void trim_confirm(const std::string &plan_json, const std::string &file, const std::string &title, const OptionValues &values) {
        const nlohmann::json plan = nlohmann::json::parse(plan_json, nullptr, false);
        const std::string err = plan.is_object() ? jstr(plan, "error") : "the trim's answer could not be read";
        const long long files = plan.is_object() ? jlong(plan, "files") : 0, bytes = plan.is_object() ? jlong(plan, "bytes") : 0;
        if (!err.empty()) {
            log("launcher: trim %s: nothing to trim: %s", file.c_str(), err.c_str());
            message("Nothing to trim: " + err + ".");
            return;
        }
        if (files == 0) {
            log("launcher: trim %s: nothing to trim (every file in use)", file.c_str());
            message("Nothing to trim: with these options " + title + " uses all of its files"
                    " (files that other settings or mods can switch on are always kept).");
            return;
        }
        std::string msg = "This deletes " + std::to_string(files) + (files == 1 ? " file" : " files") + " (" + ModTrimmer::size(bytes) +
                          ") from " + title + " for good: the files for the option choices you are not using.\n\n";
        if (plan.contains("dropped") && plan["dropped"].is_array() && !plan["dropped"].empty()) {
            const nlohmann::json &dropped = plan["dropped"];
            msg += "Folders removed: ";
            for (size_t i = 0; i < dropped.size() && i < 12; i++) msg += (i ? ", " : "") + (dropped[i].is_string() ? dropped[i].get<std::string>() : "");
            if (dropped.size() > 12) msg += ", and " + std::to_string(dropped.size() - 12) + " more";
            msg += "\n\n";
        }
        msg += "Its options are then locked to what they are now, in every profile. To change them later, remove the mod and "
               "install it again.";
        if (jstr(plan, "kind") == "iro")
            msg += "\n\nThe kept part (" + ModTrimmer::size(jlong(plan, "keptBytes")) +
                   ") is written as a new file and checked before the old one is replaced, so that much free space is needed for a moment.";
        log("launcher: trim %s: confirm opened (%lld file(s), %lld bytes)", file.c_str(), files, bytes);
        auto *d = ui::text_dialog("Trim " + title + "?\n\n" + msg);
        d->addButton("Cancel", [file]() { log("launcher: trim %s: confirm cancelled", file.c_str()); });
        std::weak_ptr<bool> tok = life().token();
        d->addButton("Trim for good", [this, tok, file, title, values]() {
            auto a = tok.lock();
            if (a && *a) run_trim_now(file, title, values);
        });
        d->open();
    }

    void run_trim_now(const std::string &file, const std::string &title, const OptionValues &values) {
        // the dry run's checks again (L5's test): an update may have been queued while the confirm was open
        const CatalogMod *cm = core().catalog.installed_by_file(file);
        const std::string why = busy().trim_run_refusal(title, cm && pending_item(core().queue->snapshot(), cm->id));
        if (!why.empty()) { message(why); return; }
        const std::string dir = lib_.mods_dir(), path = dir + "/" + file;
        busy().trimming = file;   // its remove and its update wait; Play waits
        busy().trim_writing = true;   // no new reader starts (the warm-up, the conflict check)
        trim_begin();             // mod_trim.hpp: on enqueue, before anything can cancel it (a Cancel while it waits counts)
        log("launcher: trim %s queued", file.c_str());
        auto *content = new LifeBox(brls::Axis::COLUMN);
        dialog_lines_box(content);   // S1c Task 16: as Play's dialog (ui_util.hpp dialog_line)
        brls::Label *label = dialog_line("Trimming " + title + "\xE2\x80\xA6", false, 18);
        brls::Label *pct = dialog_line(busy().trim_write_may_start() ? "" : "Waiting for the mod check to finish\xE2\x80\xA6", true, 16);
        content->addView(label);
        content->addView(pct);
        auto *prog = new brls::Dialog(content);
        prog->setCancelable(false);
        auto stop = std::make_shared<std::atomic<bool>>(false);
        // :1030; the dialog closes, the trim stops at its next step (once it is done: the delete of its old unpacked files)
        prog->addButton("Cancel", [stop]() { *stop = true; trim_cancel(); });
        prog->open();
        keep_awake(true);   // until the run has ended (below), a large archive's rewrite can take longer than the auto-sleep
        auto finished = std::make_shared<bool>(false);
        auto removing = std::make_shared<std::atomic<bool>>(false);   // the trim is done, its old unpacked files go
        tick(content, label, pct, finished, removing, title);
        auto result = std::make_shared<std::string>();
        auto mark_err = std::make_shared<std::string>();
        std::weak_ptr<bool> box = content->life().token();   // the dialog's: gone once Cancel closed it
        // The run starts once no reader has the mods open (the conflict check the options' own save started, a warm-up):
        // it waits on the main thread, then goes to the pool. The result and the library are settled whether this page
        // still lives or not (nothing below uses it); the page then reloads through Change::Library.
        after_mod_readers([result, mark_err, path, dir, file, values, finished, box, prog, title, removing, stop]() {
            log("launcher: trim %s started", file.c_str());
            run_always([result, mark_err, path, dir, file, values, removing, stop] {
                *result = run_trim(path, values, dir, true);
                const nlohmann::json r = nlohmann::json::parse(*result, nullptr, false);
                if (!r.is_object()) return;
                const bool folder = jstr(r, "kind") == "folder";
                const long long removed = jlong(r, "files");   // a stopped folder trim counts the files it did remove
                if ((jstr(r, "error").empty() || folder) && removed > 0) {
                    std::string e;
                    if (!ModTrimmer::mark(dir, file, values, jlong(r, "bytes"), &e)) *mark_err = e.empty() ? "trimmed.json not written" : e;
                    // :1050 the mod's cache and its extracted files (tens of thousands of them: paced, and Cancel stops it)
                    *removing = true;
                    CacheRefresh::remove_mod_cache(core().paths, cache_name(file), [stop] { return stop->load(); });
                }
            }, [result, mark_err, finished, box, prog, file, title] {
                *finished = true;
                keep_awake(false);
                busy().trimming.clear();
                busy().trim_writing = false;
                auto b = box.lock();
                if (b && *b && open_on_top(prog)) prog->close();   // still open (not cancelled)
                ModLibrary l(core().paths);   // :1056-1057 library.load(); saveProfile(): the locked options into the profile
                set_language(l);
                l.load();
                std::string se;
                if (!l.save(&se)) log("launcher: trim: the mod list not saved: %s", se.c_str());
                const nlohmann::json r = nlohmann::json::parse(*result, nullptr, false);
                const std::string err = r.is_object() ? jstr(r, "error") : "the trim's answer could not be read";
                const bool folder = r.is_object() && jstr(r, "kind") == "folder";
                const long long removed = r.is_object() ? jlong(r, "files") : 0, bytes = r.is_object() ? jlong(r, "bytes") : 0;
                log("launcher: trim %s: %s, %lld file(s), %lld bytes", file.c_str(), err.empty() ? "done" : err.c_str(), removed, bytes);
                changed(Change::Library);
                if (!err.empty())
                    message("Trimming " + title + " stopped: " + err + "." +
                            (folder && removed > 0 ? " " + std::to_string(removed) + " files were already removed (" + ModTrimmer::size(bytes) +
                                                         "), so its options are locked."
                                                   : " The mod is as it was."));
                else if (!mark_err->empty()) message("Trimmed " + title + ", but its options could not be locked: " + *mark_err);
                else message("Trimmed " + title + ": " + std::to_string(removed) + " files removed, " + ModTrimmer::size(bytes) +
                             " freed. Its options are locked (trimmed, on the Mods page).");
            });
        });
    }

    // the progress (trim_progress: bytes for an archive, files for a folder), every 250 ms while the dialog is open (:1032-1040)
    static void tick(LifeBox *content, brls::Label *label, brls::Label *pct, std::shared_ptr<bool> finished,
                     std::shared_ptr<std::atomic<bool>> removing, std::string title) {
        std::weak_ptr<bool> box = content->life().token();
        brls::delay(250, [box, label, pct, finished, content, removing, title]() {
            auto b = box.lock();
            if (!b || !*b || *finished) return;
            if (*removing) {   // the last step: nothing to count, no more ticks
                label->setText("Trimmed " + title + ". Removing its old unpacked files\xE2\x80\xA6");
                pct->setText("This can take a few minutes. If you cancel, the rest goes the next time you play.");
                return;
            }
            long long done = 0, total = 0;
            trim_progress(&done, &total);
            if (total > 0) pct->setText(std::to_string(std::min<long long>(100, done * 100 / total)) + "%");
            tick(content, label, pct, finished, removing, title);
        });
    }
};

}  // namespace

brls::View *mods_tab() { return new ModsPage(); }

// FF7L_SMOKE: the library (cached info only), its profile and every row's note
std::string mods_refresh() {
    if (!started()) return "the launcher has not started";
    ModLibrary lib(core().paths);
    lib.load(true);
    size_t notes = 0;
    for (const Mod &m : lib.mods) notes += core().catalog.installed_entry_by_file(m.file) ? 1 : 0;
    log("smoke: mods: %zu mod(s), %d on, profile %s, %zu from a catalog", lib.mods.size(), lib.enabled_count(),
        lib.active_profile().c_str(), notes);
    return "";
}

}  // namespace ff7l::ui
