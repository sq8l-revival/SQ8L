// Bitmap glyphs rendered from the hinted Liberation Sans 1.07.5 regular at 11 pixels.
// Each glyph is cropped to its ink and advanced by ink width + 1, so upright regular text
// at 100% has a uniform one-pixel gap between letters; the space keeps its normal advance.
// This is the upright regular face only; italic, bold and every enlarged size keep the
// stb_truetype outline path (see StbTextRenderer).
#pragma once

#include <cstdint>

namespace sq8l::gui::fonts {

struct PixelGlyph {
    int16_t advance = 0;
    int16_t xoff = 0, yoff = 0;  // from the pen position and baseline
    uint8_t w = 0, h = 0;
    uint32_t mask = 0;  // offset into PixelFont::masks (0/1 coverage)
};

struct PixelFont {
    int height = 11;  // matches Font::height == -height
    int first = 32, last = 126;
    const PixelGlyph* glyphs = nullptr;
    const uint8_t* masks = nullptr;
};

extern const PixelFont kLiberationSansRegular11;

}  // namespace sq8l::gui::fonts
