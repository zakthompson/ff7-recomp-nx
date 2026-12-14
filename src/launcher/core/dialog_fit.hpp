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
