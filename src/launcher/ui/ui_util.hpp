// ui_util.hpp: the pages' small helpers over borealis. Background work runs on borealis' pool (brls::async, M4b-R25) and
// its result comes back on the main thread (brls::sync); a page that has gone by then (TabFrame frees the tab it leaves)
// is not touched: each page holds a Life token, and run_bg's done runs only while it lives.
#pragma once
#include <functional>
#include <memory>
#include <string>

#include <borealis.hpp>

namespace ff7l::ui {

// A page's liveness: alive() until the page's destructor calls end()
class Life {
public:
    Life() : alive_(std::make_shared<bool>(true)) {}
    ~Life() { *alive_ = false; }
    Life(const Life &) = delete;
    Life &operator=(const Life &) = delete;
    std::weak_ptr<bool> token() const { return alive_; }

private:
    std::shared_ptr<bool> alive_;
};

// fn on borealis' pool, then done on the main thread if the page that asked still lives
inline void run_bg(const Life &life, std::function<void()> fn, std::function<void()> done) {
    std::weak_ptr<bool> tok = life.token();
    brls::async([tok, fn = std::move(fn), done = std::move(done)]() {
        fn();
        brls::sync([tok, done]() {
            auto a = tok.lock();
            if (a && *a && done) done();
        });
    });
}

// A short note at the screen's corner (borealis' notification)
inline void toast(const std::string &text) { brls::Application::notify(text); }

// A question with Cancel and `yes_label`; yes runs on the main thread when chosen
inline void confirm(const std::string &text, const std::string &yes_label, std::function<void()> yes) {
    auto *dialog = new brls::Dialog(text);
    dialog->addButton("Cancel", []() {});
    dialog->addButton(yes_label, [yes = std::move(yes)]() { if (yes) yes(); });
    dialog->open();
}

// A text line for a page (dim when `dim`), wrapping
brls::Label *text_line(const std::string &text, bool dim = false, float size = 0);

// Fills `page` with the pages' shared frame (res/xml/launcher/page.xml, a scrolling column) and returns the column
brls::Box *page_column(brls::Box *page);

// A tab's page: the frame, its column, and its Life (run_bg's done runs only while the page is shown)
class Page : public brls::Box {
public:
    Page() : brls::Box(brls::Axis::COLUMN) {
        setGrow(1.0f);
        column_ = page_column(this);
    }
    brls::Box *column() { return column_; }
    const Life &life() const { return life_; }

private:
    brls::Box *column_ = nullptr;
    Life life_;
};

}  // namespace ff7l::ui
