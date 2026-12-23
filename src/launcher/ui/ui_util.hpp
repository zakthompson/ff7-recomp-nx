// ui_util.hpp: the pages' small helpers over borealis. Background work runs on borealis' pool (brls::async, M4b-R25) and
// its result comes back on the main thread (brls::sync); a page that has gone by then (TabFrame frees the tab it leaves)
// is not touched: each page holds a Life token, and run_bg's done runs only while it lives.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <borealis.hpp>

#include "dialog_fit.hpp"
#include "image_fit.hpp"

namespace ff7l::ui {

// The launcher's layout metrics at 1280 x 720, in one place (Q-M4b-4 F5-F7). install_layout_metrics (app.cpp, before the
// TabFrame is made) gives borealis' style the sidebar's and the pages' (res/xml/launcher/page.xml reads
// @style/ff7l/page/padding_sides); the pushed pages (Downloads, the SD browser, a mod's page) use PAGE_SIDES in code.
constexpr float SIDEBAR_WIDTH = 250;          // the tab sidebar (borealis' 410): "Save states" at 22 px needs ~120
constexpr float SIDEBAR_PADDING_LEFT = 30;    // borealis' 80
constexpr float SIDEBAR_PADDING_RIGHT = 20;   // borealis' 40
constexpr float PAGE_SIDES = 40;              // a page's left and right margin (a tab page's left was the sidebar's 80)
constexpr float ROW_TEXT_INDENT = 16;         // a DetailCell's text inset (borealis' brls/listitem/descriptionIndent)
constexpr float ROW_NOTE_GAP = 10;            // under a row's note, before its separator line
void install_layout_metrics();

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

// run_bg for a job guarded by a busy flag (app.hpp's Busy): `always` runs on the main thread whether the page still lives
// or not (it clears the flag, so a page left meanwhile cannot leave the job marked running), then done if the page lives
inline void run_job(const Life &life, std::function<void()> fn, std::function<void()> always, std::function<void()> done) {
    std::weak_ptr<bool> tok = life.token();
    brls::async([tok, fn = std::move(fn), always = std::move(always), done = std::move(done)]() {
        fn();
        brls::sync([tok, always, done]() {
            if (always) always();
            auto a = tok.lock();
            if (a && *a && done) done();
        });
    });
}

// A pool job no page owns: fn on the pool, then always on the main thread (the Mod Trimmer's run, which outlives its page)
inline void run_always(std::function<void()> fn, std::function<void()> always) {
    brls::async([fn = std::move(fn), always = std::move(always)]() {
        fn();
        brls::sync([always]() { always(); });
    });
}

// A short note at the screen's corner (borealis' notification)
inline void toast(const std::string &text) { brls::Application::notify(text); }

// The right stick scrolls a long dialog's text (R4-3). borealis' right stick moves the focus as the left one does
// (switch_input.cpp: BUTTON_NAV_* are HidNpadButton_Any*, sticks included), so on the console it took the focus to the
// dialog's buttons. A StickScrollFrame drawn on the top activity marks the frame (g_stick_frame_drawn); after each frame
// (Application's run-loop event, before the next frame's input) the right stick's navigation is off while one was drawn
// (borealis nx-0005, InputManager::setRightStickNavigation) and back on once none is. RIGHT_Y then scrolls the frame,
// whatever has the focus; the D-pad and the left stick still move the focus, to the buttons too.
inline bool g_stick_frame_drawn = false;   // this frame (main thread)
inline bool g_stick_hooked = false;        // the run-loop subscription is made (once)

inline void hook_stick_scroll() {
    if (g_stick_hooked) return;
    g_stick_hooked = true;
    brls::Application::getRunLoopEvent()->subscribe([]() {
        brls::InputManager::setRightStickNavigation(!g_stick_frame_drawn);
        g_stick_frame_drawn = false;
    });
}

class StickScrollFrame : public brls::ScrollingFrame {
public:
    StickScrollFrame() { hook_stick_scroll(); }
    void draw(NVGcontext *vg, float x, float y, float width, float height, brls::Style style, brls::FrameContext *ctx) override {
        if (on_top()) {
            g_stick_frame_drawn = true;
            const float step = stick_scroll_step(brls::Application::getControllerState().axes[brls::RIGHT_Y],
                                                 brls::Application::getFrameTime());
            if (step != 0) setContentOffsetY(getContentOffsetY() + step, false);   // clamped to the text by borealis
        }
        brls::ScrollingFrame::draw(vg, x, y, width, height, style, ctx);
    }

    // R5-2: the D-pad leaves the content's rows for the dialog's buttons. borealis' NATURAL decision
    // (scrolling_frame.cpp getParentNavigationDecision), asked by the content when it has no focusable view left that
    // way, answers with the focused row (or the frame) and never nullptr, so Box::getNextFocus never asks the frame's
    // parent: the focus stayed on the last option row. Once the content is at its end that way (focus_leaves_frame)
    // the answer is nullptr: Box::getNextFocus then asks this frame's getNextFocus, which at that end goes on to the
    // frame's parent (the dialog's buttons). Before the end, borealis' answer stands: the D-pad scrolls toward what is
    // under the last row. borealis may still let the focus out before the very end: held, once the last row has
    // scrolled out of the frame, its natural scrolling moves the focus to the frame and then asks the frame's parent
    // (scrolling_frame.cpp:160-164, :264-271), as in a text dialog. A text dialog's focus is on the frame itself (the
    // content is never `from` there): unchanged.
    brls::View *getParentNavigationDecision(brls::View *from, brls::View *newFocus, brls::FocusDirection direction) override {
        const bool vertical = direction == brls::FocusDirection::UP || direction == brls::FocusDirection::DOWN;
        if (!newFocus && vertical && from == contentView &&
            focus_leaves_frame(direction == brls::FocusDirection::DOWN, getContentOffsetY(), getContentHeight(), getScrollingAreaHeight()))
            return nullptr;
        return brls::ScrollingFrame::getParentNavigationDecision(from, newFocus, direction);
    }

private:
    // this frame's dialog is the top activity (not one under a Dropdown, nor one fading out under the next)
    bool on_top() {
        brls::Activity *mine = getParentActivity();
        if (!mine) return false;
        const std::vector<brls::Activity *> stack = brls::Application::getActivitiesStack();
        return !stack.empty() && stack.back() == mine;
    }
};

// A dialog's content (brls::Dialog(Box *)): col as it is, or, when it is long, in a scrolling frame of a fixed height. A
// ScrollingFrame's content does not size it (borealis detaches it), and a dialog's height is its content's, so the frame
// needs a height of its own. NATURAL: the D-pad scrolls text that has nothing to focus, and goes on from the last row
// toward what is under it and then to the buttons (R5-2); the right stick scrolls it from anywhere (StickScrollFrame).
// Verified on the Switch 2 (Q-M4b-4 run 6).
inline brls::Box *dialog_content(brls::Box *col, bool long_content) {
    auto *box = new brls::Box(brls::Axis::COLUMN);
    if (!long_content) {
        box->addView(col);
        return box;
    }
    auto *sf = new StickScrollFrame();
    sf->setScrollingBehavior(brls::ScrollingBehavior::NATURAL);
    sf->setFocusable(true);
    sf->setHeight(440);
    sf->setContentView(col);
    box->addView(sf);
    return box;
}

// A dialog for plain text (R3-1). brls::Dialog(std::string) gives its Label less height than the wrapped text needs when the
// text is long, and the Label then draws one scrolling line outside the box. So: the text as it wraps at the dialog's
// width, measured with the dialog's font; if it fits dialog_text_fits' room, brls::Dialog(text) as before; if not, the
// paragraphs ("\n\n") as wrapping labels in dialog_content's scrolling frame, at the same font size and top/bottom
// padding, set left (R4-2: a long text reads better left-aligned; the short form stays centred, as borealis sets it),
// with the launcher's dialog side padding instead of borealis' 115 (R5-1: left-aligned, the text used ~490 of 720 px).
inline brls::Dialog *text_dialog(const std::string &text) {
    brls::Style style = brls::Application::getStyle();
    const float font_size = style["brls/dialog/fontSize"];
    const float pad_lr = style["brls/dialog/paddingLeftRight"];
    const float pad_tb = style["brls/dialog/paddingTopBottom"];
    bool fits = false;
    if (NVGcontext *vg = brls::Application::getNVGContext()) {
        nvgSave(vg);
        nvgFontSize(vg, font_size);
        nvgFontFaceId(vg, brls::Application::getFont(brls::FONT_REGULAR));
        nvgTextLineHeight(vg, style["brls/label/default_line_height"]);
        nvgTextAlign(vg, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        float b[4] = {0, 0, 0, 0};
        nvgTextBoxBounds(vg, 0, 0, DIALOG_WIDTH - 2 * pad_lr, text.c_str(), nullptr, b);   // the short form's width
        nvgRestore(vg);
        fits = dialog_text_fits(b[3] - b[1]);
    }
    if (fits) return new brls::Dialog(text);
    auto *col = new brls::Box(brls::Axis::COLUMN);
    col->setPadding(pad_tb, DIALOG_LONG_TEXT_SIDES, pad_tb, DIALOG_LONG_TEXT_SIDES);   // R5-1: the box's width, set left
    size_t at = 0;
    while (at <= text.size()) {
        size_t end = text.find("\n\n", at);
        if (end == std::string::npos) end = text.size();
        if (end > at) {
            auto *l = new brls::Label();
            l->setText(text.substr(at, end - at));
            l->setFontSize(font_size);
            l->setSingleLine(false);
            l->setHorizontalAlign(brls::HorizontalAlign::LEFT);
            l->setMarginBottom(font_size * 0.8f);
            col->addView(l);
        }
        at = end + 2;
    }
    return new brls::Dialog(dialog_content(col, true));
}

// A message with OK (the Java's toastDialog: text that must be read, not a corner note)
inline void message(const std::string &text) {
    auto *dialog = text_dialog(text);
    dialog->addButton("OK", []() {});
    dialog->open();
}

// A question with Cancel and `yes_label`; yes runs on the main thread when chosen
inline void confirm(const std::string &text, const std::string &yes_label, std::function<void()> yes) {
    auto *dialog = text_dialog(text);
    dialog->addButton("Cancel", []() {});
    dialog->addButton(yes_label, [yes = std::move(yes)]() { if (yes) yes(); });
    dialog->open();
}

// A text line for a page (dim when `dim`), wrapping
brls::Label *text_line(const std::string &text, bool dim = false, float size = 0);

// A progress dialog's line whose text changes while the dialog is open (Play's, a trim's: S1c Task 16): text_line, set
// left, that wraps at its box's width and never turns into a one-line marquee. Why (borealis, external/borealis/library):
// the box does give the label the dialog's width (yoga lays it out at 660 px in the 720-px dialog, with its 30-px sides;
// label.cpp:146-158 then measures it wrapping), but a Label's autoAnimate is on by default (label.hpp:173), and a
// focusable box that takes the focus tells its labels (box.cpp:261-267, onParentFocusGained) to animate
// (label.cpp:313-319 -> setAnimated(true)). setAnimated refuses only a label already wrapping (label.cpp:274): Play's
// labels were "Preparing" and "" when the dialog opened and took the focus, so they were marked animated. Once a long
// text is set, every layout's onLayout (label.cpp:579-625 -> resetScrollingAnimation, 564-577 -> startScrollTimer)
// marks the label animating at once (label.cpp:561), and draw() takes its animating branch before the wrapping one
// (label.cpp:465-480): one line, cut at the label's right edge by the scissor, from the text's first layout. The timer
// (1.5 s, lib/core/style.cpp:34) only delays the scrolling: a line left with no relayout for 1.5 s would then start to
// scroll sideways (a run that froze the UI hid that). text_dialog's labels never got there: they already wrapped when
// their frame took the focus. Neither a fixed width per label nor an invalidate after setText
// would change it (both were there already: Task 15's content width, Label::setText's invalidate, label.cpp:362-368).
inline brls::Label *dialog_line(const std::string &text, bool dim, float size) {
    brls::Label *l = text_line(text, dim, size);
    l->setAutoAnimate(false);   // before the dialog opens, so the focus never marks it animated
    l->setAnimated(false);
    l->setHorizontalAlign(brls::HorizontalAlign::LEFT);
    return l;
}
// A progress dialog's content box: the dialog's width, its lines set in by the launcher's dialog sides
// (DIALOG_LONG_TEXT_SIDES, as text_dialog's), top 30, bottom 20
inline brls::Box *dialog_lines_box(brls::Box *box) {
    box->setWidth(DIALOG_WIDTH);
    box->setPadding(30, DIALOG_LONG_TEXT_SIDES, 20, DIALOG_LONG_TEXT_SIDES);
    return box;
}

// d is the top activity and not on its way out. A button (or B) pops its dialog at once (popActivity gives the focus back to
// the page first) but deletes it, and with it its content, only at the fade's end; a close in between would pop the
// closing dialog a second time (R4-1 investigation, candidate 2).
inline bool open_on_top(brls::Dialog *d) {
    brls::Activity *act = d->getParentActivity();
    const std::vector<brls::Activity *> stack = brls::Application::getActivitiesStack();
    brls::View *f = brls::Application::getCurrentFocus();
    return act && !stack.empty() && stack.back() == act && f && f->getParentActivity() == act;
}

// A row with a note under it (Q-M4b-4 F4, F6): a row's description, or a slot's state, as its own line under the row's
// title, set in to the title's text (ROW_TEXT_INDENT) and kept with the row: the row's separator line moves from the row's
// bottom edge (where a note under it sat against the line) to below the note. Returns the note's box, for more lines.
// (A sentence in a DetailCell's detail slot, the value at the right, runs left over the title: the slot is for a value.)
brls::Box *add_row_with_note(brls::Box *col, brls::View *row, brls::Label *note);
// A row that is only a line of text (Home's download-queue line, Q-M4b-4 run 2 R2-2): the note's box of add_row_with_note,
// with the same inset and gap above as below (ROW_NOTE_GAP), and its own separator line.
brls::Box *add_note_row(brls::Box *col, brls::Label *note);
// Glyphs the Switch's shared font lacks (U+2713 tick, U+27F3 refresh drew as empty boxes, Q-M4b-4 run 2 R2-3), as the
// Material icons font's: borealis loads MaterialIcons-Regular.ttf and registers it as a fallback of the regular font
// (switch_font.cpp loadFonts, after the Nintendo extension font), and its cmap has U+E5CA (check) and U+E5D5 (refresh).
// Both sit above the Nintendo extension's range (U+E000-U+E153), so that font does not answer first.
constexpr const char *ICON_CHECK = "\xEE\x97\x8A";     // U+E5CA
constexpr const char *ICON_REFRESH = "\xEE\x97\x95";   // U+E5D5
// The Java launcher's colours for a note that needs attention (0xFFFFC060) and a softer one (0xFFE0C080)
inline NVGcolor warn_color() { return nvgRGB(0xFF, 0xC0, 0x60); }
inline NVGcolor note_color() { return nvgRGB(0xE0, 0xC0, 0x80); }
// text_line in a colour
inline brls::Label *color_line(const std::string &text, NVGcolor color, float size = 0) {
    brls::Label *l = text_line(text, false, size);
    l->setTextColor(color);
    return l;
}

// A Box whose Life ends with it: a dialog's content that a pool job or a timer may still want to change after the
// dialog has gone (a Dialog's button closes it, and its views with it)
class LifeBox : public brls::Box {
public:
    explicit LifeBox(brls::Axis axis = brls::Axis::COLUMN) : brls::Box(axis) {}
    const Life &life() const { return life_; }

private:
    Life life_;
};

// A picture at its own shape, at the top left of its view (fit_start, image_fit.hpp: Android's FIT_START, as the Java's
// previews), and nothing drawn in the rest of the view (Q-M4b-4 F8). borealis' Image fills its whole view with the
// picture's pattern (Image::draw with clipsToBounds, its default), so where the view is not the picture's shape the strip
// beside the picture showed the picture's edge pixels drawn out to the view's edge: the texture is clamped. The rect is
// worked out at each draw, from the view's frame as it is then.
class FitImage : public brls::Image {
public:
    void draw(NVGcontext *vg, float x, float y, float width, float height, brls::Style style, brls::FrameContext *ctx) override {
        (void)style;
        (void)ctx;
        const int tex = getTexture();
        if (tex == 0) return;
        const FitRect r = fit_start(width, height, getOriginalImageWidth(), getOriginalImageHeight());
        if (r.w <= 0 || r.h <= 0) return;
        const NVGpaint paint = nvgImagePattern(vg, x + r.x, y + r.y, r.w, r.h, 0, tex, 1.0f);
        nvgBeginPath(vg);
        nvgRect(vg, x + r.x, y + r.y, r.w, r.h);
        nvgFillPaint(vg, a(paint));
        nvgFill(vg);
    }
};

// A picture decoded on the pool (RGBA, 8 bits a channel) made a texture on the main thread and shown in img
// (nvgCreateImageRGBA, then Image::innerSetImage, which frees the texture with the view)
inline void set_rgba(brls::Image *img, int w, int h, const unsigned char *px) {
    if (!img || w <= 0 || h <= 0 || !px) return;
    const int tex = nvgCreateImageRGBA(brls::Application::getNVGContext(), w, h, 0, px);
    if (tex > 0) img->innerSetImage(tex);
}

// Fills `page` with the pages' shared frame (res/xml/launcher/page.xml, a scrolling column) and returns the column
brls::Box *page_column(brls::Box *page);
// B on v (a tab page's top view) goes to the sidebar, whatever the input type (page_column's, for the pages that lay
// themselves out)
void back_to_sidebar(brls::View *v);

// A Dropdown on top; on_pick runs once it has gone (a Dropdown calls its first callback before it pops itself, so a
// dialog or another Dropdown opened from there would be the one popped). Cancel (B) calls nothing.
inline void pick(const std::string &title, const std::vector<std::string> &values, int selected, std::function<void(int)> on_pick) {
    auto *dd = new brls::Dropdown(title, values, [](int) {}, selected, [on_pick](int i) {
        if (i >= 0 && on_pick) on_pick(i);
    });
    brls::Application::pushActivity(new brls::Activity(dd));
}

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
