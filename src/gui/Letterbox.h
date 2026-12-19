// Where the editor sits in its window, and the mapping between window and form coordinates.
#pragma once

#include <algorithm>
#include <cmath>

namespace sq8l::gui {

// At its own aspect ratio, centred in a window of any shape: some Linux window managers
// ignore the aspect hint (issue #81). Within a unit of the right shape, which is what
// rounding a zoom to whole pixels leaves, it fills the window instead.
struct Letterbox {
    static constexpr int kFormW = 626, kFormH = 430;
    double x = 0, y = 0, w = kFormW, h = kFormH;

    static Letterbox fit(double W, double H) {
        const double s = std::min(W / kFormW, H / kFormH);
        const double w = std::round(kFormW * s), h = std::round(kFormH * s);
        if (W - w <= 1 && H - h <= 1) return {0, 0, W, H};
        return {std::floor((W - w) / 2), std::floor((H - h) / 2), w, h};
    }

    // The form pixel under a window point; outside the editor this is outside the form.
    int formX(double px) const { return static_cast<int>(std::floor((px - x) * kFormW / w + 1e-6)); }
    int formY(double py) const { return static_cast<int>(std::floor((py - y) * kFormH / h + 1e-6)); }

    // The first window pixel of a form pixel, so that formX/formY give it back exactly (at
    // any size from the form's own up). The pointer is warped here and read back.
    double windowX(int fx) const { return x + std::ceil(fx * w / kFormW - 1e-6); }
    double windowY(int fy) const { return y + std::ceil(fy * h / kFormH - 1e-6); }
};

}  // namespace sq8l::gui
