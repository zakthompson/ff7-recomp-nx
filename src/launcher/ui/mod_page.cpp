// mod_page.cpp: a catalog mod's page (LauncherActivity.modPage, :1508-1565; design §2.3), pushed over the TabFrame: the
// preview (fetched and decoded on the pool, LauncherActivity.loadPreview :1567-1593, then made a texture on the main
// thread), what the catalog says of the mod, what it needs, the conflicts an install would bring (installed: its own notes
// from the Mods page's latest conflict report, core().conflicts), and its one action: Install, "Update to <v>", Remove,
// or its place in the queue (Downloads). Also the install and remove steps every page uses: install_mods (installMods
// :1597-1617, enqueue :1630-1638) and uninstall_catalog_mod (uninstall :1656-1672).
//
// Pointers: a catalog refresh replaces every CatalogMod (app.hpp refresh_catalogs), so the page and its dialogs keep the
// mod's id and look it up again when a button is pressed.
#include <borealis.hpp>

#include <algorithm>
#include <memory>

#include "conflict_checker.hpp"
#include "install_plan.hpp"
#include "fsutil.hpp"
#include "log.hpp"
#include "mod_library.hpp"
#include "uninstall.hpp"
#include "ui/app.hpp"
#include "ui/ui_util.hpp"

namespace ff7l::ui {

namespace {

constexpr int PREVIEW_MAX_W = 1600;   // LauncherActivity.java:1585 (while width / sample > 1600)

std::string size_text(const CatalogMod &m) { return m.size_kb > 0 ? ModDownloader::human(m.size_kb * 1024) : ""; }   // ModCatalog.java:63

// A scrolling column for a pushed page or a dialog. NATURAL: the D-pad scrolls the text too, not only from one
// focusable view to the next (a mod's description has none).
brls::ScrollingFrame *scroller(brls::Box *content) {
    auto *sf = new brls::ScrollingFrame();
    sf->setScrollingBehavior(brls::ScrollingBehavior::NATURAL);
    sf->setFocusable(true);
    sf->setGrow(1.0f);
    sf->setContentView(content);
    return sf;
}

// The warnings of a conflict check, serious ones first (warningList, :1619-1628), and a footer
brls::Box *warning_list(std::vector<ConflictChecker::Warning> warn, const std::string &footer) {
    std::stable_partition(warn.begin(), warn.end(), [](const ConflictChecker::Warning &w) { return w.serious; });
    auto *col = new brls::Box(brls::Axis::COLUMN);
    col->setPadding(24, 30, 8, 30);
    for (const ConflictChecker::Warning &w : warn)
        col->addView(w.serious ? color_line("Warning: " + w.text, warn_color(), 18) : text_line("\xE2\x80\xA2 " + w.text, false, 18));
    if (!footer.empty()) col->addView(text_line(footer, true, 15));
    return col;
}

void enqueue(const std::vector<std::string> &ids) {   // :1630-1638 (install_plan's enqueue)
    // U2: the toast counts the mods the queue took, not those already waiting or running there
    const std::string said = enqueue_toast(ff7l::enqueue(core().catalog, *core().queue, ids));
    if (!said.empty()) toast(said);
}

class ModPage : public LifeBox {
public:
    explicit ModPage(const std::string &id) : id_(id) {
        setPadding(10, PAGE_SIDES, 20, PAGE_SIDES);   // a ScrollingFrame's content is its own layout root: no re-entry here
        const CatalogMod *m = core().catalog.by_id(id_);
        if (m && !m->preview.empty()) add_preview(m->preview);   // made once: a rebuild keeps it (its pool job holds it)
        body_ = new brls::Box(brls::Axis::COLUMN);
        addView(body_);
        build();
        listen_ = listen([this](Change ch) {
            if (ch == Change::Catalog && !busy().catalog) rebuild_later();   // the refresh is applied: new pointers
            if (ch == Change::Queue) refresh_action();
            if (ch == Change::Conflicts) {   // the Mods page's report came (or went): an installed mod's notes
                const CatalogMod *mod = core().catalog.by_id(id_);
                if (mod && core().catalog.installed_of(*mod)) rebuild_later();
            }
            if (ch == Change::Library) {   // a mod installed, removed or trimmed: a new file to read, so one warm-up more
                if (warm_ == PageWarm::Ended) warm_ = PageWarm::NotAsked;
                if (warm_ == PageWarm::Running) library_changed_ = true;   // the running one may have missed it
                rebuild_later();
            }
        });
    }
    ~ModPage() override { unlisten(listen_); }

private:
    std::string id_;
    int listen_ = 0;
    brls::Box *body_ = nullptr;   // everything but the preview: rebuilt when the catalog, the queue or the library changes
    brls::DetailCell *action_ = nullptr;
    std::string action_key_;
    bool rebuild_pending_ = false;
    PageWarm warm_ = PageWarm::NotAsked;   // the warm-up build() asks for the conflict warnings (U3)
    bool library_changed_ = false;         // Change::Library while that warm-up ran: it ends as NotAsked (one more)

    void rebuild_later() {   // never from a view's own callback: the cells are freed by the rebuild
        if (rebuild_pending_) return;
        rebuild_pending_ = true;
        std::weak_ptr<bool> tok = life().token();
        brls::sync([this, tok]() {
            auto a = tok.lock();
            if (!a || !*a) return;
            rebuild_pending_ = false;
            const bool had_focus = brls::Application::getCurrentFocus() == action_;
            if (had_focus) {
                // Off the action row before it is freed (R5 fix round 1; borealis' ~View does not clear the focus, so
                // a focus left on it was used after the free by the next giveFocus). giveFocus(scroller) alone kept it
                // there: the NATURAL scroller's default focus is its content's last focused view, the action row, and
                // its top-most search hit-tests Boxes whether focusable or not. With body_ GONE for the moment both
                // skip it (Box::getDefaultFocus and Box::hitTest return nothing for a view not VISIBLE), so the focus
                // goes to the scroller or this page's box: live views outside body_.
                body_->setVisibility(brls::Visibility::GONE);
                brls::Application::giveFocus(getParent());
                body_->setVisibility(brls::Visibility::VISIBLE);
                if (brls::Application::getCurrentFocus() == action_) log("launcher: mod page: the focus could not leave the action row");
            }
            body_->clearViews(true);
            action_ = nullptr;
            action_key_.clear();
            build();
            if (had_focus) brls::Application::giveFocus(action_ ? static_cast<brls::View *>(action_) : getParent());
        });
    }

    void build() {
        Core &c = core();
        const CatalogMod *m = c.catalog.by_id(id_);
        if (!m) {
            body_->addView(text_line("This mod is no longer in your catalogs.", true, 18));
            return;
        }
        // the action first, so A is one press away (the Java's dialog buttons are at its bottom)
        action_ = new brls::DetailCell();
        body_->addView(action_);
        refresh_action();

        std::string head;   // :1516-1522
        if (!m->author.empty()) head += "by " + m->author + "\n";
        head += (m->category.empty() ? "" : m->category + "  \xC2\xB7  ") + std::string("version ") + (m->version_text.empty() ? "?" : m->version_text);
        if (!m->release_date.empty()) head += "  \xC2\xB7  " + (m->release_date.size() > 10 ? m->release_date.substr(0, 10) : m->release_date);
        if (!size_text(*m).empty()) head += "  \xC2\xB7  " + size_text(*m);
        head += "\nfrom " + m->catalog;
        body_->addView(text_line(head, true, 16));
        const Installed *in = c.catalog.installed_of(*m);
        if (in) body_->addView(color_line("Installed: version " + in->version + " (" + in->file + ")", nvgRGB(0x80, 0xD0, 0x90), 16));
        if (!m->description.empty()) body_->addView(text_line(m->description, false, 18));
        if (!m->release_notes.empty()) {
            body_->addView(text_line("Release notes", false, 18));
            body_->addView(text_line(m->release_notes, true, 16));
        }
        if (!m->tags.empty()) {
            std::string t;
            for (size_t i = 0; i < m->tags.size(); i++) t += (i ? ", " : "") + m->tags[i];
            body_->addView(text_line("Tags: " + t, true, 15));
        }
        for (const auto &req : m->requirements) {   // :1529-1534
            const CatalogMod *rm = c.catalog.by_id(req.first);
            const std::string what = rm ? rm->name : (req.second.empty() ? req.first : req.second);
            const bool have = rm && c.catalog.installed_of(*rm);
            const std::string line = "Needs: " + what + (have ? " (installed)" : rm ? " (installed with it)" : " (not in your catalogs)");
            body_->addView(have ? text_line(line, true, 16) : color_line(line, warn_color(), 16));
        }
        if (!in) {   // :1535-1540 the conflicts an install would bring (an installed mod's own: below)
            std::vector<const CatalogMod *> batch;
            add_with_requirements(c.catalog, *m, batch, 0);
            ModLibrary lib(c.paths);
            set_language(lib);
            std::vector<ConflictChecker::Warning> warn;
            std::string note;
            if (mod_page_conflicts(c.catalog, lib, batch, warm_, &warn, &note)) {
                for (const ConflictChecker::Warning &w : warn)
                    body_->addView(color_line((w.serious ? "Warning: " : "Possible conflict: ") + w.text, w.serious ? warn_color() : note_color(), 16));
            } else {   // an installed mod's info is not read yet (the cache is in memory only): read, then shown again
                // U3: "Checking…" until the warm-up ends; a mod still not cached then says its conflicts were not checked
                body_->addView(text_line(note, true, 16));
                if (warm_ == PageWarm::NotAsked) {   // once per page and library change: a file that keeps changing cannot loop it
                    warm_ = PageWarm::Running;
                    std::weak_ptr<bool> tok = life().token();
                    warm_mods([this, tok]() {
                        auto a = tok.lock();
                        if (!a || !*a) return;
                        warm_ = library_changed_ ? PageWarm::NotAsked : PageWarm::Ended;
                        library_changed_ = false;
                        rebuild_later();
                    });
                }
            }
        } else {
            // L14: this mod's own notes from the Mods page's latest report (upstream's modPage today, LauncherActivity.java
            // :1423-1425); no report yet, or none for it: nothing, and no check is started here. The Java's "↕ " lead is
            // the "• " of the Mods page's conflict list: the Switch's shared font is not known to have U+2195 (the Mods
            // page's "Moving:" replaced that arrow, Q-M4b-4 run 2 R2-3)
            for (const std::string &s : ConflictChecker::notes_of(c.conflicts.get(), in->file))
                body_->addView(color_line("\xE2\x80\xA2 " + s, note_color(), 16));
        }
        const std::string browser = link_kind_message(*m);
        if (!browser.empty()) body_->addView(color_line(browser, warn_color(), 16));   // ModDownloader.java:112's text (no browser here)
    }

    // The one action (:1551-1555): the queue's label (to Downloads), Install, "Update to <v>", or Remove
    void refresh_action() {
        if (!action_) return;
        Core &c = core();
        const CatalogMod *m = c.catalog.by_id(id_);
        if (!m) return;
        const std::vector<DownloadQueue::Item> items = c.queue->snapshot();
        const DownloadQueue::Item *q = pending_item(items, id_);
        const Installed *in = c.catalog.installed_of(*m);
        std::string key, label;
        if (q) { key = "queue"; label = queue_label(*q, false, m->version_text) + " (Downloads)"; }
        else if (!in && link_kind_message(*m).empty()) { key = label = "Install"; }
        else if (in && c.catalog.update_available(*m)) { key = "update"; label = "Update to " + m->version_text; }
        else if (in) { key = label = "Remove"; }
        else { key = "none"; label = "Can't be downloaded here"; }
        action_->setText(label);
        if (key == action_key_) return;   // the same action: the label only (a download's percent)
        action_key_ = key;
        const std::string id = id_;
        action_->registerClickAction([id, key](brls::View *) {
            const CatalogMod *mm = core().catalog.by_id(id);
            if (!mm) return true;
            if (key == "queue") open_downloads();
            else if (key == "Install" || key == "update") install_mods({mm});
            else if (key == "Remove") uninstall_catalog_mod(id);
            return true;
        });
    }

    void add_preview(const std::string &url) {   // loadPreview (:1567-1593): the file cached, then decoded on the pool
        auto *img = new FitImage();   // at its shape, at the left, nothing beside it (Q-M4b-4 F8)
        img->setHeight(260);   // :1513 setMaxHeight(dp(260))
        img->setScalingType(brls::ImageScalingType::FIT);
        img->setMarginBottom(8);
        addView(img);
        auto px = std::make_shared<Rgba>();
        auto ok = std::make_shared<bool>(false);
        run_bg(life(), [url, px, ok]() {
            PreviewCache pc(core().paths, ModDownloader::get);   // curl aborts at request_shutdown (M4b-R25)
            std::string err;
            *ok = pc.fetch(url, &err) && PreviewCache::decode(pc.file_for(url), PREVIEW_MAX_W, *px);
            if (!*ok) log("launcher: preview %s: %s", url.c_str(), err.empty() ? "not decoded" : err.c_str());
        }, [img, px, ok]() {
            if (*ok) set_rgba(img, px->w, px->h, px->px.data());
            else img->setVisibility(brls::Visibility::GONE);
        });
    }
};

}  // namespace

void open_mod_page(const std::string &id) {
    const CatalogMod *m = core().catalog.by_id(id);
    if (!m) return;
    auto *frame = new brls::AppletFrame(scroller(new ModPage(id)));
    frame->setTitle(m->name);
    brls::Application::pushActivity(new brls::Activity(frame));
}

namespace {

// install_mods once the batch is known: ids, looked up again (a catalog refresh may have come between). warmed: the library
// was warmed for this install already (a mod still not cached then is one whose file changed meanwhile: its warnings are
// left out rather than waiting again, and the log says so).
void install_ids(const std::vector<std::string> &wanted_ids, bool warmed) {
    Core &c = core();
    std::vector<const CatalogMod *> wanted;
    for (const std::string &id : wanted_ids)
        if (const CatalogMod *m = c.catalog.by_id(id)) wanted.push_back(m);
    const std::vector<const CatalogMod *> todo = install_batch(c.catalog, *c.queue, wanted);
    if (todo.empty()) return;
    std::vector<std::string> ids;
    for (const CatalogMod *m : todo) {
        // the Mod Trimmer has this mod's file open (its dry run or its run): its update waits (the queue would replace
        // the file under it)
        const Installed *in = c.catalog.installed_of(*m);
        if (in && busy().is_trimming(in->file)) {
            message("Not now: " + m->name + " is being trimmed. Wait for the trim to finish.");
            return;
        }
        ids.push_back(m->id);
    }
    // the conflict check never runs on a cold mod-info cache (review Important 2): the library is warmed first
    ModLibrary lib(c.paths);
    set_language(lib);
    std::vector<ConflictChecker::Warning> warn;
    if (!install_warnings(c.catalog, lib, todo, &warn)) {
        if (!warmed) {
            if (busy().reading_mods > 0) toast("Checking your installed mods first\xE2\x80\xA6");
            warm_mods([ids]() { install_ids(ids, true); });
            return;
        }
        log("launcher: install: a mod changed while it was read; its conflict notes are left out");
        ModLibrary partial(c.paths);
        set_language(partial);
        partial.load(true);
        warn = ConflictChecker::before_install(c.catalog.view(), partial, todo);
    }
    if (warn.empty()) {
        enqueue(ids);
        return;
    }
    brls::Box *list = warning_list(warn, "Catalogs do not list the files inside a mod, so this is a guess from what the mods are. "
                                         "After the download, the Mods page shows the exact files they share.");   // :1612-1613
    list->addView(text_line("Possible conflicts", false, 22), 0);   // the Java's dialog title (:1611)
    auto *dialog = new brls::Dialog(dialog_content(list, warn.size() > 3));
    dialog->addButton("Cancel", []() {});
    dialog->addButton(ids.size() == 1 ? "Install anyway" : "Install all anyway", [ids]() { enqueue(ids); });
    dialog->open();
}

}  // namespace

void install_mods(const std::vector<const CatalogMod *> &wanted) {   // :1597-1617
    std::vector<std::string> ids;
    for (const CatalogMod *m : wanted) ids.push_back(m->id);
    install_ids(ids, false);
}

void uninstall_catalog_mod(const std::string &id) {   // :1656-1672
    Core &c = core();
    const CatalogMod *m = c.catalog.by_id(id);
    if (!m) return;
    const Installed *in = c.catalog.installed_of(*m);
    if (!in) return;
    if (pending_item(c.queue->snapshot(), id)) {
        message(m->name + " is in Downloads; cancel it there first.");
        return;
    }
    const std::string name = m->name, file = in->file;
    confirm("Remove " + name + "? Its file is deleted from the device.", "Remove", [name, file]() {
        if (busy().is_trimming(file)) { message("Not now: " + name + " is being trimmed."); return; }
        if (busy().reading_mods > 0) { message("Not now: the launcher is reading your mods. Try again in a moment."); return; }
        if (busy().cache_clear) { message("Not now: the mod cache is being cleared. Try again in a moment."); return; }
        ModLibrary lib(core().paths);
        std::string err;
        if (!uninstall(core().paths, lib, core().catalog, file, &err)) message("Could not remove " + name + ": " + err);
        delete_removed(name);   // its files, on the pool
        changed(Change::Library);
    });
}

}  // namespace ff7l::ui
