// image_fit.hpp: where a picture goes in its view (Q-M4b-4 F8). borealis' Image fills its whole view with the picture's
// pattern, so in a view of another shape than the picture the strip beside it showed the picture's edge pixels drawn out
// to the view's edge (the texture is clamped). The launcher draws only this rect (ui_util.hpp's FitImage).
#pragma once

namespace ff7l {

struct FitRect {
    float x = 0, y = 0, w = 0, h = 0;   // in the view, from its top left
};

// The largest rect of the picture's shape (iw x ih) that fits a view of bw x bh, at the view's top left: Android's
// ImageView FIT_START (the Java's option previews), and the mod page's preview (adjustViewBounds, left in its column).
// Empty for an empty view or picture.
inline FitRect fit_start(float bw, float bh, float iw, float ih) {
    FitRect r;
    if (!(bw > 0) || !(bh > 0) || !(iw > 0) || !(ih > 0)) return r;   // NaN too
    if (bw * ih <= bh * iw) {   // the view is narrower than the picture's shape: its width
        r.w = bw;
        r.h = bw * ih / iw;
    } else {                    // wider: its height
        r.h = bh;
        r.w = bh * iw / ih;
    }
    return r;
}

}  // namespace ff7l
