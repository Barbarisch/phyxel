// One-sided interior surfaces (feedback 2026-12-16): a material variant "<base>#show=+x" draws its voxels' faces only
// toward +x; "#hide=all" is an invisible collision shell; "#nocollide" is render-only.
#include "core/MaterialRegistry.h"
#include "core/MaterialVariant.h"
#include "core/voxfound/Collides.h"
#include "core/voxfound/MaterialFaceFlags.h"

#include <gtest/gtest.h>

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
