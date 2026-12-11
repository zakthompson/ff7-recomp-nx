// test_image_fit.cpp: image_fit.hpp's fit_start (Q-M4b-4 F8): a picture keeps its shape, at its view's top left, and
// never covers more than the picture itself (no strip of stretched edge pixels beside it)
#include "check.hpp"
#include "image_fit.hpp"

#include <cstdio>

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

using ff7l::fit_start;
using ff7l::FitRect;

static bool same(const FitRect &r, float x, float y, float w, float h) {
    auto near = [](float a, float b) { return a - b < 0.01f && b - a < 0.01f; };
    return near(r.x, x) && near(r.y, y) && near(r.w, w) && near(r.h, h);
}

TEST(wide_view_tall_picture) {   // the mod page: a 1200 x 260 view, a 4:3 screenshot
    CHECK(same(fit_start(1200, 260, 640, 480), 0, 0, 346.67f, 260));
}

TEST(narrow_view_wide_picture) {   // a banner wider than its view: the view's width, its own height, at the top
    CHECK(same(fit_start(600, 240, 1600, 200), 0, 0, 600, 75));
}

TEST(same_shape_fills) {
    CHECK(same(fit_start(400, 300, 800, 600), 0, 0, 400, 300));
}

TEST(small_picture_is_scaled_up) {   // as Android's FIT_START: the picture fills the view's height or width
    CHECK(same(fit_start(1200, 260, 64, 32), 0, 0, 520, 260));
}

TEST(empty_inputs) {
    CHECK(same(fit_start(0, 260, 640, 480), 0, 0, 0, 0));
    CHECK(same(fit_start(1200, 0, 640, 480), 0, 0, 0, 0));
    CHECK(same(fit_start(1200, 260, 0, 480), 0, 0, 0, 0));
    CHECK(same(fit_start(1200, 260, 640, 0), 0, 0, 0, 0));
    CHECK(same(fit_start(-5, 260, 640, 480), 0, 0, 0, 0));
}

TEST(never_outside_the_view) {
    const float views[][2] = {{1200, 260}, {260, 1200}, {1, 1}, {870, 240}, {333, 333}};
    const float pics[][2] = {{640, 480}, {1600, 900}, {200, 1600}, {1, 1}, {5000, 3}};
    for (auto &v : views)
        for (auto &p : pics) {
            const FitRect r = fit_start(v[0], v[1], p[0], p[1]);
            CHECK(r.x == 0 && r.y == 0);
            CHECK(r.w <= v[0] + 0.01f && r.h <= v[1] + 0.01f);
            CHECK(r.w >= v[0] - 0.01f || r.h >= v[1] - 0.01f);   // it touches two sides: as large as it can be
            const float a = p[0] / p[1], b = r.w / r.h;
            CHECK(a / b > 0.999f && a / b < 1.001f);              // the picture's shape
        }
}
