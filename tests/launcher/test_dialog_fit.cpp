// test_dialog_fit.cpp: dialog_fit.hpp's dialog_text_fits (R3-1): text taller than the dialog's room goes to the scrolling form
#include "check.hpp"
#include "dialog_fit.hpp"

#include <cstdio>

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

using ff7l::ui::dialog_text_fits;
using ff7l::ui::DIALOG_TEXT_ROOM;

TEST(short_text_fits) { CHECK(dialog_text_fits(80)); }
TEST(exactly_the_room_fits) { CHECK(dialog_text_fits(DIALOG_TEXT_ROOM)); }
TEST(taller_than_the_room_does_not) { CHECK(!dialog_text_fits(DIALOG_TEXT_ROOM + 1)); }
TEST(a_failed_measure_does_not) { CHECK(!dialog_text_fits(0)); CHECK(!dialog_text_fits(-5)); }
TEST(own_room) { CHECK(dialog_text_fits(100, 100)); CHECK(!dialog_text_fits(101, 100)); }

// stick_scroll_step (R4-3): the right stick scrolls a long dialog's text, by pixels this frame
using ff7l::ui::stick_scroll_step;
using ff7l::ui::STICK_DEADZONE;
using ff7l::ui::STICK_SCROLL_SPEED;

TEST(stick_at_rest_does_not_scroll) {
    CHECK(stick_scroll_step(0.0f, 1.0f / 60) == 0);
    CHECK(stick_scroll_step(STICK_DEADZONE, 1.0f / 60) == 0);
    CHECK(stick_scroll_step(-STICK_DEADZONE, 1.0f / 60) == 0);
}
TEST(stick_down_scrolls_down_full_speed_at_full_tilt) {
    CHECK(stick_scroll_step(1.0f, 0.05f) == STICK_SCROLL_SPEED * 0.05f);
    CHECK(stick_scroll_step(-1.0f, 0.05f) == -STICK_SCROLL_SPEED * 0.05f);
}
TEST(stick_speed_grows_from_the_deadzone) {
    const float a = stick_scroll_step(STICK_DEADZONE + 0.1f, 0.1f), b = stick_scroll_step(0.8f, 0.1f);
    CHECK(a > 0 && a < b && b < STICK_SCROLL_SPEED * 0.1f);
}
TEST(a_long_frame_does_not_jump) {
    CHECK(stick_scroll_step(1.0f, 2.0f) == stick_scroll_step(1.0f, 0.1f));
    CHECK(stick_scroll_step(1.0f, -1.0f) == 0);
}
TEST(out_of_range_axis_is_full_tilt) { CHECK(stick_scroll_step(3.0f, 0.1f) == stick_scroll_step(1.0f, 0.1f)); }
