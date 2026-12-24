// get_mods_tab.cpp: Get mods (LauncherActivity.catalogPage, fillCatalogList and catalogRow, :1100-1316; design §2.3),
// laid out as the Java's: the controls on the left (the count, Search, the list shown, Refresh, "Update all (n)",
// Downloads with the queue's progress line, the catalogs' problems), the matching mods on the right, in a RecyclerFrame
// (the catalogs hold hundreds of mods: only the rows on screen are views). A row opens the mod's page (mod_page.cpp),
// where Install is; its detail is Install / Update / Installed, or its place in the queue (fillAction, :1317-1336).
//
// The lists: All, Latest, Installed, Updates (when any exist), then the 14 categories of ModCatalog::categories() that have
// mods, each with its count (:1159-1185). The search (M4b-R26, ModCatalog::search) narrows every one of them, as the
// Java's search(query, category, installedOnly) does: Latest, Installed and Updates filter search's result here (Task 6's
// ModCatalog has no installedOnly), and a category passes to search. Mods with no category, or one outside the 14, are
// under All only (the Java's list shows the 14 alone).
//
// The catalogs are refreshed on the pool at the page's first show in a launcher run (refresh(false): a day's cache) and
// by Refresh (refresh(true)); app.cpp's refresh_catalogs applies the result on the main thread. The page keeps ids, never
// CatalogMod pointers, across a change.
#include <borealis.hpp>

#include <algorithm>
#include <map>
#include <memory>

#include "fsutil.hpp"
#include "log.hpp"
#include "ui/app.hpp"
#include "ui/launcher_host.hpp"
#include "ui/ui_util.hpp"

namespace ff7l::ui {

namespace {

enum class List { All, Latest, Installed, Updates, Category };

// What the page shows, kept for the launcher run (the Java's catQuery, catCategory, catLatest, ... fields). Leaked: no
// destructor runs at the process exit.
struct Shown {
    std::string query, category;
    List view = List::All;
    bool refreshed = false;   // the first show's refresh(false) has been asked
};
Shown &shown() {
    static Shown *s = new Shown();
    return *s;
}

// The list for what is shown (fillCatalogList, :1222-1246)
std::vector<const CatalogMod *> found() {
    const ModCatalog &cat = core().catalog;
    const Shown &s = shown();
    std::vector<const CatalogMod *> out = cat.search(s.query, s.view == List::Category ? s.category : "");
    if (s.view == List::Installed || s.view == List::Updates)
        out.erase(std::remove_if(out.begin(), out.end(), [&](const CatalogMod *m) {
            return s.view == List::Installed ? !cat.installed_of(*m) : !cat.update_available(*m);
        }), out.end());
    if (s.view == List::Latest)   // ModCatalog.newestFirst (:337-340): newest release first, undated last
        std::stable_sort(out.begin(), out.end(), [](const CatalogMod *a, const CatalogMod *b) {
            return ModCatalog::date_key(b->release_date) < ModCatalog::date_key(a->release_date);
        });
    return out;
}

// The lists to pick from, as "<label>  <count>" (category(), :1248-1276), and what each shows
struct Choice { std::string label; List view; std::string category; };
std::vector<Choice> choices() {
    const ModCatalog &cat = core().catalog;
    const int total = (int)cat.mods.size();
    std::vector<Choice> c;
    c.push_back({"All  " + std::to_string(total), List::All, ""});
    c.push_back({"Latest  " + std::to_string(total), List::Latest, ""});
    c.push_back({"Installed  " + std::to_string(cat.installed().size()), List::Installed, ""});
    const size_t ups = cat.updates().size();
    if (ups > 0 || shown().view == List::Updates) c.push_back({"Updates  " + std::to_string(ups), List::Updates, ""});
    std::map<std::string, int> counts;   // the 14 known categories only (:1181-1185); category_counts also lists others
    for (const auto &kv : cat.category_counts()) counts[lower_ascii(kv.first)] += kv.second;
    for (const std::string &k : ModCatalog::categories()) {
        auto it = counts.find(lower_ascii(k));
        if (it != counts.end() && !k.empty()) c.push_back({k + "  " + std::to_string(it->second), List::Category, k});
    }
    return c;
}

std::string shown_label() {
    for (const Choice &c : choices())
        if (c.view == shown().view && (c.view != List::Category || c.category == shown().category)) return c.label;
    return "All";
}

// A row's detail: its place in the queue, else Install / Update / Installed (fillAction, :1317-1336)
std::string action_label(const CatalogMod &m, const std::vector<DownloadQueue::Item> &items) {
    if (const DownloadQueue::Item *q = pending_item(items, m.id)) return queue_label(*q, false, m.version_text);
    const ModCatalog &cat = core().catalog;
    if (!cat.installed_of(m)) return "Install";
    if (cat.update_available(m)) return "Update";
    return std::string(ICON_CHECK) + " Installed";   // Material check (ui_util.hpp); the shared font has no U+2713
}

class Rows : public brls::RecyclerDataSource {
public:
    std::vector<std::string> ids;   // the mods shown, by id (a refresh frees the catalog's records)
    std::string empty_text;
    std::map<int, brls::DetailCell *> cells;   // row -> the cell last given that row (cells are reused)

    int numberOfRows(brls::RecyclerFrame *, int) override { return ids.empty() ? 1 : (int)ids.size(); }   // never 0 rows
    // (borealis' selectRowAt reads the frame of the row it focuses)

    brls::RecyclerCell *cellForRow(brls::RecyclerFrame *recycler, brls::IndexPath index) override {
        auto *cell = dynamic_cast<brls::DetailCell *>(recycler->dequeueReusableCell("Mod"));
        cells[index.row] = cell;
        if (ids.empty()) {
            cell->setText(empty_text);
            cell->setDetailText("");
            return cell;
        }
        fill(cell, (size_t)index.row, core().queue->snapshot());
        return cell;
    }

    void fill(brls::DetailCell *cell, size_t row, const std::vector<DownloadQueue::Item> &items) {
        const CatalogMod *m = row < ids.size() ? core().catalog.by_id(ids[row]) : nullptr;
        if (!m) return;
        std::string name = m->name;
        // Latest: the date first (catalogRow :1289)
        if (shown().view == List::Latest && !ModCatalog::date_key(m->release_date).empty())
            name = ModCatalog::date_key(m->release_date).substr(0, 10) + "  " + name;
        cell->setText(name);
        cell->setDetailText(action_label(*m, items));
    }

    void didSelectRowAt(brls::RecyclerFrame *, brls::IndexPath index) override {
        if (index.row < 0 || index.row >= (int)ids.size()) return;
        open_mod_page(ids[(size_t)index.row]);
    }
};

// The controls' column (Q-M4b-4 F5: 400 wide, beside a 410 sidebar, left the mods' names ~310 px). With the 250 sidebar
// (ui_util.hpp) the list is 1280 - 250 - 280 = 750 wide, a name ~540 px (about 50 characters at 22 px)
constexpr float CONTROLS_WIDTH = 280;

class GetModsPage : public LifeBox {
public:
    GetModsPage() : LifeBox(brls::Axis::ROW) {
        setGrow(1.0f);
        auto *left = new brls::Box(brls::Axis::COLUMN);
        left->setPadding(20, 8, 20, 16);
        auto *left_scroll = new brls::ScrollingFrame();
        left_scroll->setWidth(CONTROLS_WIDTH);
        left_scroll->setContentView(left);
        addView(left_scroll);
        back_to_sidebar(left_scroll);

        head_ = new brls::Header();
        head_->setTitle("Get mods");
        left->addView(head_);

        auto *search = new brls::DetailCell();
        search_ = search;
        search->setText("Search");
        search->registerClickAction([this](brls::View *) {
            std::weak_ptr<bool> tok = life().token();
            host::text_input("Search by name, author or tag", shown().query, 64, [this, tok](const std::string &q) {
                auto a = tok.lock();
                shown().query = jtrim(q);
                log("launcher: get mods: search '%s'", shown().query.c_str());
                if (a && *a) fill_list();
            });
            return true;
        });
        left->addView(search);

        list_cell_ = new brls::DetailCell();
        list_cell_->setText("Show");
        list_cell_->registerClickAction([this](brls::View *) {
            const std::vector<Choice> c = choices();
            std::vector<std::string> labels;
            int at = 0;
            for (size_t i = 0; i < c.size(); i++) {
                labels.push_back(c[i].label);
                if (c[i].view == shown().view && c[i].category == shown().category) at = (int)i;
            }
            std::weak_ptr<bool> tok = life().token();
            pick("Show", labels, at, [this, tok, c](int i) {
                auto a = tok.lock();
                if (!a || !*a || i < 0 || i >= (int)c.size()) return;
                shown().view = c[(size_t)i].view;
                shown().category = c[(size_t)i].category;
                fill_list();
            });
            return true;
        });
        left->addView(list_cell_);

        refresh_cell_ = new brls::DetailCell();
        refresh_cell_->setText(std::string(ICON_REFRESH) + " Refresh");   // :1118
        refresh_cell_->registerClickAction([](brls::View *) {
            if (!refresh_catalogs(true, true)) toast("Checking the mod catalogs");
            return true;
        });
        left->addView(refresh_cell_);

        update_all_ = new brls::DetailCell();
        update_all_->registerClickAction([](brls::View *) {
            install_mods(core().catalog.updates());   // :1117
            return true;
        });
        left->addView(update_all_);

        downloads_ = new brls::DetailCell();
        downloads_->setText("Downloads");
        downloads_->registerClickAction([](brls::View *) {
            open_downloads();
            return true;
        });
        left->addView(downloads_);

        status_ = text_line("", true, 15);
        left->addView(status_);
        problems_ = color_line("", nvgRGB(0xFF, 0x80, 0x80), 14);   // :1231 0xFFFF8080
        left->addView(problems_);

        recycler_ = new brls::RecyclerFrame();
        recycler_->setGrow(1.0f);
        // the list's own padding (RecyclerFrame lays its rows out itself); in a row page, so its parent's padding is never
        // added twice (downloads_page.cpp's note on borealis' re-entrant layout)
        recycler_->setPadding(20, PAGE_SIDES, 20, 10);
        recycler_->estimatedRowHeight = 70;
        recycler_->registerCell("Mod", []() { return new brls::DetailCell(); });
        rows_ = new Rows();
        recycler_->setDataSource(rows_);   // freed by the RecyclerFrame
        addView(recycler_);
        back_to_sidebar(recycler_);

        show_controls();
        fill_list();
        listen_ = listen([this](Change c) {
            if (c == Change::Conflicts || c == Change::CacheSize) return;   // the Mods page's report, Settings' size: not shown here
            if (c == Change::Queue) {
                show_controls();
                relabel();
                return;
            }
            show_controls();
            if (busy().catalog) return;   // a refresh has started: the list stays until it is applied
            // a refresh applied: a new list; a mod installed or removed: a new list only where that changes its rows
            // (a reload starts the list at its top)
            if (c == Change::Catalog || shown().view == List::Installed || shown().view == List::Updates) fill_list();
            else relabel();
        });
        if (!shown().refreshed) {   // the page's first show in this launcher run: catalogs older than a day
            shown().refreshed = true;
            refresh_catalogs(false, false);
        }
    }
    ~GetModsPage() override { unlisten(listen_); }

private:
    brls::Header *head_ = nullptr;
    brls::DetailCell *search_ = nullptr, *list_cell_ = nullptr, *refresh_cell_ = nullptr, *update_all_ = nullptr,
                     *downloads_ = nullptr;
    brls::Label *status_ = nullptr, *problems_ = nullptr;
    brls::RecyclerFrame *recycler_ = nullptr;
    Rows *rows_ = nullptr;
    int listen_ = 0;

    // The left column in place (no view is freed: one may have the focus)
    void show_controls() {
        const ModCatalog &cat = core().catalog;
        const size_t total = cat.mods.size();
        head_->setSubtitle(std::to_string(total) + (total == 1 ? " mod" : " mods"));   // :1113
        search_->setDetailText(shown().query.empty() ? "" : shown().query);
        list_cell_->setDetailText(shown_label());
        refresh_cell_->setDetailText(busy().catalog ? "checking\xE2\x80\xA6" : "");
        const size_t ups = cat.updates().size();
        update_all_->setText("Update all (" + std::to_string(ups) + ")");
        update_all_->setVisibility(ups > 0 ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
        int pending = 0;   // Downloads (n) (updateStatus :1471)
        for (const DownloadQueue::Item &it : core().queue->snapshot())
            if (it.state == DownloadQueue::State::QUEUED || it.state == DownloadQueue::State::RUNNING) pending++;
        downloads_->setDetailText(pending > 0 ? std::to_string(pending) : "");
        // the progress line: the catalog check ("Checking the mod catalogs", :1119), then the queue's (Home's line)
        const std::string q = queue_line();
        std::string line = busy().catalog ? "Checking the mod catalogs\xE2\x80\xA6" : "";
        if (!q.empty()) line += (line.empty() ? "" : "\n") + q;
        status_->setText(line);
        status_->setVisibility(line.empty() ? brls::Visibility::GONE : brls::Visibility::VISIBLE);
        std::string problems = catalog_problems();
        if (problems.empty() && total == 0)   // the cached catalogs' own (:1229-1232)
            for (const Subscription &s : cat.subs)
                if (!s.error.empty()) problems += (problems.empty() ? "" : "\n") + s.name + ": " + s.error;
        problems_->setText(problems);
        problems_->setVisibility(problems.empty() ? brls::Visibility::GONE : brls::Visibility::VISIBLE);
    }

    void relabel() {   // the rows on screen, in place (the focus stays)
        const std::vector<DownloadQueue::Item> items = core().queue->snapshot();
        for (auto &rc : rows_->cells)
            if (!rows_->ids.empty() && rc.second->getIndexPath().row == rc.first) rows_->fill(rc.second, (size_t)rc.first, items);
    }

    bool focus_inside() const {
        for (brls::View *v = brls::Application::getCurrentFocus(); v; v = v->hasParent() ? v->getParent() : nullptr)
            if (v == recycler_) return true;
        return false;
    }

    void fill_list() {
        std::vector<std::string> ids;
        for (const CatalogMod *m : found()) ids.push_back(m->id);
        rows_->ids = ids;
        rows_->empty_text = core().catalog.mods.empty() ? "No catalog loaded yet. Check the internet connection and press Refresh."
                                                        : "Nothing matches.";   // :1230, :1236
        rows_->cells.clear();
        show_controls();
        const bool had = focus_inside();
        recycler_->setDefaultCellFocus(brls::IndexPath(0, 0));   // a new list starts at its top (:1245)
        recycler_->reloadData();
        if (had) brls::Application::giveFocus(recycler_);
    }
};

}  // namespace

brls::View *get_mods_tab() { return new GetModsPage(); }

// FF7L_SMOKE: the lists and their counts, each list's search, and the rows' labels (no network: the cached catalogs)
std::string get_mods_refresh() {
    if (!started()) return "the launcher has not started";
    const std::vector<Choice> c = choices();
    if (c.size() < 3) return "fewer than three lists";
    const Shown keep = shown();
    size_t rows = 0;
    for (const Choice &ch : c) {
        shown().view = ch.view;
        shown().category = ch.category;
        rows += found().size();
    }
    shown() = keep;
    const std::vector<DownloadQueue::Item> items = core().queue->snapshot();
    for (const CatalogMod *m : found()) (void)action_label(*m, items);
    log("smoke: get_mods: %zu list(s), %zu row(s) in all, %zu mod(s)", c.size(), rows, core().catalog.mods.size());
    return "";
}

}  // namespace ff7l::ui
