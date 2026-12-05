#include "HdPanel.h"

#include "SvgLinesData.h"

#include <cstdint>
#include <string>
#include <vector>

namespace sq8l::gui::hd {

namespace {

constexpr int kW = 626, kH = 430;  // the form

// ---------------------------------------------------------------- grain
// The original's surfaces have a fine grey grain: about 1.65 levels of standard deviation,
// a form pixel in size. Here: white noise on a grid of kCells x kCells points per form
// pixel (fixed seed), a little correlated with its neighbours, smoothly interpolated at the
// window's resolution. One sample per form pixel sets the apparent grain size;
// the lattice is normalized separately so changing the spacing keeps its strength.
constexpr int kCells = 1;
constexpr int kGW = kW * kCells + 1, kGH = kH * kCells + 1;

std::vector<float> makeGrainLattice(float neighbourX, float neighbourY) {
    const size_t n = size_t(kGW) * kGH;
    std::vector<float> w(n), t(n), g(n);
    uint32_t s = 0x2545F491u;
    auto next = [&s] {
        s ^= s << 13, s ^= s >> 17, s ^= s << 5;
        return (float(s >> 8) + 0.5f) * (1.f / 16777216.f);
    };
    for (size_t i = 0; i < n; i += 2) {  // Gaussian (Box-Muller)
        const float r = std::sqrt(-2.f * std::log(next())), a = 6.2831853f * next();
        w[i] = r * std::cos(a);
        if (i + 1 < n) w[i + 1] = r * std::sin(a);
    }
    auto at = [](const std::vector<float>& v, int x, int y) {
        return v[size_t(clampi(y, 0, kGH - 1)) * kGW + size_t(clampi(x, 0, kGW - 1))];
    };
    for (int y = 0; y < kGH; y++)
        for (int x = 0; x < kGW; x++)
            t[size_t(y) * kGW + x] = at(w, x, y) + neighbourX * (at(w, x - 1, y) + at(w, x + 1, y));
    double sum2 = 0;
    for (int y = 0; y < kGH; y++)
        for (int x = 0; x < kGW; x++) {
            const float v = at(t, x, y) + neighbourY * (at(t, x, y - 1) + at(t, x, y + 1));
            g[size_t(y) * kGW + x] = v;
            sum2 += double(v) * v;
        }
    const float norm = float(1.65 / std::sqrt(sum2 / double(n)));
    for (float& v : g) v *= norm;
    return g;
}

}  // namespace

float grain(float x, float y) {
    static const auto g = makeGrainLattice(0.1f, 0.1f);
    // grid point i at form x = (i + off) / kCells: at 1x the pixel centres fall on grid points
    constexpr float off = kCells % 2 ? 0.5f : 0.f;
    const float u = x * kCells - off, v = y * kCells - off;
    const float u0 = std::floor(u), v0 = std::floor(v);
    float tx = u - u0, ty = v - v0;
    tx = tx * tx * (3 - 2 * tx), ty = ty * ty * (3 - 2 * ty);
    const int x0 = clampi(int(u0), 0, kGW - 1), x1 = clampi(int(u0) + 1, 0, kGW - 1);
    const int y0 = clampi(int(v0), 0, kGH - 1), y1 = clampi(int(v0) + 1, 0, kGH - 1);
    auto at = [](int xx, int yy) { return g[size_t(yy) * kGW + xx]; };
    return (at(x0, y0) * (1 - tx) + at(x1, y0) * tx) * (1 - ty) + (at(x0, y1) * (1 - tx) + at(x1, y1) * tx) * ty;
}

namespace {

Color withGrain(Color c, float levels) {
    const int d = int(std::lround(levels));
    return rgb(clampi(ch(c, 16) + d, 0, 255), clampi(ch(c, 8) + d, 0, 255), clampi(ch(c, 0) + d, 0, 255));
}

// The grain values for the whole window at one scale. The surfaces overlap (the frame is
// mostly covered by the two panel surfaces), so sampling the lattice once per pixel and
// reusing it for every layer avoids evaluating the same grain several times.
struct GrainMap {
    float scale = 0.f;
    int w = 0, h = 0;
    std::vector<float> px;
};

const GrainMap& grainMapFor(float S, int w, int h) {
    static GrainMap map;
    if (map.scale != S || map.w != w || map.h != h) {
        map.scale = S;
        map.w = w;
        map.h = h;
        map.px.resize(size_t(w) * size_t(h));
        // Match the panel crop's one-pixel correlation in each direction.
        static const auto g = makeGrainLattice(0.238f, 0.233f);
        constexpr float off = kCells % 2 ? 0.5f : 0.f;
        // Horizontal lattice indices and smoothstep weights are the same for every row.
        std::vector<int> x0(static_cast<size_t>(w)), x1(static_cast<size_t>(w));
        std::vector<float> tx(static_cast<size_t>(w));
        for (int x = 0; x < w; x++) {
            const float u = (x + 0.5f) / S * kCells - off;
            const float u0 = std::floor(u);
            float t = u - u0;
            t = t * t * (3 - 2 * t);
            tx[size_t(x)] = t;
            x0[size_t(x)] = clampi(int(u0), 0, kGW - 1);
            x1[size_t(x)] = clampi(int(u0) + 1, 0, kGW - 1);
        }
        for (int y = 0; y < h; y++) {
            const float v = (y + 0.5f) / S * kCells - off;
            const float v0 = std::floor(v);
            float ty = v - v0;
            ty = ty * ty * (3 - 2 * ty);
            const int y0 = clampi(int(v0), 0, kGH - 1), y1 = clampi(int(v0) + 1, 0, kGH - 1);
            const float* r0 = &g[size_t(y0) * kGW];
            const float* r1 = &g[size_t(y1) * kGW];
            float* out = &map.px[size_t(y) * size_t(w)];
            const float it = 1.f - ty;
            for (int x = 0; x < w; x++) {
                const size_t i = size_t(x);
                const float a = r0[x0[i]] * (1.f - tx[i]) + r0[x1[i]] * tx[i];
                const float b = r1[x0[i]] * (1.f - tx[i]) + r1[x1[i]] * tx[i];
                out[i] = a * it + b * ty;
            }
        }
    }
    return map;
}

// A surface: a rectangle (form coordinates) of colour c with `amount` of the grain; the
// grain fades out from x = fadeFrom to x = fadeTo when they are given.
void surface(Hd& hd, float S, const GrainMap& gm, float x0, float y0, float x1, float y1, Color c, float amount,
             float fadeFrom = 1e9f, float fadeTo = 1e9f) {
    hd.rect(x0 * S, y0 * S, x1 * S, y1 * S, [=, &gm](int X, int Y) {
        if (amount == 0) return c;
        const float x = (X + 0.5f) / S;
        const float a = x <= fadeFrom ? amount : amount * clampf((fadeTo - x) / (fadeTo - fadeFrom), 0.f, 1.f);
        return a > 0 ? withGrain(c, a * gm.px[size_t(Y) * size_t(gm.w) + size_t(X)]) : c;
    });
}

// ---------------------------------------------------------------- the picture
const Color kOuter = rgb(27, 27, 37), kOutline = rgb(23, 23, 32), kRedShadow = rgb(21, 4, 12);
const Color kFrame = rgb(140, 141, 160), kRed = rgb(121, 1, 36), kPanel = rgb(54, 53, 69);
const Color kLine = rgb(136, 135, 153), kLabelColour = rgb(141, 142, 160), kMenuColour = rgb(119, 118, 136);
const Color kLogo = rgb(147, 145, 168), kBezelRing = rgb(44, 43, 57);

// The hand-drawn artwork (signal-lines.svg and logo.svg) is converted to polygons
// at build time into SvgLinesData.h by tools/ui_layers.py. Both are drawn in this pass.

// Labels: Arial (here Liberation Sans) bold italic 14 (menus) and 11 pixels, italic 10;
// the left end of the baseline.
enum Style { kMenu, kLabel, kSmall };
const struct {
    const char* text;
    float x, y;
    Style style;
} kLabels[] = {
    {"FILE", 26.375f, 16.750f, kMenu}, {"OPTIONS", 72.375f, 16.750f, kMenu}, {"INFO", 150.375f, 16.750f, kMenu},
    {"PANIC", 199.375f, 16.875f, kMenu}, {"BANK", 323.375f, 46.750f, kLabel}, {"WRITE", 388.500f, 46.750f, kLabel},
    {"INIT", 444.250f, 46.750f, kLabel}, {"SEND", 504.250f, 46.750f, kLabel}, {"REQ", 555.375f, 46.750f, kLabel},
    {"OSC 1-3", 159.375f, 104.875f, kLabel}, {"DCA 1-3", 279.125f, 104.875f, kLabel},
    {"MONO", 557.375f, 104.750f, kLabel},
    {"SYNC", 108.250f, 122.875f, kLabel}, {"MIX", 40.250f, 132.875f, kLabel}, {"FILTER", 378.875f, 132.750f, kLabel},
    {"DCA 4", 451.250f, 132.750f, kLabel}, {"AM", 255.250f, 137.750f, kLabel}, {"MODES", 554.375f, 143.875f, kLabel},
    {"/ EMU", 558.250f, 154.750f, kLabel}, {"LFO 1", 56.375f, 363.750f, kLabel}, {"2", 113.250f, 363.875f, kLabel},
    {"3", 160.250f, 363.750f, kLabel}, {"4", 205.250f, 363.875f, kLabel}, {"ENV 1", 250.250f, 363.875f, kLabel},
    {"2", 308.250f, 363.875f, kLabel}, {"3", 355.250f, 363.750f, kLabel}, {"4", 400.250f, 363.875f, kLabel},
    {"MAT 1", 447.125f, 363.750f, kLabel}, {"2", 505.250f, 363.875f, kLabel}, {"3", 551.250f, 363.750f, kLabel},
    {"Left", 502.000f, 117.000f, kSmall}, {"pan", 473.000f, 168.000f, kSmall}, {"Right", 499.000f, 185.875f, kSmall},
};

// Signed distance (form pixels, positive outside) to a rounded rectangle whose four corners
// may have different radii. On an edge the selected radius cancels out, so this is continuous.
float roundedDistance(float x, float y, float x0, float y0, float x1, float y1, const float r[4]) {
    const float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    const float hx = (x1 - x0) * 0.5f, hy = (y1 - y0) * 0.5f;
    const float px = x - cx, py = y - cy;
    const float rad = px >= 0.f ? (py >= 0.f ? r[2] : r[1]) : (py >= 0.f ? r[3] : r[0]);
    const float qx = std::fabs(px) - (hx - rad), qy = std::fabs(py) - (hy - rad);
    return std::hypot(std::max(qx, 0.f), std::max(qy, 0.f)) + std::min(std::max(qx, qy), 0.f) - rad;
}

float smoothRamp(float v) {
    v = clampf(v, 0.f, 1.f);
    return v * v * (3.f - 2.f * v);
}

// A display bezel: the black opening (form coordinates) with rounded corners, in a dark ring,
// lit along the bottom (brighter to the right) and the right side (from a few pixels below
// the top).
void bezel(Hd& hd, float S, float x0, float y0, float x1, float y1) {
    const float r = 7.f;
    const float hx0 = x0 - 1.2f, hy0 = y0 - 1.2f, hx1 = x1 + 2.6f, hy1 = y1 + 1.6f;
    hd.roundRect(hx0 * S, hy0 * S, hx1 * S, hy1 * S, (r + 1.5f) * S, [=](float fx, float fy) {
        const float x = hx0 + fx * (hx1 - hx0), y = hy0 + fy * (hy1 - hy0);
        const float level = y > y1 ? 99.f + 31.f * clampf(((x - x0) / (x1 - x0) - 0.1f) / 0.5f, 0.f, 1.f)
                                   : 54.f + 68.f * clampf((y - y0 - 3.f) / 9.f, 0.f, 1.f);
        const float k = level / 142.f;
        return rgb(int(140 * k + 0.5f), int(141 * k + 0.5f), int(160 * k + 0.5f));
    });
    hd.roundRect(hx0 * S, hy0 * S, (x1 + 1.6f) * S, (y1 + 0.6f) * S, (r + 1.f) * S,
                 [](float, float) { return kBezelRing; });
    hd.roundRect(x0 * S, y0 * S, x1 * S, y1 * S, r * S, [](float, float) { return Color(0); });
}

// At the top-right and bottom-left corners the base bezel's lit lip is clipped by the dark
// ring and tapers away. Redraw the lip as a constant-width band over just those corners: it
// follows the base bezel's lip path, and its colour fades into the ring around the corner
// instead of the line thinning out. The other corners, the opening and the rest of the panel
// stay exactly as the base bezel draws them.
void bezelCornerFade(Hd& hd, float S, float x0, float y0, float x1, float y1, bool upperRight) {
    constexpr float lipWidth = 1.0f;
    constexpr float r = 7.f;
    // Same lip centreline as the base bezel's visible lip. The corner band uses the base
    // opening's radius, rather than the old fitted per-corner radii, so it fits the unchanged
    // bezel geometry.
    const float lx0 = x0 - 0.8f, ly0 = y0 - 0.8f, lx1 = x1 + 2.15f, ly1 = y1 + 1.15f;
    const float lipRadius[4] = {r + 0.55f, r + 0.55f, r + 0.55f, r + 0.55f};
    const float openRadius[4] = {r, r, r, r};
    const Color ring = kBezelRing;
    const Color bottomLow = rgb(96, 97, 117), bottomMid = rgb(114, 112, 136), bottomHigh = rgb(127, 127, 153);
    const Color rightHigh = rgb(120, 118, 142);

    const Rect area = upperRight
        ? hd.area((x1 - 12.f) * S, (y0 - 2.f) * S, (x1 + 4.f) * S, (y0 + 18.f) * S, 1.f)
        : hd.area((x0 - 2.f) * S, (y1 - 16.f) * S, (x0 + 18.f) * S, (y1 + 4.f) * S, 1.f);
    for (int py = area.top; py < area.bottom; ++py) {
        for (int px = area.left; px < area.right; ++px) {
            const float x = (px + 0.5f) / S, y = (py + 0.5f) / S;
            // Fade the whole treatment out along the straight edges so it meets the base
            // bezel without a seam.
            const float mx = upperRight ? smoothRamp((x - (x1 - 12.f)) / 2.f)
                                        : smoothRamp(((x0 + 18.f) - x) / 8.f);
            const float my = upperRight ? smoothRamp(((y0 + 18.f) - y) / 4.f)
                                        : smoothRamp((y - (y1 - 16.f)) / 2.f);
            const float mask = mx * my;
            if (mask <= 0.f) continue;

            const float lipDistance = roundedDistance(x, y, lx0, ly0, lx1, ly1, lipRadius);
            const float outer = clampf(0.5f - (lipDistance - lipWidth * 0.5f) * S, 0.f, 1.f);
            if (outer <= 0.f) continue;

            // The wall inside the lip's outer edge; near the bottom it sits in shadow.
            const float bottomWall = smoothRamp((y - (y1 - 9.f)) / 10.f);
            Color colour = mix(ring, rgb(22, 23, 28), bottomWall);
            const float lipCoverage = clampf(0.5f - (std::fabs(lipDistance) - lipWidth * 0.5f) * S, 0.f, 1.f);
            if (lipCoverage > 0.f) {
                // Keep the band's width; fade its colour to the ring near the two dark ends.
                const float sideRight = smoothRamp((x - (x1 - 0.5f)) / 2.6f);
                const float sideBottom = smoothRamp((y - (y1 - 0.5f)) / 1.8f);
                const float rightFade = smoothRamp((y - (y0 + 1.5f)) / 12.f);
                const float bottomFade = smoothRamp((x - (x0 + 0.5f)) / 8.f);
                const float rightWeight = rightFade * sideRight;
                const float bottomWeight = bottomFade * sideBottom;
                const float midStep = smoothRamp((x - 133.f) / 10.f), highStep = smoothRamp((x - 238.f) / 12.f);
                const Color bottomColour = mix(mix(bottomLow, bottomMid, midStep), bottomHigh, highStep);
                const float weight = std::max(rightWeight, bottomWeight);
                const Color lit = rightWeight > bottomWeight ? rightHigh : bottomColour;
                colour = mix(ring, lit, weight);
            }
            // Keep the display opening black with the base bezel's radius.
            const float opening = clampf(0.5f - roundedDistance(x, y, x0, y0, x1, y1, openRadius) * S, 0.f, 1.f);
            colour = mix(colour, Color(0), opening);
            hd.blend(px, py, colour, outer * mask);
        }
    }
}

// A round metal head with a square socket in a soft contact shadow.
void screw(Hd& hd, float S, float cx, float cy, bool panelRim = false) {
    constexpr float headRadius = 5.487f;
    const float shadowRadius = panelRim ? 6.70f : 9.114f;
    constexpr float socketHalf = 1.965f;
    constexpr float headX = -0.365f, headY = -0.309f;
    const float extent = panelRim ? 9.f : shadowRadius;
    const Rect area = hd.area((cx - extent) * S, (cy - extent) * S,
                              (cx + extent) * S, (cy + extent) * S, S);
    const auto smooth = [](float t) {
        t = clampf(t, 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    };
    const auto coverage = [S](float d) { return clampf(d * S + 0.5f, 0.f, 1.f); };
    for (int Y = area.top; Y < area.bottom; ++Y)
        for (int X = area.left; X < area.right; ++X) {
            const float x = (X + 0.5f) / S - cx, y = (Y + 0.5f) / S - cy;
            const float shadowDistance = std::hypot((x + 0.289f) * 1.006f, y + 0.143f);
            const float shadowFade = smooth((shadowRadius - shadowDistance) / (shadowRadius - headRadius));
            const float shadow = 0.471f * std::pow(shadowFade, 0.70f);
            Color& pixel = hd.b.row(Y)[X];
            Color color = mix(pixel, 0, shadow);
            if (panelRim) {
                // The painted edge of the mounting recess catches light beyond
                // the contact shadow, strongest along its lower lip.
                constexpr float rimRadius = 7.10f, rimWidth = 0.48f;
                const float distance = (std::hypot(x + 0.42f, y - 0.11f) - rimRadius) / rimWidth;
                const float rim = std::exp(-0.5f * distance * distance);
                const float light = 0.105f + 0.004f * y;
                color = mix(color, rgb(105, 105, 116), light * rim);
            }
            const float sx = x - headX, sy = y - headY;
            const float headDistance = std::hypot(sx * 0.869f, sy * 0.919f);
            const float headCoverage = coverage(headRadius - headDistance);
            if (headCoverage > 0.f) {
                const float socketDistance = std::max(std::fabs(sx), std::fabs(sy));
                const float socketCoverage = coverage(socketHalf - std::fabs(sx)) *
                                             coverage(socketHalf - std::fabs(sy));
                const float floorFade = smooth((socketHalf - socketDistance) / socketHalf);
                const float floor = 1.07f + 19.90f * std::pow(floorFade, 0.62f);

                // Two overlapping ramps blend the lighter shoulder into the
                // dark metal beside the socket and toward the outside of the head.
                const float shoulderIn = smooth((headDistance - 1.662f) / 1.10f);
                const float shoulderOut = smooth((4.10f - headDistance) / 1.679f);
                const float shoulder = shoulderIn * shoulderOut;
                const float falloff = smooth((headRadius - headDistance) / 2.936f);
                const float light = 2.f - 0.90f * sx + 1.58f * sy;
                const float bevel = 22.71f * smooth(1.f - (socketDistance - socketHalf) / 1.2f) *
                                    clampf(0.5f + (sx - sy) * 0.16f, 0.f, 1.f);
                const float ringLight = 38.67f - 0.10f * sx - 8.53f * sy;
                // A broad upper-left reflection with a small, brighter core.
                const float gx = (sx + 5.14f) / 0.87f, gy = (sy + 2.97f) / 1.73f;
                const float coreX = (sx + 4.35f) / 0.36f, coreY = (sy + 2.119f) / 0.45f;
                const float glint = 400.f * std::exp(-0.5f * (gx * gx + gy * gy)) +
                                    95.f * std::exp(-0.5f * (coreX * coreX + coreY * coreY));
                const float metal = 5.76f + falloff * (light + bevel + glint) + ringLight * shoulder;
                const int level = clampi(int(std::lround(metal + (floor - metal) * socketCoverage)), 0, 255);
                color = mix(color, rgb(level, level, level), headCoverage);
            }
            pixel = color;
        }
}

}  // namespace

void drawPanel(Hd& hd, float S, TextRenderer& text) {
    // the window around the panel (grain behind the menus, fading out to the right), the
    // panel's outline and frame, the red band, the two surfaces
    const GrainMap& gm = grainMapFor(S, hd.b.width(), hd.b.height());
    hd.fill(hd.clip, kOuter);  // (all of it: the window may be a fraction of a pixel larger)
    surface(hd, S, gm, 0, 0, 300, 22, kOuter, 0.69f, 230, 300);
    surface(hd, S, gm, 7, 22, 618, 409, kOutline, 0);
    surface(hd, S, gm, 9, 23, 616, 24, kRedShadow, 0);
    surface(hd, S, gm, 9, 24, 616, 407, kFrame, 1);
    surface(hd, S, gm, 9, 24, 616, 33, kRed, 0.8f);
    surface(hd, S, gm, 16, 33, 609, 81, kPanel, 1);
    surface(hd, S, gm, 16, 88, 609, 398, kPanel, 1);
    // the displays, each with its base bezel. The top-right and bottom-left corner of each
    // display gets the constant-width, fading lip; the top-left and bottom-right corners stay
    // as the base bezel draws them.
    bezel(hd, S, 23.2f, 41.2f, 271.4f, 69.4f);
    bezelCornerFade(hd, S, 23.2f, 41.2f, 271.4f, 69.4f, true);
    bezelCornerFade(hd, S, 23.2f, 41.2f, 271.4f, 69.4f, false);
    bezel(hd, S, 25.2f, 242.2f, 596.4f, 297.4f);
    bezelCornerFade(hd, S, 25.2f, 242.2f, 596.4f, 297.4f, true);
    bezelCornerFade(hd, S, 25.2f, 242.2f, 596.4f, 297.4f, false);
    // the hand-drawn signal-flow and logo layers, in form coordinates. Fill each whole
    // path together so the logo's counter-clockwise subpaths cut holes (the "8").
    hd.polygons(kSvgLines.data(), static_cast<int>(kSvgLines.size()), kLine, S);
    hd.polygons(kSvgLogo.data(), static_cast<int>(kSvgLogo.size()), kLogo, S);
    for (const auto& l : kLabels) {
        Font f;
        f.face = "Arial";
        f.height = l.style == kMenu ? -14 : l.style == kLabel ? -11 : -10;
        f.bold = l.style != kSmall;
        f.italic = true;
        f.color = l.style == kMenu ? kMenuColour : kLabelColour;
        // (the original's strokes are heavier: its text was hinted at 1x)
        const float embolden = l.style == kMenu ? 0.33f : l.style == kLabel ? 0.5f : 0.45f;
        text.drawTextScaled(hd.b, l.x * S, l.y * S, S, hd.clip, f, l.text, embolden);
    }
    for (const auto& s : {std::pair{12.86f, 11.88f}, {612.88f, 11.88f}, {12.80f, 418.96f}, {612.80f, 418.97f}})
        screw(hd, S, s.first, s.second, true);
    screw(hd, S, 30.40f, 206.04f);
    screw(hd, S, 595.40f, 206.07f);
}

}  // namespace sq8l::gui::hd
