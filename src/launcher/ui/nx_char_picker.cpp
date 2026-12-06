// nx_char_picker.cpp: see nx_char_picker.hpp. No library applet: only borealis views (SelectorCell opens a Dropdown, an
// activity of borealis' own), so nothing here leaves the process or takes its focus.
#include "nx_char_picker.hpp"
#include "char_picker_text.hpp"

#include <borealis.hpp>

#include <memory>
#include <utility>
#include <vector>

namespace ff7l {

namespace {

struct PickerState
{
    std::vector<int> choice;
    brls::Label *preview = nullptr;   // owned by the page; used only while the page is up (its cells' callbacks)
    std::function<void(std::string)> on_ok;
    std::function<void()> on_cancel;
    bool done = false;   // OK or B was taken: the page is closing, later presses do nothing
};

std::string shown(const std::string &text) { return text.empty() ? std::string("(empty)") : "\"" + text + "\""; }

}  // namespace

void open_char_picker(const std::string &title, const std::string &initial, size_t max_len,
                      std::function<void(std::string)> on_ok, std::function<void()> on_cancel)
{
    if (max_len == 0) max_len = 1;
    auto st = std::make_shared<PickerState>();
    st->choice = picker_choices_for(initial, max_len);
    st->on_ok = std::move(on_ok);
    st->on_cancel = std::move(on_cancel);

    auto *root = new brls::Box(brls::Axis::COLUMN);
    root->setPadding(20, 40, 20, 40);

    st->preview = new brls::Label();
    st->preview->setFontSize(28);
    st->preview->setMarginBottom(16);
    st->preview->setText(shown(picker_text(st->choice)));
    root->addView(st->preview);

    auto *list = new brls::Box(brls::Axis::COLUMN);
    auto *ok = new brls::DetailCell();
    ok->setText("OK");
    ok->setDetailText("+ also confirms");
    const auto confirm = [st](brls::View *) {
        if (st->done) return true;
        st->done = true;
        const std::string text = picker_text(st->choice);
        if (st->on_ok) st->on_ok(text);
        brls::Application::popActivity();
        return true;
    };
    ok->registerClickAction(confirm);
    list->addView(ok);

    for (size_t k = 0; k < max_len; k++) {
        auto *cell = new brls::SelectorCell();
        cell->init("Character " + std::to_string(k + 1), picker_choices(), st->choice[k], [st, k](int selected) {
            if (st->done || k >= st->choice.size()) return;
            st->choice[k] = selected;
            st->preview->setText(shown(picker_text(st->choice)));
        });
        list->addView(cell);
    }

    auto *scroll = new brls::ScrollingFrame();
    scroll->setGrow(1.0f);
    scroll->setContentView(list);
    root->addView(scroll);

    // B: back without the text (taken here, before AppletFrame's own B, so on_cancel is called); +: OK from anywhere
    root->registerAction("Back", brls::BUTTON_B, [st](brls::View *) {
        if (st->done) return true;
        st->done = true;
        if (st->on_cancel) st->on_cancel();
        brls::Application::popActivity();
        return true;
    });
    root->registerAction("OK", brls::BUTTON_START, confirm);

    auto *frame = new brls::AppletFrame(root);
    frame->setTitle(title);
    brls::Application::pushActivity(new brls::Activity(frame));
}

}  // namespace ff7l
