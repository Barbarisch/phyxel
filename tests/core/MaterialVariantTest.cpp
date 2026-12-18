// One-sided interior surfaces (feedback 2026-12-16): a material variant "<base>#show=+x" draws its voxels' faces only
// toward +x; "#hide=all" is an invisible collision shell; "#nocollide" is render-only.
#include "core/MaterialRegistry.h"
#include "core/MaterialVariant.h"
#include "core/voxfound/Collides.h"
#include "core/voxfound/MaterialFaceFlags.h"

#include <gtest/gtest.h>
#include <set>

using namespace Phyxel;

namespace {
Core::MaterialRegistry& registry() {
    auto& r = Core::MaterialRegistry::instance();
    if (!r.hasMaterial("Stone")) r.loadFromJson("resources/materials.json");
    return r;
}
}  // namespace

TEST(MaterialVariant, ParsesHideShowAndNoCollide) {
    const auto a = parseMaterialVariant("Stone#hide=-x");
    EXPECT_TRUE(a.error.empty()) << a.error;
    EXPECT_EQ(a.base, "Stone");
    EXPECT_EQ(a.hiddenFaces, 1u << 3);   // -X is face id 3
    const auto b = parseMaterialVariant("Stone#show=+x,+y#nocollide");
    EXPECT_TRUE(b.error.empty()) << b.error;
    EXPECT_EQ(b.hiddenFaces, uint8_t(0x3F & ~((1u << 2) | (1u << 4))));
    EXPECT_TRUE(b.noCollide);
    EXPECT_EQ(parseMaterialVariant("Glass#hide=all").hiddenFaces, 0x3F);
    const auto plain = parseMaterialVariant("Stone");
    EXPECT_FALSE(plain.isVariant);
    EXPECT_EQ(plain.hiddenFaces, 0);
}

TEST(MaterialVariant, MalformedVariantsSayWhy) {
    EXPECT_NE(parseMaterialVariant("Stone#hide=up").error.find("unknown face"), std::string::npos);
    EXPECT_NE(parseMaterialVariant("Stone#shiny").error.find("unknown or repeated modifier"), std::string::npos);
    EXPECT_FALSE(parseMaterialVariant("Stone#hide=-x#show=+x").error.empty()) << "hide and show are exclusive";
    EXPECT_FALSE(parseMaterialVariant("#hide=-x").error.empty());
}

TEST(MaterialVariant, TheRegistryResolvesAVariantToItsBase) {
    auto& r = registry();
    ASSERT_TRUE(r.hasMaterial("Stone"));
    const Core::MaterialDef* base = r.getMaterial("Stone");
    EXPECT_EQ(r.getMaterial("Stone#show=+x"), base);
    EXPECT_EQ(r.getMaterialID("Stone#show=+x"), base->materialID);
    for (int f = 0; f < 6; ++f) EXPECT_EQ(r.getTextureIndex("Stone#show=+x", f), r.getTextureIndex("Stone", f));
    EXPECT_TRUE(r.hasMaterial("Stone#nocollide"));
    EXPECT_EQ(r.getMaterial("Stone#hide=sideways"), nullptr) << "a malformed variant is not a material";
    EXPECT_EQ(r.getMaterial("NoSuchMaterial#hide=-x"), nullptr);
}

TEST(MaterialVariant, HiddenFacesCarryTheHiddenBitAndOnlyThose) {
    registry();
    for (int f = 0; f < 6; ++f) {
        const bool hidden = (voxFoundFaceFlags("Stone#show=+x", f) & kVoxFoundHiddenFaceBit) != 0;
        EXPECT_EQ(hidden, f != 2) << "face " << f;   // +X is face id 2
        EXPECT_EQ(voxFoundFaceFlags("Stone", f) & kVoxFoundHiddenFaceBit, 0u);
    }
    EXPECT_EQ(voxFoundFaceFlags("Stone#show=+x", 2), voxFoundMaterialFlags("Stone"));
}

TEST(MaterialVariant, NoCollideIsRenderOnlyAndHiddenFacesStillCollide) {
    registry();
    const auto t = Core::VoxFound::collidesTable({"", "Stone", "Stone#nocollide", "Stone#hide=all", "Stone#show=+x"});
    ASSERT_EQ(t.size(), 5u);
    EXPECT_EQ(t[1], 1);
    EXPECT_EQ(t[2], 0) << "#nocollide must let bodies through";
    EXPECT_EQ(t[3], 1) << "an invisible collision shell still collides";
    EXPECT_EQ(t[4], 1);
}

// Feedback 2026-12-17: an authored one-sided interior hit "palette full (256)". Variant names are normalized before
// they take a palette slot: one spelling per mask, and bits on faces that can never be seen dropped.
TEST(MaterialVariantNormalize, OneSpellingPerMask) {
    using Phyxel::normalizeMaterialVariant;
    EXPECT_EQ(normalizeMaterialVariant("Stone#show=+x"), "Stone#hide=+z,-z,-x,+y,-y");
    EXPECT_EQ(normalizeMaterialVariant("Stone#hide=-y,+y,-x,-z,+z"), "Stone#hide=+z,-z,-x,+y,-y");
    EXPECT_EQ(normalizeMaterialVariant("Stone#nocollide#hide=+x"), "Stone#hide=+x#nocollide");
    EXPECT_EQ(normalizeMaterialVariant("Stone"), "Stone");
    EXPECT_EQ(normalizeMaterialVariant("Stone#hide=up"), "Stone#hide=up");   // malformed: left for the lookup to report
}

TEST(MaterialVariantNormalize, CoveredFacesAreDroppedAndAFullyCoveredVariantIsThePlainMaterial) {
    using Phyxel::normalizeMaterialVariant;
    // A wall cell showing only +x, whose only exposed faces are +x and -x: it needs to hide just -x.
    const uint8_t plusMinusX = (1u << 2) | (1u << 3);
    EXPECT_EQ(normalizeMaterialVariant("Stone#show=+x", plusMinusX), "Stone#hide=-x");
    // A buried cell (nothing exposed) needs no variant at all.
    EXPECT_EQ(normalizeMaterialVariant("Stone#show=+y", 0), "Stone");
    EXPECT_EQ(normalizeMaterialVariant("Stone#show=+y#nocollide", 0), "Stone#nocollide");
    // An invisible collision shell stays invisible even where a break could expose it.
    EXPECT_EQ(normalizeMaterialVariant("Stone#hide=all", 0), "Stone#hide=all");
}

// Stress: a slab 64 x 4 x 64 cells authored the way an importer writes it -- EVERY cell "#show=+y" (the source's
// surface faces up). Raw, that is one name; the point is what the 4 buried layers become. Normalized, the buried cells
// are plain and only the top layer (and the slab's rim) keeps a mask: the distinct names stay small at any size.
TEST(MaterialVariantNormalize, ASlabOfShowUpCellsNeedsOnlyItsRimAndTopMasks) {
    using Phyxel::normalizeMaterialVariant;
    const int W = 64, H = 4, D = 64;
    std::set<std::string> names;
    size_t plain = 0;
    for (int x = 0; x < W; ++x)
        for (int y = 0; y < H; ++y)
            for (int z = 0; z < D; ++z) {
                uint8_t exposed = 0;
                if (z == D - 1) exposed |= 1u << 0;
                if (z == 0) exposed |= 1u << 1;
                if (x == W - 1) exposed |= 1u << 2;
                if (x == 0) exposed |= 1u << 3;
                if (y == H - 1) exposed |= 1u << 4;
                if (y == 0) exposed |= 1u << 5;
                const std::string n = normalizeMaterialVariant("Stone#show=+y", exposed);
                names.insert(n);
                if (n == "Stone") ++plain;
            }
    // top/bottom x (interior, edge, corner) combinations: at most 2 * 9 masks + the plain material.
    EXPECT_LE(names.size(), 19u);
    EXPECT_GE(plain, size_t((W - 2) * (H - 2) * (D - 2)));   // every buried cell
}
