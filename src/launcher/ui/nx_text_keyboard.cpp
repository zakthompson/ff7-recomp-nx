//
//  keyboard_view.cpp
//  Moonlight
//
//  Created by Даниил Виноградов on 14.06.2021.
//
// ---- the header above is Moonlight-Switch's, kept verbatim (GPL-3.0). This file is adapted from keyboard_view.cpp. ----
// nx_text_keyboard.cpp: see nx_text_keyboard.hpp.
// Adapted from Moonlight-Switch (XITRIX), GPL-3.0: app/src/keyboard_view.cpp (original author above, created
// 14.06.2021), the key view (a focusable Box with a centred Label, rounded, shadowed, a tap recognizer for touch) and
// getParentNavigationDecision (moving up or down lands on the key at the same relative place in the next row). Left
// out: its per-frame controller polling and key-down/key-up states (it sends PC key codes; this makes text), the
// rumble, the locales and the other layouts.
// No library applet: only borealis views, so nothing here leaves the process or takes its focus.
#include "nx_text_keyboard.hpp"
#include "text_keyboard_text.hpp"

#include <borealis.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

namespace ff7l {

namespace {

constexpr float KEY_UNIT = 78.0f;   // one layout unit in pixels (a Char key); wider keys add their margins too
constexpr float KEY_MARGIN = 3.0f;
constexpr float KEY_HEIGHT = 58.0f;

struct KeyboardPage
{
    KbState st;
    brls::Label *text = nullptr;   // owned by the page; used only while it is up (its keys' callbacks)
    struct Key
    {
        const KbKey *def;
        brls::Label *label;
        brls::Box *box;
    };
    std::vector<Key> keys;
    std::function<void(const std::string &)> on_ok;
    bool done = false;   // OK or the cancel was taken: the page is closing, later presses do nothing

    void refresh()
    {
        text->setText(st.text + "_");
        for (const Key &k : keys) {
            k.label->setText(kb_key_label(*k.def, st.shift));
            if (k.def->action == KbAction::Shift)
                k.box->setBackgroundColor(st.shift ? nvgRGB(0, 140, 160) : nvgRGB(60, 60, 60));
        }
    }

    // the one place a key press goes: A on a focused key, a touch on it, and the X / Y / + shortcuts
    bool press(const KbKey &key)
    {
        if (done) return true;
        const KbPress r = kb_press(st, key);
        if (r == KbPress::Ok) {
            done = true;
            // pop first, then hand the text on (after the pop's fade): a callback that pushes a dialog or page must not
            // have its new activity popped instead of this one (fix round 1)
            brls::Application::popActivity(brls::TransitionAnimation::FADE,
                                           [cb = on_ok, text = st.text] { if (cb) cb(text); });
            return true;
        }
        if (r == KbPress::Changed) refresh();
        return true;
    }

    // B: Backspace; on empty text it is not consumed (false), so borealis falls through to AppletFrame's own B (back),
    // which does not repeat: holding B clears the text and stops, a fresh press on empty text cancels (on_ok not called)
    bool back()
    {
        if (done) return true;
        if (!kb_backspace(st)) return false;
        refresh();
        return true;
    }
};

// A column of rows; up and down land on the key at the same relative place in the next row (Moonlight's rule).
class KeyRows : public brls::Box
{
  public:
    KeyRows() : brls::Box(brls::Axis::COLUMN) {}

    brls::View *getParentNavigationDecision(brls::View *from, brls::View *newFocus,
                                            brls::FocusDirection direction) override
    {
        if (newFocus && (direction == brls::FocusDirection::UP || direction == brls::FocusDirection::DOWN)) {
            brls::View *source = brls::Application::getCurrentFocus();
            brls::Box *sourceParent = source ? source->getParent() : nullptr;
            brls::Box *newParent = newFocus->getParent();
            if (sourceParent && newParent && sourceParent != newParent) {
                const auto &from_keys = sourceParent->getChildren();
                const auto &to_keys = newParent->getChildren();
                const auto it = std::find(from_keys.begin(), from_keys.end(), source);
                if (it != from_keys.end() && !to_keys.empty()) {
                    const float at = from_keys.size() > 1 ? (float)(it - from_keys.begin()) / (float)(from_keys.size() - 1) : 0.0f;
                    const size_t to = (size_t)std::lround(at * (float)(to_keys.size() - 1));
                    return to_keys[std::min(to, to_keys.size() - 1)];
                }
            }
        }
        return brls::Box::getParentNavigationDecision(from, newFocus, direction);
    }
};

}  // namespace

void open_text_keyboard(const std::string &title, const std::string &initial, size_t max_len,
                        std::function<void(const std::string &)> on_ok)
{
    auto page = std::make_shared<KeyboardPage>();
    page->st = kb_start(initial, max_len);
    page->on_ok = std::move(on_ok);

    auto *root = new brls::Box(brls::Axis::COLUMN);
    root->setAlignItems(brls::AlignItems::CENTER);
    root->setPadding(20, 40, 20, 40);

    page->text = new brls::Label();
    page->text->setFontSize(30);
    page->text->setMarginBottom(20);
    root->addView(page->text);

    auto *rows = new KeyRows();
    rows->setAlignItems(brls::AlignItems::CENTER);
    rows->setBackgroundColor(nvgRGBA(120, 120, 120, 200));
    rows->setPadding(18, 12, 18, 12);
    rows->setCornerRadius(10);
    // focus starts on q (the QWERTY row's first key), or on OK when there is text to keep (fix round 1)
    const bool has_text = !page->st.text.empty();
    const auto &layout = kb_layout();
    rows->setDefaultFocusedIndex(has_text ? (int)layout.size() - 1 : 1);
    for (const auto &row_def : layout) {
        auto *row = new brls::Box(brls::Axis::ROW);
        if (has_text && &row_def == &layout.back()) row->setDefaultFocusedIndex((int)row_def.size() - 1);   // OK is last
        for (const KbKey &def : row_def) {
            auto *key = new brls::Box(brls::Axis::COLUMN);
            key->setFocusable(true);
            key->setHideHighlightBackground(true);
            key->setHighlightCornerRadius(11);
            key->setHideClickAnimation(true);
            key->setBackgroundColor(nvgRGB(60, 60, 60));
            key->setWidth(KEY_UNIT * (float)def.width + 2 * KEY_MARGIN * (float)(def.width - 1));
            key->setHeight(KEY_HEIGHT);
            key->setMargins(KEY_MARGIN, KEY_MARGIN, KEY_MARGIN, KEY_MARGIN);
            key->setAlignItems(brls::AlignItems::CENTER);
            key->setJustifyContent(brls::JustifyContent::CENTER);
            key->setCornerRadius(8);
            key->setShadowVisibility(true);
            key->setShadowType(brls::ShadowType::GENERIC);

            auto *label = new brls::Label();
            label->setHorizontalAlign(brls::HorizontalAlign::CENTER);
            label->setVerticalAlign(brls::VerticalAlign::CENTER);
            label->setTextColor(nvgRGB(255, 255, 255));
            label->setFontSize(def.action == KbAction::Char ? 27 : 21);
            key->addView(label);

            // A, and a touch (the tap recognizer runs the A action): one callback for both
            const KbKey *def_ptr = &def;   // kb_layout() is a function-local static: the pointer lives for the process
            key->registerAction("Press", brls::BUTTON_A, [page, def_ptr](brls::View *) { return page->press(*def_ptr); },
                                false, false, brls::SOUND_CLICK);
            key->addGestureRecognizer(new brls::TapGestureRecognizer(key));
            row->addView(key);
            page->keys.push_back({def_ptr, label, key});
        }
        rows->addView(row);
    }
    root->addView(rows);

    auto find_key = [page](KbAction a) -> const KbKey * {
        for (const auto &k : page->keys)
            if (k.def->action == a) return k.def;
        return nullptr;
    };
    // The shortcuts, on the page so they work from any focused key and show in the hint bar. B is taken here, before
    // AppletFrame's own B (back). Repeat is on so holding B clears the text; back() lets the empty-text press fall through.
    root->registerAction("Backspace", brls::BUTTON_B, [page](brls::View *) { return page->back(); }, false, true);
    root->registerAction("Space", brls::BUTTON_X, [page, sp = find_key(KbAction::Space)](brls::View *) {
        return sp ? page->press(*sp) : true; });
    root->registerAction("Shift", brls::BUTTON_Y, [page, sh = find_key(KbAction::Shift)](brls::View *) {
        return sh ? page->press(*sh) : true; });
    root->registerAction("OK", brls::BUTTON_START, [page, ok = find_key(KbAction::Ok)](brls::View *) {
        return ok ? page->press(*ok) : true; });

    page->refresh();
    auto *frame = new brls::AppletFrame(root);
    frame->setTitle(title);
    brls::Application::pushActivity(new brls::Activity(frame));
}

}  // namespace ff7l
