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
