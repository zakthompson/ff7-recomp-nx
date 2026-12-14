// dialog_fit.hpp: when a plain-text dialog's text fits the room a dialog gives it (R3-1). brls::Dialog(std::string) puts
// the text in a Label whose height is capped by the screen; a Label given less height than its wrapped text needs falls
// back to one scrolling line (text on a single line outside the box, "\n" drawn as missing glyphs). Text that does not
// fit goes into a scrolling frame instead (ui_util.hpp text_dialog). Pure, so the Mac harness can test it.
#pragma once

namespace ff7l::ui {

// dialog_content's ScrollingFrame height, and so the tallest text the plain form is trusted with (the 720-px layout
// leaves a dialog this much for its text, with its padding and button row)
constexpr float DIALOG_TEXT_ROOM = 440;

// wrapped_height: the text wrapped at the label's width, in pixels. A non-positive height (a failed measure) does not fit.
constexpr bool dialog_text_fits(float wrapped_height, float room = DIALOG_TEXT_ROOM) {
    return wrapped_height > 0 && wrapped_height <= room;
}

// A borealis Dialog's width (dialog.cpp's XML: the AppletFrame's width="720")
constexpr float DIALOG_WIDTH = 720;
// The long (scrolling) form's left and right padding (R5-1). The short form keeps borealis' brls/dialog/paddingLeftRight
// (115, made for centred text), and so does the fit measurement, which models the short form; set left, the long form's
// text stopped 115 px short of the right edge. 30 is the launcher's other dialogs' (the options, the conflict report),
// and leaves the ScrollingFrame's scroll indicator (14 px in from the right edge, 4 px wide) clear of the text.
constexpr float DIALOG_LONG_TEXT_SIDES = 30;

// The D-pad in a dialog's scrolling frame (R5-2, ui_util.hpp StickScrollFrame): when the content has no focusable view
// left in that direction, the focus leaves the frame (for the dialog's buttons) once the content is scrolled to its end
// that way, or fits; until then the D-pad scrolls it, so what is under the last row (or over the first) is seen first.
// offset: the frame's content offset; content_h, area_h: the content's and the frame's heights. The 0.01 px slack is
// borealis' own (ScrollingFrame::getNextFocus).
constexpr bool focus_leaves_frame(bool down, float offset, float content_h, float area_h) {
    return down ? offset >= content_h - area_h - 0.01f : offset <= 0.01f;
}

// The right stick scrolls a long dialog's text (R4-3, ui_util.hpp StickScrollFrame). axis: borealis' RIGHT_Y, -1 (up) to
// 1 (down); the stick's rest is inside the dead zone. Full tilt is the D-pad's scrolling speed in a NATURAL ScrollingFrame
// (scrolling_frame.cpp: 1000 px a second), growing from 0 at the dead zone's edge. A frame longer than 0.1 s (a stall)
// counts as 0.1 s, so the text does not jump.
constexpr float STICK_DEADZONE = 0.2f;
constexpr float STICK_SCROLL_SPEED = 1000;   // px a second
constexpr float STICK_FRAME_MAX = 0.1f;      // s

// pixels to scroll this frame (positive: down the text)
constexpr float stick_scroll_step(float axis, float seconds) {
    const float a = axis < -1 ? -1 : axis > 1 ? 1 : axis;
    const float mag = a < 0 ? -a : a;
    if (mag <= STICK_DEADZONE || seconds <= 0) return 0;
    const float t = seconds > STICK_FRAME_MAX ? STICK_FRAME_MAX : seconds;
    const float px = (mag - STICK_DEADZONE) / (1 - STICK_DEADZONE) * STICK_SCROLL_SPEED * t;
    return a < 0 ? -px : px;
}

}  // namespace ff7l::ui
