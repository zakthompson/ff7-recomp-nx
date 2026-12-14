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

}  // namespace ff7l::ui
