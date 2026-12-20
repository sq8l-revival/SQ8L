#include "HdRenderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include "EditorView.h"
#include "HdDraw.h"
#include "HdPanel.h"
#include "PanelArt.h"
#include "Sprite.h"

namespace sq8l::gui {

namespace {

using namespace hd;

constexpr float kPi = 3.14159265358979f;
constexpr Color kNoFrame = 0xFFFFFFFFu;  // (colours are 0x00RRGGBB)

// ---------------------------------------------------------------- glyphs read from the original
// A display character as segments (shapes from art/, in sprite pixels). Which segments a
// frame lights is read from the frame itself: a segment is lit when its probe pixels, which
// no other segment touches, are bright.
struct Seg {
    int px0, py0, px1, py1;  // probe pixels into the original bitmap
    float level = 1.f;       // brightness when lit
    bool drawable = true;    // false = keep bit/probe for compatibility, but don't draw
    const ArtPolygon* poly = nullptr;  // exact SVG shape (sprite coords)
};

struct SegmentFont {
    std::vector<Seg> segs;
    size_t ghosts = 0;  // the first `ghosts` segments also show unlit (dim)
    float glowGain = 1.f;
    float ghostBlur = 0.f;   // sprite-px sigma for unlit segments, 0 = sharp
    float ghostAlpha = 1.f;  // opacity for unlit segments
    float edgeDarken = 0.f;  // 0..1 darken edges toward center for lit segments
    std::vector<uint32_t> lit;  // per frame: bit i = segment i lit
    Color litColor = 0, ghostColor = 0, background = 0;
};

int channelOf(Color c, int channel) { return ch(c, channel == 0 ? 16 : channel == 1 ? 8 : 0); }

SegmentFont analyse(std::vector<Seg> segs, size_t ghosts, const Sprite& sprite, int channel, int threshold) {
    SegmentFont font;
    font.segs = std::move(segs);
    font.ghosts = ghosts;
    font.lit.assign(size_t(sprite.count()), 0);
    int brightest = 0;
    for (int f = 0; f < sprite.count(); f++) {
        const ImageView img = sprite.frame(f);
        for (size_t s = 0; s < font.segs.size(); s++) {
            const Seg& g = font.segs[s];
            const int probe =
                std::min(channelOf(img.at(g.px0, g.py0), channel), channelOf(img.at(g.px1, g.py1), channel));
            if (probe > threshold)
                font.lit[size_t(f)] |= 1u << s;
        }
        for (int y = 0; y < img.height; y++)
            for (int x = 0; x < img.width; x++) brightest = std::max(brightest, channelOf(img.at(x, y), channel));
    }
    // lit colour: the average of the brightest pixels (the cores of the lit segments)
    long sum[3] = {}, n = 0;
    for (int f = 0; f < sprite.count(); f++) {
        const ImageView img = sprite.frame(f);
        for (int y = 0; y < img.height; y++)
            for (int x = 0; x < img.width; x++) {
                const Color c = img.at(x, y);
                if (channelOf(c, channel) < brightest - 16) continue;
                sum[0] += ch(c, 16), sum[1] += ch(c, 8), sum[2] += ch(c, 0), n++;
            }
    }
    if (n) font.litColor = rgb(int(sum[0] / n), int(sum[1] / n), int(sum[2] / n));
    // background and unlit segments from the blank first frame
    const ImageView blank = sprite.frame(0);
    font.background = blank.at(0, 0);
    long g[3] = {};
    for (size_t s = 0; s < ghosts; s++) {
        const Color c = blank.at(font.segs[s].px0, font.segs[s].py0);
        g[0] += ch(c, 16), g[1] += ch(c, 8), g[2] += ch(c, 0);
    }
    if (ghosts) font.ghostColor = rgb(int(g[0] / long(ghosts)), int(g[1] / long(ghosts)), int(g[2] / long(ghosts)));
    return font;
}

// charGIF (11x18): VFD segments from art/vfd-character.svg, mapped to the original 18-bit
// layout (a1,a2,b,c,d1,d2,e,f,g1,g2,h,i,j,k,l,m,underline,dp). The replacement draws
// top/bottom as single bars, so a2/d2 keep their original probes/bits for compatibility but
// are not drawn separately.
SegmentFont makeVfdFont(const Sprite& sprite) {
    auto S = [](int px0, int py0, int px1, int py1, const ArtPolygon* poly, bool drawable = true) {
        return Seg{px0, py0, px1, py1, 1.f, drawable, poly};
    };
    const ArtPolygon* P = kVfdSegmentArt;  // a b c d e f g1 g2 h i j k l m underline dp
    std::vector<Seg> s = {
        S(5, 1, 5, 1, &P[0], true),     // 0 a1 (top, merged a1+a2)
        S(8, 1, 8, 1, &P[0], false),    // 1 a2 (probe only)
        S(9, 3, 9, 4, &P[1], true),     // 2 b
        S(8, 8, 8, 9, &P[2], true),     // 3 c
        S(4, 11, 4, 11, &P[3], true),   // 4 d1 (bottom, merged d1+d2)
        S(6, 11, 6, 11, &P[3], false),  // 5 d2 (probe only)
        S(2, 8, 2, 9, &P[4], true),     // 6 e
        S(3, 3, 3, 4, &P[5], true),     // 7 f
        S(4, 6, 4, 6, &P[6], true),     // 8 g1
        S(7, 6, 7, 6, &P[7], true),     // 9 g2
        S(4, 3, 4, 4, &P[8], true),     // 10 h
        S(5, 4, 5, 5, &P[9], true),     // 11 i
        S(7, 3, 7, 4, &P[10], true),    // 12 j
        S(3, 9, 4, 8, &P[11], true),    // 13 k
        S(5, 7, 5, 8, &P[12], true),    // 14 l
        S(6, 8, 6, 9, &P[13], true),    // 15 m
        S(2, 14, 6, 14, &P[14], true),  // 16 underline
        S(9, 11, 9, 11, &P[15], true),  // 17 Decimal point
    };
    SegmentFont font = analyse(std::move(s), 17, sprite, 1, 145);
    font.glowGain = 0.5f;  // a halo that does not soften the characters
    font.ghostColor = mix(font.ghostColor, font.litColor, 0.08f);
    font.ghostBlur = 0.f;    // same size as lit
    font.ghostAlpha = 0.4f;  // 40% opacity on black background, behind the lit text
    font.edgeDarken = 0.55f;  // brighter center, darker edges
    return font;
}

// numCharGIF (18x23): 7 segments from art/led-digit.svg, bit order a,b,c,d,e,f,g.
SegmentFont makeLedFont(const Sprite& sprite) {
    auto S = [](int px0, int py0, int px1, int py1, const ArtPolygon* poly) {
        return Seg{px0, py0, px1, py1, 1.f, true, poly};
    };
    const ArtPolygon* P = kLedSegmentArt;  // a b c d e f g
    std::vector<Seg> s = {
        S(9, 3, 9, 3, &P[0]),     // 0 a
        S(13, 6, 13, 7, &P[1]),   // 1 b
        S(12, 14, 12, 15, &P[2]), // 2 c
        S(8, 18, 8, 18, &P[3]),   // 3 d
        S(4, 14, 4, 15, &P[4]),   // 4 e
        S(5, 6, 5, 7, &P[5]),     // 5 f
        S(8, 11, 8, 11, &P[6]),   // 6 g
    };
    SegmentFont font = analyse(std::move(s), 7, sprite, 0, 150);
    font.glowGain = 0.55f;
    return font;
}

const SegmentFont& vfdFont(const Sprite& sprite) {
    static const SegmentFont font = makeVfdFont(sprite);
    return font;
}
const SegmentFont& ledDigitFont(const Sprite& sprite) {
    static const SegmentFont font = makeLedFont(sprite);
    return font;
}

bool polyInside(const std::pair<float, float>* p, int n, float px, float py) {
    bool in = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        const float xi = p[i].first, yi = p[i].second;
        const float xj = p[j].first, yj = p[j].second;
        if ((yi > py) != (yj > py) && px < xi + (py - yi) * (xj - xi) / (yj - yi)) in = !in;
    }
    return in;
}

void blurMask(std::vector<float>& buf, int w, int h, float sigma) {
    if (sigma <= 0.5f || w <= 0 || h <= 0) return;
    const int r = std::max(1, int(std::ceil(sigma * 3.f)));
    std::vector<float> kernel(size_t(r * 2 + 1));
    float sum = 0;
    for (int i = -r; i <= r; i++) {
        const float v = std::exp(-0.5f * float(i * i) / (sigma * sigma));
        kernel[size_t(i + r)] = v;
        sum += v;
    }
    for (float& v : kernel) v /= sum;
    std::vector<float> tmp(size_t(w * h));
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float acc = 0;
            for (int k = -r; k <= r; k++) {
                const int xx = std::clamp(x + k, 0, w - 1);
                acc += buf[size_t(y * w + xx)] * kernel[size_t(k + r)];
            }
            tmp[size_t(y * w + x)] = acc;
        }
    }
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float acc = 0;
            for (int k = -r; k <= r; k++) {
                const int yy = std::clamp(y + k, 0, h - 1);
                acc += tmp[size_t(yy * w + x)] * kernel[size_t(k + r)];
            }
            buf[size_t(y * w + x)] = acc;
        }
    }
}

// ---------------------------------------------------------------- segment sprites
// Every segment shape is rasterised once per scale (and one of four subpixel phases) into
// its unlit ghost, lit glow and lit core layers. A glyph is then only a handful of alpha
// blits, so a cell costs the same whether it is drawn once or many times; the soft layers
// are pre-baked, and the multi-pass segment is never rasterised per cell.
struct SegLayer {
    int x = 0, y = 0, w = 0, h = 0;  // relative to the cell's integer origin
    std::vector<Color> color;
    std::vector<float> alpha;
    bool empty() const { return w <= 0 || h <= 0 || alpha.empty(); }
};

struct SegSprite {
    SegLayer ghost, glow, core;
    bool built = false;
};

struct SegmentSprites {
    const SegmentFont* font = nullptr;
    std::array<std::array<std::vector<SegSprite>, 4>, 4> phase;  // [phaseY][phaseX]
};

// One per renderer: only the current zoom is kept.
struct SegmentSpriteCache {
    float scale = -1.f;
    std::vector<SegmentSprites> fonts;
};

SegmentSprites& spritesFor(SegmentSpriteCache& cache, const SegmentFont& font, float S) {
    if (cache.scale != S) {
        cache.scale = S;
        cache.fonts.clear();
    }
    for (SegmentSprites& f : cache.fonts)
        if (f.font == &font) return f;
    cache.fonts.emplace_back();
    cache.fonts.back().font = &font;
    return cache.fonts.back();
}

Color segColour(const SegmentFont& font, const Seg& s) {
    return s.level < 1 ? mix(font.background, font.litColor, s.level) : font.litColor;
}

SegLayer layerForBox(const Rect& box) {
    SegLayer l;
    l.x = box.left;
    l.y = box.top;
    l.w = box.width();
    l.h = box.height();
    if (l.w > 0 && l.h > 0) {
        l.color.resize(size_t(l.w) * size_t(l.h));
        l.alpha.assign(size_t(l.w) * size_t(l.h), 0.f);
    }
    return l;
}

// How far past its cell a glyph can paint, in form pixels: the glow's blur reaches
// ceil(3 * 1.1 S) + 1 window pixels past a segment's shape, 5 form pixels at 1x and less above,
// with room for rounding. A display's items grow their cells by this much, so that no glow
// is cut off at a cell's edge.
constexpr int kGlowReach = 7;

// `phaseX`/`phaseY` are the fractional part of the cell origin (0, .25, .5, .75). The
// layer's x/y are relative to floor(cell origin), so every cell with the same phase can
// reuse it.
void buildSegmentSprite(SegSprite& sprite, const SegmentFont& font, const Seg& seg, float S, float phaseX,
                        float phaseY, bool withGhost) {
    sprite = {};
    sprite.built = true;
    if (!seg.poly || seg.poly->n < 3) return;

    const ArtPolygon& poly = *seg.poly;
    std::vector<std::pair<float, float>> pts(size_t(poly.n));
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < poly.n; i++) {
        const float x = phaseX + poly.pts[i].first * S;
        const float y = phaseY + poly.pts[i].second * S;
        pts[size_t(i)] = {x, y};
        x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
    }

    const float sigmaLit = std::max(1.f, 1.1f * S);
    const float sigmaGhost = font.ghostBlur > 0.f ? std::max(0.5f, font.ghostBlur * S) : 0.f;
    const float sigmaEdge = font.edgeDarken > 0.f ? std::max(0.6f, 0.55f * S) : 0.f;
    const float maxSigma = std::max({sigmaLit, sigmaGhost, sigmaEdge});
    const int pad = int(std::ceil(maxSigma * 3.f)) + 2;
    const Rect box{int(std::floor(x0)) - pad, int(std::floor(y0)) - pad, int(std::ceil(x1)) + pad + 1,
                   int(std::ceil(y1)) + pad + 1};
    const int bw = box.width(), bh = box.height();
    if (bw <= 0 || bh <= 0) return;

    // The expensive part: the shape's coverage, once per segment/phase.
    std::vector<float> mask(size_t(bw * bh), 0.f);
    const Rect core{std::max(box.left, int(std::floor(x0)) - 1), std::max(box.top, int(std::floor(y0)) - 1),
                    std::min(box.right, int(std::ceil(x1)) + 2),
                    std::min(box.bottom, int(std::ceil(y1)) + 2)};
    for (int Y = core.top; Y < core.bottom; Y++) {
        for (int X = core.left; X < core.right; X++) {
            int cov = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++)
                    cov += polyInside(pts.data(), int(pts.size()), X + (sx + 0.5f) * 0.25f,
                                      Y + (sy + 0.5f) * 0.25f);
            if (cov) mask[size_t((Y - box.top) * bw + (X - box.left))] = cov * (1.f / 16.f);
        }
    }

    std::vector<float> inner;
    if (font.edgeDarken > 0.f) {
        inner = mask;
        blurMask(inner, bw, bh, sigmaEdge);
    }

    const Color litColour = segColour(font, seg);
    if (withGhost) {
        std::vector<float> ghost = mask;
        if (sigmaGhost > 0.f) blurMask(ghost, bw, bh, sigmaGhost);
        SegLayer l = layerForBox(box);
        for (size_t i = 0; i < ghost.size(); i++) {
            const float a = ghost[i] * font.ghostAlpha;
            if (a <= 0.001f) continue;
            Color cc = font.ghostColor;
            if (font.edgeDarken > 0.f) {
                const float t = clampf(inner[i] * 2.2f, 0.f, 1.f);
                cc = mix(rgb(0, 0, 0), font.ghostColor, 1.f - font.edgeDarken * (1.f - t));
            }
            l.color[i] = cc;
            l.alpha[i] = a;
        }
        sprite.ghost = std::move(l);
    }

    {
        std::vector<float> glow = mask;
        blurMask(glow, bw, bh, sigmaLit);
        SegLayer l = layerForBox(box);
        for (size_t i = 0; i < glow.size(); i++) {
            const float a = clampf(glow[i] * 2.2f * font.glowGain, 0.f, 1.f);
            if (a <= 0.001f) continue;
            l.color[i] = litColour;
            l.alpha[i] = a;
        }
        sprite.glow = std::move(l);
    }

    {
        SegLayer l = layerForBox(box);
        for (size_t i = 0; i < mask.size(); i++) {
            const float a = mask[i];
            if (a <= 0.001f) continue;
            Color cc = litColour;
            if (font.edgeDarken > 0.f) {
                const float t = clampf(inner[i] * 2.2f, 0.f, 1.f);
                cc = mix(rgb(0, 0, 0), litColour, 1.f - font.edgeDarken * (1.f - t));
            }
            l.color[i] = cc;
            l.alpha[i] = a;
        }
        sprite.core = std::move(l);
    }
}

void blitLayer(Hd& hd, const SegLayer& layer, int ox, int oy) {
    if (layer.empty()) return;
    const int x0 = ox + layer.x, y0 = oy + layer.y;
    const Rect r = Rect{x0, y0, x0 + layer.w, y0 + layer.h}.intersect(hd.clip);
    if (r.empty()) return;
    for (int y = r.top; y < r.bottom; y++) {
        Color* dst = hd.b.row(y);
        const size_t srcRow = size_t((y - y0) * layer.w + (r.left - x0));
        for (int x = r.left; x < r.right; x++) {
            const size_t i = srcRow + size_t(x - r.left);
            const float a = layer.alpha[i];
            if (a <= 0.001f) continue;
            const Color c = layer.color[i];
            dst[x] = a >= 1.f ? c : mix(dst[x], c, a);
        }
    }
}

// One character: unlit segments, then lit glows, then lit cores. Each segment's layers
// are rasterised once per scale and reused for every cell and every redraw.
void drawGlyph(Hd& hd, SegmentSpriteCache& cache, const SegmentFont& font, int frame, float ox, float oy,
               float S) {
    const uint32_t lit = frame >= 0 && frame < int(font.lit.size()) ? font.lit[size_t(frame)] : 0;

    const float qx = std::round(ox * 4.f) * 0.25f;
    const float qy = std::round(oy * 4.f) * 0.25f;
    const int ix = int(std::floor(qx)), iy = int(std::floor(qy));
    const int phaseX = int(std::lround((qx - float(ix)) * 4.f)) & 3;
    const int phaseY = int(std::lround((qy - float(iy)) * 4.f)) & 3;

    SegmentSprites& sprites = spritesFor(cache, font, S);
    auto& phase = sprites.phase[size_t(phaseY)][size_t(phaseX)];
    if (phase.size() != font.segs.size()) phase.resize(font.segs.size());
    auto layerOf = [&](size_t i) -> SegSprite& {
        SegSprite& sp = phase[i];
        if (!sp.built)
            buildSegmentSprite(sp, font, font.segs[i], S, float(phaseX) * 0.25f, float(phaseY) * 0.25f,
                               i < font.ghosts);
        return sp;
    };

    for (size_t i = 0; i < font.ghosts; i++) {
        const Seg& s = font.segs[i];
        if (s.drawable && s.poly && !(lit & (1u << i))) blitLayer(hd, layerOf(i).ghost, ix, iy);
    }
    for (size_t i = 0; i < font.segs.size(); i++) {
        const Seg& s = font.segs[i];
        if (!s.drawable || !s.poly || !(lit & (1u << i))) continue;
        blitLayer(hd, layerOf(i).glow, ix, iy);
    }
    for (size_t i = 0; i < font.segs.size(); i++) {
        const Seg& s = font.segs[i];
        if (!s.drawable || !s.poly || !(lit & (1u << i))) continue;
        blitLayer(hd, layerOf(i).core, ix, iy);
    }
}

// ---------------------------------------------------------------- LEDs, buttons, knobs
// A pixel times a ratio per channel (a shadow from the original's sprites over the panel).
Color times(Color c, const std::array<float, 3>& k) {
    return rgb(clampi(int(std::lround(ch(c, 16) * k[0])), 0, 255), clampi(int(std::lround(ch(c, 8) * k[1])), 0, 255),
               clampi(int(std::lround(ch(c, 0) * k[2])), 0, 255));
}

std::array<float, 3> ratioOf(Color c, Color background) {
    return {ch(c, 16) / std::max(1.f, float(ch(background, 16))), ch(c, 8) / std::max(1.f, float(ch(background, 8))),
            ch(c, 0) / std::max(1.f, float(ch(background, 0)))};
}

// An image of float RGB values (w x h, pixel centres at +0.5) sampled smoothly at (x, y).
std::array<float, 3> sample(const std::vector<std::array<float, 3>>& img, int w, int h, float x, float y) {
    x -= 0.5f, y -= 0.5f;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const float tx = x - x0, ty = y - y0;
    auto at = [&](int xx, int yy) { return img[size_t(clampi(yy, 0, h - 1) * w + clampi(xx, 0, w - 1))]; };
    const auto &a = at(x0, y0), &b = at(x0 + 1, y0), &c = at(x0, y0 + 1), &d = at(x0 + 1, y0 + 1);
    std::array<float, 3> v{};
    for (size_t i = 0; i < 3; i++) v[i] = (a[i] * (1 - tx) + b[i] * tx) * (1 - ty) + (c[i] * (1 - tx) + d[i] * tx) * ty;
    return v;
}

Color bilinear(const std::vector<std::array<float, 3>>& img, int w, int h, float x, float y) {
    const std::array<float, 3> v = sample(img, w, h, x, y);
    return rgb(clampi(int(std::lround(v[0])), 0, 255), clampi(int(std::lround(v[1])), 0, 255),
               clampi(int(std::lround(v[2])), 0, 255));
}

// Indicator LED in form coordinates, evaluated at the output pixel centers.
void drawLed(Hd& hd, bool on, float ox, float oy, float S) {
    const auto smooth = [](float t) {
        t = clampf(t, 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    };
    const auto disc = [&](float x, float y, float radius, float feather) {
        return smooth(0.5f + (radius - std::hypot(x, y)) / feather);
    };
    const float edge = 1.f / S;

    hd.rect(ox, oy, ox + 14.f * S, oy + 14.f * S, [&](int px, int py) {
        const float x = (px + 0.5f - ox) / S, y = (py + 0.5f - oy) / S;
        const float dx = x - 6.76f, dy = y - 6.84f;
        const float bezel = disc(dx, dy, 5.75f, edge);
        const float rimLight = smooth(0.383f + 0.066f * dx + 0.064f * dy);
        const float recess = disc(x - 6.60f, y - 6.60f, 4.49f, edge);
        const Color rim = mix(rgb(6, 4, 7), rgb(115, 107, 141), rimLight);
        Color housing = mix(rim, rgb(9, 0, 0), recess);
        // The lit lens casts red into the recess and across the rim.
        if (on) housing = rgb(ch(housing, 16) + 30, ch(housing, 8), ch(housing, 0));
        const Color base = mix(hd.b.pixel(px, py), housing, bezel);

        const float lens = disc(x - 6.63f, y - 6.57f, 4.05f, edge);
        const float brightness = smooth(1.18f - std::hypot(x - 6.70f, y - 6.55f) / 4.f);
        Color glass = on ? mix(rgb(97, 0, 12), rgb(255, 0, 24), brightness)
                         : mix(rgb(39, 0, 7), rgb(93, 0, 17), brightness);
        const float reflection = disc(x - 5.58f, y - 5.45f, 0.62f, edge);
        glass = mix(glass, on ? rgb(255, 123, 146) : rgb(200, 123, 138), reflection);
        return mix(base, glass, lens);
    });
}

// GraphButton's hover frame: 1 form pixel around the control (the page arrows).
void drawHoverFrame(Hd& hd, float ox, float oy, int w, int h, float S, Color c) {
    if (c == kNoFrame) return;
    const int X0 = int(std::lround(ox)), Y0 = int(std::lround(oy));
    const int X1 = int(std::lround(ox + w * S)), Y1 = int(std::lround(oy + h * S));
    const int t = std::max(1, int(std::lround(S)));
    hd.fill(Rect{X0, Y0, X1, Y0 + t}, c);
    hd.fill(Rect{X0, Y1 - t, X1, Y1}, c);
    hd.fill(Rect{X0, Y0, X0 + t, Y1}, c);
    hd.fill(Rect{X1 - t, Y0, X1, Y1}, c);
}

// Push buttons (ButtGIF, smallButtGIF, upDownGif): a dark border around a body drawn as shapes
// whose colours are fitted to each frame. A white arrow is redrawn as a triangle.
struct ButtonModel {
    bool ok = false;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // border, inclusive (sprite pixels)
    Color border = 0;
    int bw = 0, bh = 0;  // body: (x0 + 1, y0 + 1), bw x bh
    // Per channel. At the sides the one-pixel bevels, the darker of the two at a corner; inside
    // them the sum of these, at (x, y) in body pixels:
    //   k[0] + k[1] * y                   gradient down
    //   k[2] * u(x) + k[3] * u(x)^2       curve across, u = (x - (bw-1)/2) / ((bw-1)/2)
    //   k[4] * exp(-(x/glowX + y/glowY))  glow from the lit corner
    //   k[5] row 1, k[6] column 1, k[7] column bw - 2    the lit line inside the bevel
    std::array<float, 3> left{}, right{}, top{}, bottom{};
    std::array<std::array<float, 3>, 8> k{};
    float glowX = 1, glowY = 1;
    std::array<float, 3> grainAmp{};  // what the shapes leave over
    std::vector<std::array<float, 3>> shade;  // frame: the darkening around the button (1 elsewhere)
    bool arrow = false, arrowUp = false;
    float ax0 = 0, ay0 = 0, ax1 = 0, ay1 = 0;

    float u(float x) const {
        const float c = (bw - 1) * 0.5f;
        return c > 0 ? (x - c) / c : 0.f;
    }
};

constexpr float kButtonGrain = 0.5f;
// The blur reaches two form pixels. Keep one neutral pixel for linear sampling.
constexpr int kButtonShadowPad = 3;

int luma(Color c) { return (ch(c, 16) * 3 + ch(c, 8) * 6 + ch(c, 0)) / 10; }
bool isWhite(Color c) { return ch(c, 16) > 225 && ch(c, 8) > 225 && ch(c, 0) > 225; }

ButtonModel modelButton(const ImageView& f) {
    ButtonModel m;
    int x0 = f.width, y0 = f.height, x1 = -1, y1 = -1;
    for (int y = 0; y < f.height; y++)
        for (int x = 0; x < f.width; x++)
            if (luma(f.at(x, y)) < 28)
                x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
    if (x1 - x0 < 6 || y1 - y0 < 6) return m;
    m.x0 = x0, m.y0 = y0, m.x1 = x1, m.y1 = y1;
    m.border = f.at((x0 + x1) / 2, y0);
    m.bw = x1 - x0 - 1, m.bh = y1 - y0 - 1;
    auto px = [&](int bx, int by) { return f.at(x0 + 1 + bx, y0 + 1 + by); };
    const int shifts[3] = {16, 8, 0};
    const int xi0 = 1, xi1 = m.bw - 2, yi0 = 1, yi1 = m.bh - 2;  // the body inside its bevels
    for (int c = 0; c < 3; c++) {  // the bevels themselves, flat
        auto mean = [&](int bx0, int bx1, int by0, int by1) {
            double s = 0;
            int n = 0;
            for (int by = by0; by <= by1; by++)
                for (int bx = bx0; bx <= bx1; bx++) {
                    if (isWhite(px(bx, by))) continue;  // the arrow: a triangle over the body
                    s += ch(px(bx, by), shifts[c]), n++;
                }
            return n ? float(s / n) : 0.f;
        };
        m.top[size_t(c)] = mean(xi0, xi1, 0, 0);
        m.bottom[size_t(c)] = mean(xi0, xi1, m.bh - 1, m.bh - 1);
        m.left[size_t(c)] = mean(0, 0, yi0, yi1);
        m.right[size_t(c)] = mean(m.bw - 1, m.bw - 1, yi0, yi1);
    }
    // The shapes inside them (least squares): extents fixed, strengths from the frame.
    m.glowX = std::max(1.f, float(m.bw) / 5.f), m.glowY = std::max(1.f, float(m.bh) / 4.f);
    auto basis = [&m](int bx, int by, float* b) {
        const float u = m.u(float(bx));
        b[0] = 1.f;
        b[1] = float(by);
        b[2] = u;
        b[3] = u * u;
        b[4] = std::exp(-(float(bx) / m.glowX + float(by) / m.glowY));
        b[5] = by == 1 ? 1.f : 0.f;
        b[6] = bx == 1 ? 1.f : 0.f;
        b[7] = bx == m.bw - 2 ? 1.f : 0.f;
    };
    constexpr int kN = 8;
    double a[kN][kN] = {}, rhs[kN][3] = {};
    for (int by = yi0; by <= yi1; by++)
        for (int bx = xi0; bx <= xi1; bx++) {
            if (isWhite(px(bx, by))) continue;
            float b[kN];
            basis(bx, by, b);
            for (int i = 0; i < kN; i++) {
                for (int j = 0; j < kN; j++) a[i][j] += double(b[i]) * b[j];
                for (int c = 0; c < 3; c++) rhs[i][c] += double(b[i]) * ch(px(bx, by), shifts[c]);
            }
        }
    bool solved = true;
    for (int i = 0; i < kN; i++) {  // Gaussian elimination with partial pivoting
        int p = i;
        for (int r = i + 1; r < kN; r++)
            if (std::fabs(a[r][i]) > std::fabs(a[p][i])) p = r;
        if (std::fabs(a[p][i]) < 1e-9) {  // (degenerate: too small for the shapes to separate)
            for (auto& t : m.k) t = {};
            for (int c = 0; c < 3; c++) m.k[0][size_t(c)] = float(ch(px(m.bw / 2, m.bh / 2), shifts[c]));
            solved = false;
            break;
        }
        if (p != i) {
            for (int j = 0; j < kN; j++) std::swap(a[i][j], a[p][j]);
            for (int c = 0; c < 3; c++) std::swap(rhs[i][c], rhs[p][c]);
        }
        for (int r = 0; r < kN; r++) {
            if (r == i) continue;
            const double q = a[r][i] / a[i][i];
            for (int j = i; j < kN; j++) a[r][j] -= q * a[i][j];
            for (int c = 0; c < 3; c++) rhs[r][c] -= q * rhs[i][c];
        }
    }
    if (solved)
        for (int i = 0; i < kN; i++)
            for (int c = 0; c < 3; c++) m.k[size_t(i)][size_t(c)] = float(rhs[i][c] / a[i][i]);
    // A robust spread, so a place the shapes miss is not scattered over the face as noise.
    std::vector<float> dev;
    for (int c = 0; c < 3; c++) {
        dev.clear();
        for (int by = yi0; by <= yi1; by++)
            for (int bx = xi0; bx <= xi1; bx++) {
                if (isWhite(px(bx, by))) continue;
                float b[kN];
                basis(bx, by, b);
                double shape = 0;
                for (int i = 0; i < kN; i++) shape += double(b[i]) * m.k[size_t(i)][size_t(c)];
                dev.push_back(float(std::fabs(ch(px(bx, by), shifts[c]) - shape)));
            }
        if (dev.empty()) continue;
        std::nth_element(dev.begin(), dev.begin() + long(dev.size() / 2), dev.end());
        m.grainAmp[size_t(c)] = 1.4826f * dev[dev.size() / 2];
    }
    // the arrow: white pixels, wider at the bottom = pointing up
    int wx0 = f.width, wy0 = f.height, wx1 = -1, wy1 = -1, n = 0;
    for (int y = 0; y < f.height; y++)
        for (int x = 0; x < f.width; x++)
            if (isWhite(f.at(x, y)))
                wx0 = std::min(wx0, x), wy0 = std::min(wy0, y), wx1 = std::max(wx1, x), wy1 = std::max(wy1, y), n++;
    if (n > 6) {
        int top = 0, bottom = 0;
        for (int x = wx0; x <= wx1; x++) top += isWhite(f.at(x, wy0)), bottom += isWhite(f.at(x, wy1));
        m.arrow = true, m.arrowUp = bottom > top;
        m.ax0 = float(wx0), m.ay0 = float(wy0), m.ax1 = float(wx1 + 1), m.ay1 = float(wy1 + 1);
    }
    // the shadow around the button, as a darkening of what is under it (inside the border:
    // as dark as next to it, so that smooth sampling does not lighten the edge)
    const Color bg = f.at(0, 0);
    const int shadeWidth = f.width + 2 * kButtonShadowPad;
    const int shadeHeight = f.height + 2 * kButtonShadowPad;
    m.shade.assign(size_t(shadeWidth * shadeHeight), {1.f, 1.f, 1.f});
    for (int y = 0; y < f.height; y++)
        for (int x = 0; x < f.width; x++) {
            const bool inside = x >= x0 && x <= x1 && y >= y0 && y <= y1;
            const Color c = inside ? f.at(clampi(x, 0, f.width - 1), y1 + 1 < f.height ? y1 + 1 : y1) : f.at(x, y);
            m.shade[size_t((y + kButtonShadowPad) * shadeWidth + x + kButtonShadowPad)] = ratioOf(c, bg);
        }
    // Soften the shadow in the cached 1x mask, keeping the bevel and face crisp.
    constexpr float shadowSigma = 0.65f;
    std::vector<float> channel(m.shade.size());
    for (size_t c = 0; c < 3; c++) {
        for (size_t i = 0; i < channel.size(); i++) channel[i] = m.shade[i][c];
        blurMask(channel, shadeWidth, shadeHeight, shadowSigma);
        for (size_t i = 0; i < channel.size(); i++) m.shade[i][c] = channel[i];
    }
    m.ok = true;
    return m;
}

const ButtonModel& buttonModel(const ImageView& f) {
    static std::mutex lock;
    static std::map<const Color*, ButtonModel> cache;  // the frames are static assets
    std::lock_guard<std::mutex> g(lock);
    auto it = cache.find(f.px);
    if (it == cache.end()) it = cache.emplace(f.px, modelButton(f)).first;
    return it->second;
}

void drawButton(Hd& hd, const ImageView& f, float ox, float oy, float S, Color hoverFrame) {
    const ButtonModel& m = buttonModel(f);
    if (m.ok) {
        // the shadow, then the border and the body over it
        const int shadeWidth = f.width + 2 * kButtonShadowPad;
        const int shadeHeight = f.height + 2 * kButtonShadowPad;
        const float shadowX = ox - kButtonShadowPad * S, shadowY = oy - kButtonShadowPad * S;
        const Rect area = Rect{int(std::floor(shadowX)), int(std::floor(shadowY)),
                               int(std::ceil(shadowX + shadeWidth * S)), int(std::ceil(shadowY + shadeHeight * S))}
                              .intersect(hd.clip);
        for (int Y = area.top; Y < area.bottom; Y++) {
            Color* out = hd.b.row(Y);
            for (int X = area.left; X < area.right; X++)
                out[X] = times(out[X], sample(m.shade, shadeWidth, shadeHeight,
                                             (X + 0.5f - shadowX) / S, (Y + 0.5f - shadowY) / S));
        }
        // On whole window pixels, leaving only the round corners anti-aliased.
        const float X0 = float(std::lround(ox + m.x0 * S)), Y0 = float(std::lround(oy + m.y0 * S));
        const float X1 = float(std::lround(ox + (m.x1 + 1) * S)), Y1 = float(std::lround(oy + (m.y1 + 1) * S));
        hd.roundRect(X0, Y0, X1, Y1, 1.1f * S, [&m](float, float) { return m.border; });
        auto edgeX = [&](int k) { return int(std::lround(ox + float(m.x0 + 1 + k) * S)); };
        auto edgeY = [&](int k) { return int(std::lround(oy + float(m.y0 + 1 + k) * S)); };
        const int xL = edgeX(1), xR = edgeX(m.bw - 1);                 // the body between its bevels
        const int yT = edgeY(1), yH = edgeY(2), yB = edgeY(m.bh - 1);  // top row, highlight, bottom
        const int xH1 = edgeX(2), xH2 = edgeX(m.bw - 2);               // the lit lines down the sides
        const Rect body = Rect{edgeX(0), edgeY(0), edgeX(m.bw), edgeY(m.bh)}.intersect(hd.clip);
        for (int Y = body.top; Y < body.bottom; Y++) {
            const float fy = (Y + 0.5f - oy) / S - float(m.y0 + 1) - 0.5f;  // body coordinates
            const bool rowEdge = Y < yT || Y >= yB;
            const bool highlight = Y >= yT && Y < yH;
            Color* out = hd.b.row(Y);
            for (int X = body.left; X < body.right; X++) {
                const float fx = (X + 0.5f - ox) / S - float(m.x0 + 1) - 0.5f;
                const bool colEdge = X < xL || X >= xR;
                const bool litLeft = X >= xL && X < xH1, litRight = X >= xH2 && X < xR;
                const float u = m.u(fx);
                int rgbv[3];
                for (size_t c = 0; c < 3; c++) {
                    float v;
                    if (colEdge || rowEdge) {
                        const float side = (X < xL ? m.left : m.right)[c];
                        const float end = (Y < yT ? m.top : m.bottom)[c];
                        v = colEdge && rowEdge ? std::min(side, end) : colEdge ? side : end;
                    } else {
                        v = m.k[0][c] + m.k[1][c] * fy + m.k[2][c] * u + m.k[3][c] * u * u +
                            m.k[4][c] * std::exp(-(fx / m.glowX + fy / m.glowY));
                        if (highlight) v += m.k[5][c];
                        if (litLeft) v += m.k[6][c];
                        if (litRight) v += m.k[7][c];
                        v += kButtonGrain * m.grainAmp[c] / 1.65f *
                             grain((X + 0.5f) / S, (Y + 0.5f) / S);  // (form coordinates)
                    }
                    rgbv[c] = clampi(int(std::lround(v)), 0, 255);
                }
                out[X] = rgb(rgbv[0], rgbv[1], rgbv[2]);
            }
        }
        if (m.arrow) {
            const float ax0 = ox + m.ax0 * S, ax1 = ox + m.ax1 * S, ay0 = oy + m.ay0 * S, ay1 = oy + m.ay1 * S;
            const Color white = rgb(255, 255, 255);
            if (m.arrowUp) hd.triangle((ax0 + ax1) / 2, ay0, ax1, ay1, ax0, ay1, white);
            else hd.triangle(ax0, ay0, ax1, ay0, (ax0 + ax1) / 2, ay1, white);
        }
    }
    drawHoverFrame(hd, ox, oy, f.width, f.height, S, hoverFrame);
}

// The page arrows beside the VFD (scrButtGif 20x18): a green triangle, dim or lit like the
// display's segments, on black.
void drawScrollArrow(Hd& hd, const ImageView& f, float ox, float oy, float S, Color hoverFrame) {
    const Color bg = f.at(0, 0);
    hd.fill(hd.clip, bg);
    int peak = 0;
    Color colour = 0;
    for (int y = 0; y < f.height; y++)
        for (int x = 0; x < f.width; x++)
            if (ch(f.at(x, y), 8) > peak) peak = ch(f.at(x, y), 8), colour = f.at(x, y);
    int x0 = f.width, y0 = f.height, x1 = -1, y1 = -1;
    for (int y = 0; y < f.height; y++)
        for (int x = 0; x < f.width; x++)
            if (ch(f.at(x, y), 8) * 3 > peak)
                x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
    if (x1 >= x0) {
        int top = 0, bottom = 0;
        for (int x = x0; x <= x1; x++) top += ch(f.at(x, y0), 8) * 3 > peak, bottom += ch(f.at(x, y1), 8) * 3 > peak;
        const float X0 = ox + x0 * S, X1 = ox + (x1 + 1) * S, Y0 = oy + y0 * S, Y1 = oy + (y1 + 1) * S;
        std::pair<float, float> triPts[3];
        if (bottom > top) {
            triPts[0] = {(X0 + X1) / 2, Y0}; triPts[1] = {X1, Y1}; triPts[2] = {X0, Y1};
        } else {
            triPts[0] = {X0, Y0}; triPts[1] = {X1, Y0}; triPts[2] = {(X0 + X1) / 2, Y1};
        }
        if (peak > 128) {  // lit: center "LED bulb" - full green at center, fade to black before corners
            float ccx = (triPts[0].first + triPts[1].first + triPts[2].first) / 3.f;
            float ccy = (triPts[0].second + triPts[1].second + triPts[2].second) / 3.f;
            float maxR = 1.f;
            for (const auto& p : triPts) maxR = std::max(maxR, std::hypot(p.first - ccx, p.second - ccy));
            const float pad = 2.5f * S;
            Rect box{int(std::floor(std::min({triPts[0].first, triPts[1].first, triPts[2].first})) - pad),
                     int(std::floor(std::min({triPts[0].second, triPts[1].second, triPts[2].second})) - pad),
                     int(std::ceil(std::max({triPts[0].first, triPts[1].first, triPts[2].first})) + pad + 1),
                     int(std::ceil(std::max({triPts[0].second, triPts[1].second, triPts[2].second})) + pad + 1)};
            box = box.intersect(hd.clip);
            if (!box.empty()) {
                const int bw = box.width(), bh = box.height();
                std::vector<float> mask(size_t(bw * bh), 0.f);
                for (int Y = box.top; Y < box.bottom; Y++) {
                    for (int X = box.left; X < box.right; X++) {
                        int cov = 0;
                        for (int sy = 0; sy < 4; sy++)
                            for (int sx = 0; sx < 4; sx++)
                                cov += polyInside(triPts, 3, X + (sx + 0.5f) * 0.25f, Y + (sy + 0.5f) * 0.25f);
                        if (cov) mask[size_t((Y - box.top) * bw + (X - box.left))] = cov * (1.f / 16.f);
                    }
                }
                std::vector<float> glow = mask;
                blurMask(glow, bw, bh, std::max(1.f, 1.1f * S));  // the displays' blurred glow
                constexpr float glowGain = 0.5f;                   // as in the VFD font
                for (int Y = box.top; Y < box.bottom; Y++) {
                    for (int X = box.left; X < box.right; X++) {
                        const size_t idx = size_t((Y - box.top) * bw + (X - box.left));
                        const float a = mask[idx];
                        const float gr = glow[idx];
                        const float ga = gr > 0.001f ? clampf(gr * 2.2f * glowGain, 0.f, 1.f) : 0.f;
                        const float d = std::hypot(X + 0.5f - ccx, Y + 0.5f - ccy);
                        const float cf = clampf(1.f - d / (maxR * 0.72f), 0.f, 1.f); // 100%, fade before corners
                        // The flat triangle: the blurred glow, then the full-colour core.
                        const Color flat = mix(mix(bg, colour, ga), colour, a);
                        // The radial triangle: the same glow, then the darkened core.
                        const Color cur = mix(mix(bg, colour, ga * cf), cf > 0.001f ? mix(rgb(0, 0, 0), colour, cf) : bg,
                                              cf > 0.001f ? a : 0.f);
                        // 75% the flat triangle, 25% the radial one.
                        hd.blend(X, Y, mix(flat, cur, 0.25f), 1.f);
                    }
                }
            }
        } else {
            hd.triangle(triPts[0].first, triPts[0].second, triPts[1].first, triPts[1].second,
                        triPts[2].first, triPts[2].second, colour);
        }
    }
    drawHoverFrame(hd, ox, oy, f.width, f.height, S, hoverFrame);
}

// Knob (KnobGif, 128 frames 40x40). Measured from the original: the pointer turns about
// (20.17, 22.10), the body has a radius of 11.6, nine ticks every 33.75 degrees. The rest is
// read from the frames: the knob without its pointer (each pixel's median over the frames)
// gives the body's shading and the shadow, smoothly enlarged; the pointer's angle in each
// frame (not linear in the frame number) is its pixels' mean direction.
struct KnobModel {
    static constexpr float kCx = 20.17f, kCy = 22.10f, kBody = 11.6f;
    int w = 0, h = 0;
    std::vector<std::array<float, 3>> body;   // without the pointer
    std::vector<std::array<float, 3>> around;  // the shadow around the body: a darkening (ticks removed)
    std::vector<float> angle;                        // per frame, radians (0 = up, clockwise)
    Color tick = 0, pointer = 0;
};

KnobModel makeKnobModel(const Sprite& sprite) {
    KnobModel m;
    m.w = sprite.frameWidth(), m.h = sprite.frameHeight();
    const size_t n = size_t(m.w * m.h);
    m.body.assign(n, {});
    std::vector<int> v(size_t(sprite.count()));
    const int shifts[3] = {16, 8, 0};
    for (int y = 0; y < m.h; y++)
        for (int x = 0; x < m.w; x++)
            for (size_t c = 0; c < 3; c++) {
                for (int f = 0; f < sprite.count(); f++) v[size_t(f)] = ch(sprite.frame(f).at(x, y), shifts[c]);
                std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end());
                m.body[size_t(y * m.w + x)][c] = float(v[v.size() / 2]);
            }
    // The pointer's rounded root covers the centre in every frame, so the median there is
    // the pointer's bright hub rather than the knob. Fill that small disc from the body
    // just outside it; the shading changes little over a pixel or two.
    {
        constexpr float kHub = 1.8f, kFrom = 2.6f;
        std::array<float, 3> fill{};
        int samples = 0;
        for (int y = 0; y < m.h; y++)
            for (int x = 0; x < m.w; x++) {
                const float r = std::hypot(x + 0.5f - KnobModel::kCx, y + 0.5f - KnobModel::kCy);
                if (r < kFrom - 0.25f || r > kFrom + 0.25f) continue;
                const auto& p = m.body[size_t(y * m.w + x)];
                fill[0] += p[0], fill[1] += p[1], fill[2] += p[2], samples++;
            }
        if (samples) {
            for (float& c : fill) c /= float(samples);
            for (int y = 0; y < m.h; y++)
                for (int x = 0; x < m.w; x++) {
                    const float dx = x + 0.5f - KnobModel::kCx, dy = y + 0.5f - KnobModel::kCy;
                    const float r = std::hypot(dx, dy);
                    if (r >= kHub) continue;
                    m.body[size_t(y * m.w + x)] =
                        r > 0.05f ? sample(m.body, m.w, m.h, KnobModel::kCx + dx / r * kFrom,
                                           KnobModel::kCy + dy / r * kFrom)
                                  : fill;
                }
        }
    }
    const Color bg = sprite.frame(0).at(0, 0);
    auto lumaOf = [](const std::array<float, 3>& p) { return (p[0] * 3 + p[1] * 6 + p[2]) / 10; };
    const float bgLuma = float(luma(bg));
    m.around = m.body;
    long t[3] = {}, tn = 0;
    for (int y = 0; y < m.h; y++)
        for (int x = 0; x < m.w; x++) {
            auto& p = m.around[size_t(y * m.w + x)];
            const float r = std::hypot(x + 0.5f - KnobModel::kCx, y + 0.5f - KnobModel::kCy);
            if (r > KnobModel::kBody + 0.5f && lumaOf(p) > bgLuma + 10) {
                if (lumaOf(p) > bgLuma + 40) t[0] += long(p[0]), t[1] += long(p[1]), t[2] += long(p[2]), tn++;
                p = {float(ch(bg, 16)), float(ch(bg, 8)), float(ch(bg, 0))};
            }
        }
    m.tick = tn ? rgb(int(t[0] / tn), int(t[1] / tn), int(t[2] / tn)) : rgb(110, 110, 118);
    for (auto& q : m.around)
        q = {q[0] / std::max(1.f, float(ch(bg, 16))), q[1] / std::max(1.f, float(ch(bg, 8))),
             q[2] / std::max(1.f, float(ch(bg, 0)))};
    // Replace the old circular rim with the shadow just outside it. Bake this
    // into the shared 1x image so the rotating grooves expose only the shadow.
    constexpr float shadowEdge = KnobModel::kBody + 1.5f;
    const auto originalShadow = m.around;
    for (int y = 0; y < m.h; y++)
        for (int x = 0; x < m.w; x++) {
            const float dx = x + 0.5f - KnobModel::kCx, dy = y + 0.5f - KnobModel::kCy;
            const float r = std::hypot(dx, dy);
            if (r <= 0.f || r >= shadowEdge) continue;
            const float k = shadowEdge / r;
            m.around[size_t(y * m.w + x)] =
                sample(originalShadow, m.w, m.h, KnobModel::kCx + dx * k, KnobModel::kCy + dy * k);
        }
    m.angle.assign(size_t(sprite.count()), 0.f);
    long p[3] = {}, pn = 0;
    for (int f = 0; f < sprite.count(); f++) {
        const ImageView img = sprite.frame(f);
        double sx = 0, sy = 0;
        for (int y = 0; y < m.h; y++)
            for (int x = 0; x < m.w; x++) {
                const float dx = x + 0.5f - KnobModel::kCx, dy = y + 0.5f - KnobModel::kCy, r = std::hypot(dx, dy);
                const int l = luma(img.at(x, y));
                if (r < 3 || r > 11.5f || l <= 120) continue;
                const double a = std::atan2(dx, -dy);
                sx += (l - 120) * std::sin(a), sy += (l - 120) * std::cos(a);
                const Color c = img.at(x, y);
                if (l > 200) p[0] += ch(c, 16), p[1] += ch(c, 8), p[2] += ch(c, 0), pn++;
            }
        m.angle[size_t(f)] = float(std::atan2(sx, sy));
    }
    m.pointer = pn ? rgb(int(p[0] / pn), int(p[1] / pn), int(p[2] / pn)) : rgb(235, 235, 240);
    return m;
}

const KnobModel& knobModel(const Sprite& sprite) {
    static const KnobModel m = makeKnobModel(sprite);
    return m;
}


// `opacity` < 1 leaves the knob half sunk into the background it is drawn over: a knob the
// display page has no parameter for (issue #24, Knob::active).
void drawKnob(Hd& hd, const KnobModel& m, int frame, float ox, float oy, float S, float opacity = 1.f) {
    const Rect area =
        Rect{int(std::lround(ox)), int(std::lround(oy)), int(std::lround(ox + m.w * S)), int(std::lround(oy + m.h * S))}
            .intersect(hd.clip);
    const float R = KnobModel::kBody, inner = R - 1.2f;
    const float pointerAngle = frame >= 0 && frame < int(m.angle.size()) ? m.angle[size_t(frame)] : 0.f;
    constexpr float grooveDepth = 0.5f;  // form pixels
    constexpr float ridgeStep = 2.f * kPi / 10.f;
    for (int Y = area.top; Y < area.bottom; Y++) {
        Color* out = hd.b.row(Y);
        for (int X = area.left; X < area.right; X++) {
            const float sx = (X + 0.5f - ox) / S, sy = (Y + 0.5f - oy) / S;
            const float dx = sx - KnobModel::kCx, dy = sy - KnobModel::kCy, r = std::hypot(dx, dy);
            float radius = R;
            if (r >= R - grooveDepth - 0.5f / S && r <= R + 0.5f / S) {
                // The broad crest is centered under the pointer, with rounded shoulders
                // between it and the groove. Illumination stays fixed as the knob turns.
                const float offset = std::fabs(std::remainder(std::atan2(dx, -dy) - pointerAngle, ridgeStep));
                const float crest = clampf((0.44f - offset / ridgeStep) / 0.24f, 0.f, 1.f);
                radius -= grooveDepth * (1.f - crest * crest * (3.f - 2.f * crest));
            }
            const float a = clampf((radius - r) * S + 0.5f, 0.f, 1.f);
            Color c = a < 1 ? times(out[X], sample(m.around, m.w, m.h, sx, sy)) : 0;
            if (a > 0) {  // body shading, sampled inside its anti-aliased edge
                const float k = r > inner ? inner / r : 1.f;
                const Color body = bilinear(m.body, m.w, m.h, KnobModel::kCx + dx * k, KnobModel::kCy + dy * k);
                c = a >= 1 ? body : mix(c, body, a);
            }
            out[X] = opacity >= 1.f ? c : mix(out[X], c, opacity);
        }
    }
    const float cx = ox + KnobModel::kCx * S, cy = oy + KnobModel::kCy * S;
    for (int i = 0; i < 9; i++) {
        const float t = (-135.f + 33.75f * i) * kPi / 180.f, sx = std::sin(t), sy = -std::cos(t);
        hd.capsule(cx + sx * 15.9f * S, cy + sy * 15.9f * S, cx + sx * 18.8f * S, cy + sy * 18.8f * S, 0.62f * S, 1.f,
                   m.tick, opacity);
    }
    const float sx = std::sin(pointerAngle), sy = -std::cos(pointerAngle);
    hd.capsule(cx + sx * 0.8f * S, cy + sy * 0.8f * S, cx + sx * 11.9f * S, cy + sy * 11.9f * S, 0.75f * S, 1.f,
               m.pointer, opacity);
}

// ---------------------------------------------------------------- the editor
// A control's rectangle in form coordinates (left/top are relative to the parent window).
Rect absRect(const Control& c, int x, int y, int w, int h) {
    int ax = c.left(), ay = c.top();
    for (const Control* p = c.parent; p; p = p->parent) ax += p->left(), ay += p->top();
    return boundsRect(ax + x, ay + y, w, h);
}

Rect toWindow(const Rect& r, double S) {
    return Rect{int(std::floor(r.left * S)), int(std::floor(r.top * S)), int(std::ceil(r.right * S)),
                int(std::ceil(r.bottom * S))};
}

bool spriteIs(const Sprite* s, const char* name) { return s && s->loaded() && s->name() == name; }

}  // namespace

struct HdRenderer::SegmentCache : SegmentSpriteCache {};

HdRenderer::HdRenderer(TextRenderer& text) : text_(text), segments_(std::make_unique<SegmentCache>()) {}
HdRenderer::~HdRenderer() = default;

uint32_t HdRenderer::vfdSegments(int frame) {
    const SegmentFont& f = vfdFont(assets::charGif());
    return frame >= 0 && frame < int(f.lit.size()) ? f.lit[size_t(frame)] : 0;
}

float HdRenderer::vfdSegmentLevel(int segment) {
    const SegmentFont& f = vfdFont(assets::charGif());
    return segment >= 0 && segment < int(f.segs.size()) ? f.segs[size_t(segment)].level : 0.f;
}

uint32_t HdRenderer::ledSegments(int frame) {
    const SegmentFont& f = ledDigitFont(assets::numCharGif());
    return frame >= 0 && frame < int(f.lit.size()) ? f.lit[size_t(frame)] : 0;
}

double HdRenderer::knobAngle(int frame) {
    const KnobModel& m = knobModel(assets::knobGif());
    return frame >= 0 && frame < int(m.angle.size()) ? m.angle[size_t(frame)] * 180.0 / kPi : 0.0;
}

std::vector<Rect> HdRenderer::changedTiles(const Bitmap& before, const Bitmap& after) {
    const int w = after.width(), h = after.height();
    if (before.width() != w || before.height() != h) return {Rect{0, 0, w, h}};
    const int cols = (w + kTile - 1) / kTile, rows = (h + kTile - 1) / kTile;
    std::vector<char> hit(size_t(cols) * rows, 0);
    for (int y = 0; y < h; y++) {
        const Color *a = before.row(y), *b = after.row(y);
        char* line = hit.data() + size_t(y / kTile) * cols;
        for (int x = 0; x < w; x++)
            if (a[x] != b[x]) {
                const int tx = x / kTile;
                line[tx] = 1;
                x = (tx + 1) * kTile - 1;  // the rest of this tile cannot say more
            }
    }
    // runs of tiles across, each merged into the run above it when it covers the same columns
    std::vector<Rect> out;
    std::vector<size_t> prev, cur;  // where the previous / this tile row's runs sit in `out`
    for (int ty = 0; ty < rows; ty++) {
        cur.clear();
        const char* line = hit.data() + size_t(ty) * cols;
        for (int tx = 0; tx < cols;) {
            if (!line[tx]) {
                tx++;
                continue;
            }
            int tx1 = tx;
            while (tx1 < cols && line[tx1]) tx1++;
            const int left = tx * kTile, right = std::min(tx1 * kTile, w);
            const int top = ty * kTile, bottom = std::min((ty + 1) * kTile, h);
            size_t at = out.size();
            for (size_t i : prev)
                if (out[i].left == left && out[i].right == right && out[i].bottom == top) {
                    out[i].bottom = bottom;
                    at = i;
                    break;
                }
            if (at == out.size()) out.push_back(Rect{left, top, right, bottom});
            cur.push_back(at);
            tx = tx1;
        }
        prev.swap(cur);
    }
    // shrink every run to the pixels that really differ: the grid is only there to keep
    // things far apart in separate rectangles, it should not round a small change up to a tile
    for (Rect& r : out) {
        Rect t{r.right, r.bottom, r.left, r.top};
        for (int y = r.top; y < r.bottom; y++) {
            const Color *a = before.row(y), *b = after.row(y);
            int x0 = r.left, x1 = r.right;
            while (x0 < x1 && a[x0] == b[x0]) x0++;
            if (x0 == x1) continue;
            while (a[x1 - 1] == b[x1 - 1]) x1--;
            t = Rect{std::min(t.left, x0), std::min(t.top, y), std::max(t.right, x1), y + 1};
        }
        if (!t.empty()) r = t;
    }
    return out;
}

void HdRenderer::capture(const EditorView& v) {
    EditorView& view = const_cast<EditorView&>(v);  // (its accessors are not const; nothing is changed)
    items_.clear();
    auto add = [this](const Rect& r, std::function<void(Hd&, float)> draw, int group = -1, Rect reach = {}) {
        items_.push_back({r,
                          [draw](Bitmap& out, const Rect& clip, float S) {
                              Hd hd{out, clip};
                              draw(hd, S);
                          },
                          group, reach});
    };
    // Everything a control shows is copied here: the drawing runs later, without the editor.
    for (int i = 0; i < 10; i++) {
        const Knob& k = view.knob(i);
        if (!k.visible() || !spriteIs(k.aniGif(), "KnobGif")) continue;
        const KnobModel* m = &knobModel(*k.aniGif());
        const Rect r = absRect(k, k.frameX(), k.frameY(), m->w, m->h);
        const int frame = k.frameIndex();
        const float opacity = k.active() ? 1.f : 1.f - Knob::kFadeAmount;
        add(r, [=](Hd& hd, float S) { drawKnob(hd, *m, frame, r.left * S, r.top * S, S, opacity); });
    }
    for (const AniDisplay* led : {&view.ledSync(), &view.ledAm(), &view.ledMono()}) {
        if (!led->visible() || !spriteIs(led->aniGif(), "LedGIF")) continue;
        const Rect r = absRect(*led, 0, 0, 14, 14);
        const bool on = led->frameIndex() == 1;
        add(r, [=](Hd& hd, float S) { drawLed(hd, on, r.left * S, r.top * S, S); });
    }
    for (const GraphButton* b : view.buttons()) {
        const Sprite* g = b->aniGif();
        if (!b->visible() || !(spriteIs(g, "ButtGIF") || spriteIs(g, "smallButtGIF") || spriteIs(g, "upDownGif") ||
                               spriteIs(g, "scrButtGif")))
            continue;
        const ImageView f = g->frame(b->frameIndex());
        if (!f) continue;
        const int off = b->pressed() > 0 ? b->pressDisplacement() : 0;
        const Rect r = absRect(*b, b->imageX() + off, b->imageY() + off, f.width, f.height);
        const Color frame = b->frameWidth() > 0 && b->hover() ? b->frameColor() : kNoFrame;
        if (g->name() == "scrButtGif")
            add(r, [=](Hd& hd, float S) { drawScrollArrow(hd, f, r.left * S, r.top * S, S, frame); });
        else {
            const Rect withShadow{r.left - kButtonShadowPad, r.top - kButtonShadowPad,
                                  r.right + kButtonShadowPad, r.bottom + kButtonShadowPad};
            add(withShadow, [=](Hd& hd, float S) { drawButton(hd, f, r.left * S, r.top * S, S, frame); });
        }
    }
    // The displays, one item per character: its tile, the display shared out between the
    // characters (the gaps split down the middle, the outer tiles reaching kGlowReach past the
    // cells for the glow). A tile draws all of the display inside it: the background, then
    // every glyph whose glow reaches it, in order. Tiles must not overlap, as a glow blended
    // twice is brighter; the glow of a changed character reaches into its neighbours' tiles,
    // which are redrawn with it (`reach`).
    struct CellDraw {
        Rect r;
        int frame;
    };
    auto grown = [](const Rect& r) {
        return Rect{r.left - kGlowReach, r.top - kGlowReach, r.right + kGlowReach, r.bottom + kGlowReach};
    };
    SegmentSpriteCache* sprites = segments_.get();
    int group = 0;
    for (const LcdDisplay* lcd : {&view.lcd(), &view.numLcd()}) {
        const Sprite* g = lcd->aniGif();
        if (!lcd->visible() || !(spriteIs(g, "charGIF") || spriteIs(g, "numCharGIF"))) continue;
        const SegmentFont* font = g->name() == "charGIF" ? &vfdFont(*g) : &ledDigitFont(*g);
        const int cols = lcd->cols(), rows = lcd->rows();
        if (cols <= 0 || rows <= 0) continue;
        auto cells = std::make_shared<std::vector<CellDraw>>();
        for (int row = 0; row < rows; row++)
            for (int col = 0; col < cols; col++) {
                const LcdDisplay::Cell& c = lcd->cell(col, row);
                const int attr = c.attr >= lcd->numAttr() ? 0 : c.attr;
                const int frame = attr + lcd->charMap()[c.ch] * lcd->numAttr();
                cells->push_back(
                    {absRect(*lcd, lcd->charX(col), lcd->charY(row), lcd->charWidth(), lcd->charHeight()), frame});
            }
        auto cell = [&](int col, int row) { return (*cells)[size_t(row * cols + col)].r; };
        const Rect grid{cell(0, 0).left, cell(0, 0).top, cell(cols - 1, rows - 1).right, cell(cols - 1, rows - 1).bottom};
        auto edgeX = [&](int col) {  // the left edge of a column's tiles
            return col == 0 ? grid.left - kGlowReach
                 : col == cols ? grid.right + kGlowReach
                               : (cell(col - 1, 0).right + cell(col, 0).left) / 2;
        };
        auto edgeY = [&](int row) {
            return row == 0 ? grid.top - kGlowReach
                 : row == rows ? grid.bottom + kGlowReach
                               : (cell(0, row - 1).bottom + cell(0, row).top) / 2;
        };
        for (int row = 0; row < rows; row++)
            for (int col = 0; col < cols; col++)
                add(Rect{edgeX(col), edgeY(row), edgeX(col + 1), edgeY(row + 1)},
                    [=](Hd& hd, float S) {
                        hd.fill(toWindow(grid, S), font->background);
                        for (const CellDraw& c : *cells)
                            if (!toWindow(grown(c.r), S).intersect(hd.clip).empty())
                                drawGlyph(hd, *sprites, *font, c.frame, c.r.left * S, c.r.top * S, S);
                    },
                    group, grown(cell(col, row)));
        group++;
    }
    // texts: the status bar and voices panels with their labels, the program name (the font
    // at the window's size; the panel is the clip, as the text is not exactly S times wider)
    auto scaled = [](const Font& font, float S) {
        Font f = font;
        f.height = int(std::lround(font.height * S));
        return f;
    };
    struct Text {
        Rect r;
        std::string caption;
        Font font;
        Color color;
        bool fill;
        Label::Alignment alignment;
    };
    for (const Panel* p : {&view.panel1(), &view.statusPanel2()}) {
        if (!p->visible()) continue;
        const Rect r = absRect(*p, 0, 0, p->width(), p->height());
        std::vector<Text> labels;
        for (const Label* l : {&view.statusLabel1(), &view.statusLabel2()})
            if (l->parent == p && l->visible())
                labels.push_back({absRect(*l, 0, 0, l->width(), l->height()), l->caption(), l->font, l->color,
                                  !l->transparent, l->alignment});
        const Color color = p->color;
        add(r, [=](Hd& hd, float S) {
                              hd.fill(toWindow(r, S), color);
                              const Rect clip = toWindow(r, S).intersect(hd.clip);
                              for (const Text& l : labels) {
                                  if (l.fill) hd.fill(toWindow(l.r, S), l.color);
                                  const Font f = scaled(l.font, S);
                                  int x = int(std::lround(l.r.left * S));
                                  if (l.alignment == Label::RightJustify)
                                      x = int(std::lround(l.r.right * S)) - text_.textWidth(f, l.caption);
                                  else if (l.alignment == Label::Center)
                                      x = int(std::lround((l.r.left + l.r.right) * S / 2)) -
                                          text_.textWidth(f, l.caption) / 2;
                                  text_.drawText(hd.b, x, int(std::lround(l.r.top * S)), clip, f, l.caption);
                              }
                          });
    }
    // (port) The MTS-ESP scale name. Unlike the two status labels above it has no panel
    // behind it: filling a rectangle there would replace the grain of the panel artwork.
    {
        const Label& ml = view.mtsLabel();
        if (ml.visible() && !ml.caption().empty()) {
            const Rect r = absRect(ml, 0, 0, ml.width(), ml.height());
            const std::string caption = ml.caption();
            const Font font = ml.font;
            add(r, [=](Hd& hd, float S) {
                                  const Font f = scaled(font, S);
                                  text_.drawText(hd.b, int(std::lround(r.left * S)),
                                                 int(std::lround(r.top * S)),
                                                 toWindow(r, S).intersect(hd.clip), f, caption);
                              });
        }
    }
    // (port, issue #45) The keyboard focus rectangle, around the knob or the soft button of
    // the focused slot. Exactly one *window* pixel wide at every zoom, not one form pixel
    // scaled up: it marks where the keys will land rather than belonging to the artwork, and a
    // hairline reads as a marker at every size where a scaled line would thicken into a border.
    // The geometry is EditorView's, so this cannot drift from the classic frame - which matters
    // doubly here, because the HD repaint is driven by diffing that frame.
    {
        const Rect r = view.focusRect();
        if (!r.empty()) {
            add(r, [=](Hd& hd, float S) {
                // Rounded to whole window pixels, not toWindow's floor/ceil: that grows a
                // rectangle outwards by up to a pixel a side to cover what it maps to, which
                // is right for artwork and wrong for a marker, whose edges should land where
                // the widget's edges land.
                const Rect w{int(std::lround(r.left * S)), int(std::lround(r.top * S)),
                             int(std::lround(r.right * S)), int(std::lround(r.bottom * S))};
                hd.fill(Rect{w.left, w.top, w.right, w.top + 1}, EditorView::kFocusColor);
                hd.fill(Rect{w.left, w.bottom - 1, w.right, w.bottom}, EditorView::kFocusColor);
                hd.fill(Rect{w.left, w.top + 1, w.left + 1, w.bottom - 1}, EditorView::kFocusColor);
                hd.fill(Rect{w.right - 1, w.top + 1, w.right, w.bottom - 1}, EditorView::kFocusColor);
            });
        }
    }
    const NameEdit& e = view.progNameEdit();
    if (e.visible()) {
        const Rect r = absRect(e, 0, 0, e.width(), e.height());
        const std::string text = e.text;
        const Font font = e.font;
        const Color color = e.color;
        add(r, [=](Hd& hd, float S) {
                              hd.fill(toWindow(r, S), color);
                              text_.drawText(hd.b, int(std::lround((r.left + 1) * S)), int(std::lround(r.top * S)),
                                             toWindow(r, S).intersect(hd.clip), scaled(font, S), text);
                          });
    }
}

std::vector<Rect> HdRenderer::render(double scale, Bitmap& out, const std::vector<Rect>& dirty) const {
    const float S = float(scale);
    const int W = int(std::lround(EditorView::kWidth * scale)), H = int(std::lround(EditorView::kHeight * scale));
    if (out.width() != W || out.height() != H) out.resize(W, H, 0);
    const Rect full{0, 0, W, H};
    // What to redraw: the dirty rectangles and, whole, every redrawn control that overlaps
    // what is redrawn (repeated, as a control's rectangle may overlap a neighbour's by a pixel).
    std::vector<Rect> blits;
    for (const Rect& d : dirty) {
        const Rect w = toWindow(d, S).intersect(full);
        if (!w.empty()) blits.push_back(w);
    }
    if (blits.empty()) return {};
    const size_t changed = blits.size();
    std::vector<int> blitGroup(changed, -1);  // the group of the tile a blit was added for, or -1
    // A control's rectangle only joins the list when it reaches past what is already there:
    // inside it, the blit it sits in already finds whatever the control overlaps.
    auto covered = [&blits](const Rect& r) {
        for (const Rect& b : blits)
            if (r.left >= b.left && r.top >= b.top && r.right <= b.right && r.bottom <= b.bottom) return true;
        return false;
    };
    // A tile's edges are rounded, not grown, so that the tiles of a display meet without overlapping.
    auto window = [S, &full](const Item& it) {
        const Rect& r = it.r;
        return (it.group < 0 ? toWindow(r, S)
                             : Rect{int(std::lround(r.left * S)), int(std::lround(r.top * S)),
                                    int(std::lround(r.right * S)), int(std::lround(r.bottom * S))})
            .intersect(full);
    };
    std::vector<bool> todo(items_.size(), false);
    for (bool grew = true; grew;) {
        grew = false;
        for (size_t i = 0; i < items_.size(); i++) {
            if (todo[i]) continue;
            const Item& it = items_[i];
            const Rect w = window(it);
            size_t b = 0;
            while (b < blits.size() && (w.intersect(blits[b]).empty() || (it.group >= 0 && blitGroup[b] == it.group)))
                b++;
            if (b == blits.size()) continue;
            todo[i] = grew = true;
            if (!covered(w)) blits.push_back(w), blitGroup.push_back(it.group);
            // a changed character: its glow reaches into the neighbouring tiles, which redraw too
            if (it.group >= 0 && b < changed) {
                const Rect reach = toWindow(it.reach, S).intersect(full);
                if (!covered(reach)) blits.push_back(reach), blitGroup.push_back(-1);
            }
        }
    }
    if (panelScale_ != scale) {
        panel_.resize(W, H, 0);
        Hd hd{panel_, full};
        drawPanel(hd, S, text_);
        panelScale_ = scale;
    }
    for (const Rect& b : blits)
        out.blit(b.left, b.top, ImageView{panel_.row(b.top) + b.left, b.width(), b.height(), panel_.width()});
    for (size_t i = 0; i < items_.size(); i++)
        if (todo[i]) {
            items_[i].draw(out, window(items_[i]), S);
        }
    return blits;
}

}  // namespace sq8l::gui
