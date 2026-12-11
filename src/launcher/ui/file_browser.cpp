// file_browser.cpp: the SD browser behind Save states' Import saves… (the Switch has no system file picker: the Java's
// PICK_PSX, :3308): a RecyclerFrame over browse() (the folders, then the zips and save-named files), from sdmc:/ down.
// "..", first in every folder but the top, goes up; browse_up and browse_into keep it inside sdmc:/ (browse() does no
// confinement: Task 9). A picked file closes the browser and is imported (PsxSaves::import_file, on the pool as a save
// job), and the result shown as the Java's toastDialog did (importPsx and importOne, :3079-3137). B closes the browser.
#include <borealis.hpp>

#include <memory>

#include "file_browser.hpp"
#include "log.hpp"
#include "mod_downloader.hpp"
#include "psx_saves.hpp"
#include "ui/app.hpp"
#include "ui/ui_util.hpp"

namespace ff7l::ui {

namespace {

const char *const SD_ROOT = "sdmc:/";

class Rows : public brls::RecyclerDataSource {
public:
    std::vector<BrowseEntry> entries;
    bool up = false;   // a ".." row first
    std::function<void(int)> on_select;

    // never 0 rows: borealis' selectRowAt reads the row's frame, which an empty section does not have
    int numberOfRows(brls::RecyclerFrame *, int) override {
        const int n = (up ? 1 : 0) + (int)entries.size();
        return n > 0 ? n : 1;
    }

    brls::RecyclerCell *cellForRow(brls::RecyclerFrame *recycler, brls::IndexPath index) override {
        auto *cell = dynamic_cast<brls::DetailCell *>(recycler->dequeueReusableCell("Row"));
        const BrowseEntry *e = entry(index.row);
        if (up && index.row == 0) {
            cell->setText("..");
            cell->setDetailText("");
        } else if (!e) {
            cell->setText("No saves, memory cards or zips here.");
            cell->setDetailText("");
        } else {
            cell->setText(e->dir ? e->name + "/" : e->name);
            cell->setDetailText(e->dir ? "" : ModDownloader::human(e->size));
        }
        return cell;
    }

    void didSelectRowAt(brls::RecyclerFrame *, brls::IndexPath index) override {
        if (on_select) on_select(index.row);
    }

    const BrowseEntry *entry(int row) const {
        const int i = row - (up ? 1 : 0);
        return i >= 0 && i < (int)entries.size() ? &entries[(size_t)i] : nullptr;
    }
};

class BrowserPage : public LifeBox {
public:
    explicit BrowserPage(std::function<void()> imported) : imported_(std::move(imported)) {
        setGrow(1.0f);
        // no side padding on a page that holds a RecyclerFrame (Q-M4b-4 F7, downloads_page.cpp's page_sides): the frame's
        // own padding and the line's margins make the sides
        setPadding(10, 0, 10, 0);
        where_ = text_line(SD_ROOT, true, 16);
        where_->setMarginLeft(PAGE_SIDES);
        where_->setMarginRight(PAGE_SIDES);
        addView(where_);
        recycler_ = new brls::RecyclerFrame();
        recycler_->setGrow(1.0f);
        recycler_->setPadding(0, PAGE_SIDES, 0, PAGE_SIDES);
        recycler_->estimatedRowHeight = 70;
        recycler_->registerCell("Row", []() {
            auto *c = new brls::DetailCell();
            c->setFocusable(true);
            return c;
        });
        rows_ = new Rows();
        std::weak_ptr<bool> tok = life().token();
        // never inside the row's own click: a reload, or the browser closing, frees the rows
        rows_->on_select = [this, tok](int row) {
            brls::sync([this, tok, row]() {
                auto a = tok.lock();
                if (a && *a) select(row);
            });
        };
        recycler_->setDataSource(rows_);   // freed by the RecyclerFrame
        addView(recycler_);
        open(SD_ROOT, "");
    }

private:
    std::function<void()> imported_;
    brls::Label *where_ = nullptr;
    brls::RecyclerFrame *recycler_ = nullptr;
    Rows *rows_ = nullptr;
    std::string dir_ = SD_ROOT;
    bool reading_ = false;   // a folder is being listed: a press waits for it

    // dir listed on the pool, then shown, with the row named `focus` (the folder just left) focused
    void open(const std::string &dir, const std::string &focus) {
        if (reading_) return;
        reading_ = true;
        auto list = std::make_shared<std::vector<BrowseEntry>>();
        run_bg(life(), [dir, list]() { *list = browse(dir); }, [this, dir, list, focus]() {
            reading_ = false;
            dir_ = dir;
            where_->setText(dir);
            rows_->up = !browse_is_root(SD_ROOT, dir);
            rows_->entries = std::move(*list);
            int row = 0;
            for (int r = 0; r < rows_->numberOfRows(recycler_, 0); r++) {
                const BrowseEntry *e = rows_->entry(r);
                if (e && e->dir && e->name == focus) row = r;
            }
            recycler_->setDefaultCellFocus(brls::IndexPath(0, row));
            recycler_->reloadData();
            brls::Application::giveFocus(recycler_);
        });
    }

    void select(int row) {
        if (reading_) return;
        if (rows_->up && row == 0) {
            const std::string left = dir_.substr(dir_.find_last_of('/') + 1);
            open(browse_up(SD_ROOT, dir_), left);
            return;
        }
        const BrowseEntry *e = rows_->entry(row);
        if (!e) return;
        if (e->dir) {
            open(browse_into(SD_ROOT, dir_, e->name), "");
            return;
        }
        const std::string path = (dir_.back() == '/' ? dir_ : dir_ + "/") + e->name;
        if (start_import(path, imported_)) brls::Application::popActivity();   // the picker closes, as Android's did
    }

    // The import, as a save job no page owns (the browser has closed by the time it ends): the result, then `imported`
    static bool start_import(const std::string &path, std::function<void()> imported) {
        auto results = std::make_shared<std::vector<PsxSaves::Result>>();
        auto errors = std::make_shared<std::vector<std::string>>();
        const std::string save_dir = core().paths.saves();
        log("launcher: import saves from %s", path.c_str());
        const bool started = save_job(true, [path, save_dir, results, errors]() {
            *results = PsxSaves::import_file(path, save_dir, errors.get());
        }, [results, errors, imported]() {
            std::string msg;   // importPsx's message: a line per save file made, then a line per failure
            for (const PsxSaves::Result &r : *results) msg += PsxSaves::import_line(r) + "\n";
            for (const std::string &e : *errors) msg += e + "\n";
            if (!msg.empty()) msg.pop_back();
            log("launcher: import: %zu save file(s) made, %zu not imported", results->size(), errors->size());
            if (!msg.empty()) message(msg);
            if (imported) imported();
        });
        if (started) toast("Reading the saves\xE2\x80\xA6");   // :3087
        return started;
    }
};

}  // namespace

void open_import_browser(std::function<void()> imported) {
    auto *frame = new brls::AppletFrame(new BrowserPage(std::move(imported)));
    frame->setTitle("Import saves");
    brls::Application::pushActivity(new brls::Activity(frame));
}

}  // namespace ff7l::ui
