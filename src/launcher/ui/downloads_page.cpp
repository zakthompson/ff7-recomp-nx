// downloads_page.cpp: the download queue's page (LauncherActivity.downloadsPage and downloadRow, :1355-1415; design
// §2.3), pushed over the TabFrame from Get mods: a RecyclerFrame over DownloadQueue::snapshot(), one row per item with
// its phase, percent and error. A on a row: its actions (Move up / Move down / Cancel while it waits, Cancel while it
// runs, Retry once it failed or was cancelled). X: Pause or Continue. Y: Clear finished. The rows follow the queue's
// on_changed (app.cpp's Change::Queue, through brls::sync): in place while only the progress moved, reloaded when an item
// came, went or changed state (queueChanged, :1424-1440).
#include <borealis.hpp>

#include <map>
#include <memory>

#include "log.hpp"
#include "ui/app.hpp"
#include "ui/ui_util.hpp"

namespace ff7l::ui {

namespace {

// colours as functions, not globals: nvgRGB is not constexpr, and a global would be initialised at start-up
NVGcolor failed_color() { return nvgRGB(0xFF, 0x80, 0x80); }   // :1386 0xFFFF8080
NVGcolor done_color() { return nvgRGB(0x80, 0xD0, 0x90); }

std::string size_text(const CatalogMod &m) { return m.size_kb > 0 ? ModDownloader::human(m.size_kb * 1024) : ""; }   // ModCatalog.java:63

// queueSignature (:1417-1421): what makes the rows change, not only their progress
std::string signature(const std::vector<DownloadQueue::Item> &items) {
    std::string s;
    for (const DownloadQueue::Item &q : items) s += q.id + ":" + std::to_string((int)q.state) + ":" + q.phase + ";";
    return s;
}

class Rows : public brls::RecyclerDataSource {
public:
    std::vector<DownloadQueue::Item> items;
    std::map<int, brls::DetailCell *> cells;   // row -> the cell last given that row (cells are reused)

    int numberOfRows(brls::RecyclerFrame *, int) override { return items.empty() ? 1 : (int)items.size(); }   // never 0 rows:
    // borealis' selectRowAt reads the row's frame, which an empty section does not have

    brls::RecyclerCell *cellForRow(brls::RecyclerFrame *recycler, brls::IndexPath index) override {
        auto *cell = dynamic_cast<brls::DetailCell *>(recycler->dequeueReusableCell("Row"));
        if (items.empty()) {
            cell->setText("Nothing downloading. Pick mods under Get mods.");   // :1371
            cell->setDetailText("");
        } else {
            fill(cell, items[(size_t)index.row]);
        }
        cells[index.row] = cell;
        return cell;
    }

    void didSelectRowAt(brls::RecyclerFrame *, brls::IndexPath index) override {
        if (items.empty() || index.row < 0 || index.row >= (int)items.size()) return;
        const DownloadQueue::Item q = items[(size_t)index.row];
        std::vector<std::string> labels;
        std::vector<int> what;   // 0 up, 1 down, 2 cancel, 3 retry (downloadRow :1388-1399)
        switch (q.state) {
        case DownloadQueue::State::QUEUED:
            labels = {"Move up", "Move down", "Cancel"};
            what = {0, 1, 2};
            break;
        case DownloadQueue::State::RUNNING:
            labels = {"Cancel"};
            what = {2};
            break;
        case DownloadQueue::State::FAILED:
        case DownloadQueue::State::CANCELLED:
            labels = {"Retry"};
            what = {3};
            break;
        default:
            return;
        }
        const std::string id = q.id;
        // after the Dropdown has gone (a Dropdown pops itself after its callback), and never inside this cell's click:
        // the queue's change reloads the rows
        auto *dd = new brls::Dropdown(name_of(q), labels, [](int) {}, 0, [id, what](int i) {
            if (i < 0 || i >= (int)what.size()) return;
            DownloadQueue &queue = *core().queue;
            switch (what[(size_t)i]) {
            case 0: queue.move(id, -1); break;
            case 1: queue.move(id, +1); break;
            case 2: queue.cancel(id); break;
            case 3: {   // an update the Mod Trimmer has open waits, as install_mods' does (review Minor 1; L5's test)
                const CatalogMod *m = core().catalog.by_id(id);
                const Installed *in = m ? core().catalog.installed_of(*m) : nullptr;
                const std::string why = in ? busy().retry_refusal(m->name, in->file) : std::string();
                if (!why.empty()) {
                    message(why);
                    break;
                }
                queue.retry(id);
                break;
            }
            }
        });
        brls::Application::pushActivity(new brls::Activity(dd));
    }

    static std::string name_of(const DownloadQueue::Item &q) {
        const CatalogMod *m = core().catalog.by_id(q.id);
        return m ? m->name : q.id;
    }

    static void fill(brls::DetailCell *cell, const DownloadQueue::Item &q) {   // downloadRow (:1376-1387)
        const CatalogMod *m = core().catalog.by_id(q.id);
        const std::string ver = m ? m->version_text : "";
        cell->setText(name_of(q) + (q.update ? "  (update to " + ver + ")" : ""));
        std::string line = queue_label(q, true, ver);
        if (q.state == DownloadQueue::State::QUEUED && m && !size_text(*m).empty()) line += "  \xC2\xB7  " + size_text(*m);
        cell->setDetailText(line);
        const bool bad = q.state == DownloadQueue::State::FAILED;
        cell->setDetailTextColor(bad ? failed_color() : q.state == DownloadQueue::State::DONE ? done_color()
                                                 : brls::Application::getTheme().getColor("brls/list/listItem_value_color"));
    }
};

// Q-M4b-4 F7: the rows sat PAGE_SIDES right of the page's text and ran off the right edge. borealis' RecyclerFrame lays its
// rows out from its onLayout, which Yoga's layout pass calls (the NodeLayout event); there reloadData's removeCell and
// setContentOffsetY invalidate the frame, which lays the whole tree out again from inside that pass. Yoga then goes on with
// the outer pass's cross-axis step (YGNodelayoutImpl STEP 7), which adds the parent's leading padding to the position the
// inner pass has already set: in a column page with a left padding the frame ends up at twice that padding (40 + 40),
// its rows as wide as before. So the page that holds a RecyclerFrame has no side padding: the frame's own padding (its
// rows' inset, not a Yoga padding) and the other views' margins make the sides. (Get mods' list is in a row page, whose
// cross axis is the vertical, with no top padding: it was never moved.)
void page_sides(brls::View *v) {
    v->setMarginLeft(PAGE_SIDES);
    v->setMarginRight(PAGE_SIDES);
}

class DownloadsPage : public LifeBox {
public:
    DownloadsPage() {
        setGrow(1.0f);
        setPadding(10, 0, 10, 0);   // no side padding: see page_sides
        brls::Label *intro = text_line("Mods download one at a time, top first. The launcher stays usable meanwhile. Pause stops "
                                       "them and keeps what is downloaded.", true, 16);   // :1358-1360, the Android-only parts left out
        page_sides(intro);
        addView(intro);
        paused_ = color_line("Paused. Continue goes on where the downloads stopped.", nvgRGB(0x80, 0xD0, 0x90), 17);   // :1362
        page_sides(paused_);
        addView(paused_);
        recycler_ = new brls::RecyclerFrame();
        recycler_->setGrow(1.0f);
        recycler_->setPadding(0, PAGE_SIDES, 0, PAGE_SIDES);   // the rows' sides (RecyclerFrame's own, not Yoga's)
        recycler_->estimatedRowHeight = 70;
        recycler_->registerCell("Row", []() {
            auto *c = new brls::DetailCell();
            c->setFocusable(true);
            return c;
        });
        rows_ = new Rows();
        recycler_->setDataSource(rows_);   // freed by the RecyclerFrame
        addView(recycler_);

        // X and Y on the whole page (the Java's button bar, :1363-1368)
        registerAction("Pause / Continue", brls::BUTTON_X, [](brls::View *) {
            DownloadQueue &q = *core().queue;
            if (q.paused()) q.resume();
            else q.pause();
            return true;
        });
        registerAction("Clear finished", brls::BUTTON_Y, [](brls::View *) {
            core().queue->clear_finished();
            return true;
        });
        update(true);
        listen_ = listen([this](Change c) {
            if (c == Change::Queue || c == Change::Catalog) update(false);
        });
    }
    ~DownloadsPage() override { unlisten(listen_); }

private:
    brls::RecyclerFrame *recycler_ = nullptr;
    Rows *rows_ = nullptr;
    brls::Label *paused_ = nullptr;
    std::string sig_;
    int listen_ = 0;

    bool focus_inside() const {
        for (brls::View *v = brls::Application::getCurrentFocus(); v; v = v->hasParent() ? v->getParent() : nullptr)
            if (v == recycler_) return true;
        return false;
    }

    void update(bool first) {
        const std::vector<DownloadQueue::Item> items = core().queue->snapshot();
        int pending = 0;
        for (const DownloadQueue::Item &q : items)
            if (q.state == DownloadQueue::State::QUEUED || q.state == DownloadQueue::State::RUNNING) pending++;
        paused_->setVisibility(core().queue->paused() && pending > 0 ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
        const std::string sig = signature(items);
        if (!first && sig == sig_) {   // only the progress moved: the rows in place (the focus stays)
            rows_->items = items;
            for (auto &rc : rows_->cells)
                if (rc.first < (int)items.size() && rc.second->getIndexPath().row == rc.first) Rows::fill(rc.second, items[(size_t)rc.first]);
            return;
        }
        sig_ = sig;
        // the focused row's place, kept across the reload (reloadData frees no cell, it detaches them)
        const bool had = focus_inside();
        int row = 0;
        if (had)
            for (auto &rc : rows_->cells)
                if (rc.second == brls::Application::getCurrentFocus() && rc.second->getIndexPath().row == rc.first) row = rc.first;
        rows_->items = items;
        rows_->cells.clear();
        const int n = rows_->numberOfRows(recycler_, 0);
        recycler_->setDefaultCellFocus(brls::IndexPath(0, row < n ? row : n - 1));
        recycler_->reloadData();
        if (had) brls::Application::giveFocus(recycler_);
    }
};

}  // namespace

void open_downloads() {
    auto *frame = new brls::AppletFrame(new DownloadsPage());
    frame->setTitle("Downloads");
    brls::Application::pushActivity(new brls::Activity(frame));
}

}  // namespace ff7l::ui
