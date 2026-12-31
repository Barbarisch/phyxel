// Image-atlas fonts (PNG + .txi glyph table), feedback 2026-12-30 EndarSpire2: recovered fonts are RGBA atlases whose
// glyph table (numchars / fontheight / upperleftcoords / lowerrightcoords) is a .txi sidecar.
#include <gtest/gtest.h>

#include "ui/BitmapFont.h"

using namespace Phyxel;

namespace {
// Two glyphs in a 4x1 grid of a 64x16 atlas, KOTOR-style bottom-origin v (upper-left v = 1, lower-right v = 0).
const char* kTxi =
    "mipmap 0\n"
    "numchars 2\n"
    "fontheight 0.160000\n"
    "baselineheight 0.160000\n"
    "texturewidth 2.560000\n"
    "upperleftcoords 2\n"
    "0.000000 1.000000 0\n"
    "0.250000 1.000000 0\n"
    "lowerrightcoords 2\n"
    "0.250000 0.000000 0\n"
    "0.375000 0.000000 0\n";
}  // namespace

TEST(BitmapFontTxi, ParsesTheTableAndFlipsBottomOriginCoordinates) {
    UI::BitmapFont::TxiTable t;
    std::string err;
    ASSERT_TRUE(UI::BitmapFont::parseTxi(kTxi, t, &err)) << err;
    EXPECT_EQ(t.numchars, 2);
    EXPECT_FLOAT_EQ(t.fontheight, 0.16f);
    EXPECT_FLOAT_EQ(t.texturewidth, 2.56f);
    ASSERT_EQ(t.upperLeft.size(), 2u);
    ASSERT_EQ(t.lowerRight.size(), 2u);
    EXPECT_FLOAT_EQ(t.lowerRight[1].x, 0.375f);

    UI::BitmapFont font;
    font.buildImageAtlasMetrics(t, 64, 16);
    // Glyph 0 is 16 px wide and 16 px tall in the atlas; line height normalizes to GLYPH_H (16) at scale 1,
    // so its advance is 16 px; glyph 1 is 8 px wide.
    EXPECT_FLOAT_EQ(font.lineHeight(1.0f), 16.0f);
    EXPECT_FLOAT_EQ(font.measureText(std::string(1, '\0') + std::string(1, '\1'), 1.0f), 0.0f + 0.0f + 16.0f + 8.0f)
        << "codes 0 and 1 measure 16 + 8 px";
    EXPECT_TRUE(font.hasGlyph(1u));
}

TEST(BitmapFontTxi, RefusesAMismatchedTable) {
    UI::BitmapFont::TxiTable t;
    std::string err;
    EXPECT_FALSE(UI::BitmapFont::parseTxi("upperleftcoords 3\n0 1 0\n0.1 1 0\n", t, &err));
    EXPECT_NE(err.find("upperleftcoords"), std::string::npos) << err;
}
