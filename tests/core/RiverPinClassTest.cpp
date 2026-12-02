#include <gtest/gtest.h>

// PORT-TODO(voxfound): the whole file tested Core::WaterManager (the old CA water runtime), deleted on main (W4.3b;
// the water runtime is core/water/WaterCore*). The include, the rig and the test body are kept below, uncompiled.
#if 0   // PORT-TODO(voxfound): WaterManager.h was deleted on main
#include "core/WaterManager.h"
#endif

#include <functional>
#include <memory>

#include <glm/glm.hpp>

#if 0   // PORT-TODO(voxfound)
using Phyxel::Core::WaterManager;
#endif

// ============================================================================
// M2b-2 (docs/WorldForgeV2Plan.md, M2 engineering design): the water runtime's river-vs-creek
// split is the generator's CLASS, not the Strahler order. Under the grounded width/depth law an
// order-3 stream can be 0.3 u deep: with the historical "order >= 3 → full pins only where the
// carve >= 0.5" rule it got a channel tag and NO water (a dry tagged bed). With the class bound
// (carved = false for such a stream) it gets the creek ribbon.
//
// Rig: a null ChunkManager (no terrain sync), a solid floor at y = 0 so the bed is y = 1, one
// channel line along z = 16 reporting carve depth 0.3 and order 3. The only variable is the class
// query. Red on the committed code: the class query is stored and ignored, so the creek case
// yields no water.
// ============================================================================
#if 0   // PORT-TODO(voxfound): the rig (a WaterManager with a river / order / class query)
namespace {

float ribbonMassWith(bool bindClass, bool carved) {
    auto wm = std::make_unique<WaterManager>(nullptr, glm::ivec3(0, 0, 0), glm::ivec3(32, 8, 32));
    for (int x = 0; x < 32; ++x)
        for (int z = 0; z < 32; ++z) wm->setSolidWorld(x, 0, z, true);
    wm->setRiverQuery([](float, float z) { return (z >= 16.0f && z < 17.0f) ? 0.3f : 0.0f; });
    wm->setRiverOrderQuery([](float, float) { return 3; });
    if (bindClass) wm->setRiverClassQuery([carved](float, float) { return carved; });
    for (int i = 0; i < 3; ++i) wm->update(0.1f);
    return wm->massAtWorld(glm::vec3(8.5f, 1.5f, 16.5f));
}

}  // namespace
#endif

// PORT-TODO(voxfound): DISABLED. It asserted that the water runtime's river-versus-creek split follows the generator's
// CLASS query (WaterManager::setRiverClassQuery), not the Strahler order: an order-3 stream with a 0.3 u carve gets no
// water under the legacy rule and as a carved river, and the creek ribbon (mass >= 0.15) as a creek. WaterManager and
// with it this branch's river-class query were deleted on main; pm_rehearsal_merge.txt records "my river-class query has
// no counterpart". It needs: the class brought to main's WaterCore (which reads rivers from the bake's reaches), then a
// test on WaterCore's own rig.
TEST(RiverPinClassTest, DISABLED_TheClassNotTheOrderDecidesTheCreekRibbon) {
#if 0   // PORT-TODO(voxfound): the original body
    // Control 1 (legacy, no class bound): order 3 with a 0.3 carve pins nothing — today's rule.
    EXPECT_FLOAT_EQ(ribbonMassWith(false, false), 0.0f) << "legacy order>=3 rule changed";
    // Control 2 (class = carved river): the full pin needs carve >= 0.5, so still nothing.
    EXPECT_FLOAT_EQ(ribbonMassWith(true, true), 0.0f) << "a carved river's shallow edge must stay unpinned";
    // The case: class = creek → the fractional ribbon (min(carve, MIN_HOLD) >= 0.15).
    EXPECT_GE(ribbonMassWith(true, false), 0.15f) << "an order-3 creek got no ribbon: the class is ignored";
#endif
    FAIL() << "PORT-TODO(voxfound): not ported - see the comment above this test";
}
