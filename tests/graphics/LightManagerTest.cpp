#include <gtest/gtest.h>
#include "graphics/LightManager.h"
#include <algorithm>
#include <cmath>
#include <vector>
#include <glm/glm.hpp>

using namespace Phyxel::Graphics;

// ============================================================================
// Point Light Tests
// ============================================================================

TEST(LightManagerTest, AddPointLight_ReturnsValidId) {
    LightManager mgr;
    int id = mgr.addPointLight(LightSource::Api, glm::vec3(10, 20, 30));
    EXPECT_GE(id, 0);
    EXPECT_EQ(mgr.getPointLightCount(), 1u);
}

TEST(LightManagerTest, AddPointLight_FromStruct) {
    LightManager mgr;
    PointLight pl;
    pl.position = glm::vec3(5, 10, 15);
    pl.color = glm::vec3(1, 0, 0);
    pl.intensity = 3.0f;
    pl.radius = 25.0f;
    int id = mgr.addPointLight(LightSource::Api, pl);
    EXPECT_GE(id, 0);

    const PointLight* retrieved = mgr.getPointLight(id);
    ASSERT_NE(retrieved, nullptr);
    EXPECT_FLOAT_EQ(retrieved->position.x, 5.0f);
    EXPECT_FLOAT_EQ(retrieved->intensity, 3.0f);
    EXPECT_FLOAT_EQ(retrieved->radius, 25.0f);
}

// ⚠️ BEHAVIOUR DELIBERATELY CHANGED (U3.1, docs/archive/UnifiedLightingPlan.md). This test previously
// asserted that addPointLight REFUSES past MAX_POINT_LIGHTS and returns -1. That was the bug, not
// the contract: storage was capped with no distance culling, no priority and no eviction, so the
// first 32 lights ever REGISTERED won permanently wherever they were in the world — a torch in the
// player's hand contributed nothing if 32 lights existed anywhere, and city fixtures logged
// "light capacity reached" and stayed dark forever.
// MAX_POINT_LIGHTS is now an UPLOAD budget; storage is unbounded.
TEST(LightManagerTest, AddPointLight_AcceptsBeyondTheUploadBudget) {
    LightManager mgr;
    for (uint32_t i = 0; i < MAX_POINT_LIGHTS * 3; i++) {
        EXPECT_GE(mgr.addPointLight(LightSource::Api, glm::vec3(static_cast<float>(i), 0, 0)), 0)
            << "light " << i << " was refused; the cap is an upload budget, not a storage limit";
    }
    EXPECT_EQ(mgr.getPointLightCount(), MAX_POINT_LIGHTS * 3);
    // ...but only the budget is ever uploaded.
    EXPECT_EQ(mgr.getGPUData().numPointLights, MAX_POINT_LIGHTS);
}

TEST(LightManagerTest, RemovePointLight) {
    LightManager mgr;
    int id = mgr.addPointLight(LightSource::Api, glm::vec3(1, 2, 3));
    EXPECT_EQ(mgr.getPointLightCount(), 1u);
    EXPECT_TRUE(mgr.removeLight(id));
    EXPECT_EQ(mgr.getPointLightCount(), 0u);
    EXPECT_EQ(mgr.getPointLight(id), nullptr);
}

TEST(LightManagerTest, RemoveNonexistent_ReturnsFalse) {
    LightManager mgr;
    EXPECT_FALSE(mgr.removeLight(999));
}

TEST(LightManagerTest, UpdatePointLight) {
    LightManager mgr;
    int id = mgr.addPointLight(LightSource::Api, glm::vec3(0, 0, 0), glm::vec3(1, 1, 1), 1.0f, 10.0f);

    PointLight updated;
    updated.position = glm::vec3(50, 60, 70);
    updated.color = glm::vec3(0, 1, 0);
    updated.intensity = 7.5f;
    updated.radius = 40.0f;
    EXPECT_TRUE(mgr.updatePointLight(id, updated));

    const PointLight* retrieved = mgr.getPointLight(id);
    ASSERT_NE(retrieved, nullptr);
    EXPECT_FLOAT_EQ(retrieved->position.x, 50.0f);
    EXPECT_FLOAT_EQ(retrieved->intensity, 7.5f);
}

// ============================================================================
// Spot Light Tests
// ============================================================================

TEST(LightManagerTest, AddSpotLight_ReturnsValidId) {
    LightManager mgr;
    int id = mgr.addSpotLight(LightSource::Api, glm::vec3(10, 20, 30), glm::vec3(0, -1, 0));
    EXPECT_GE(id, 0);
    EXPECT_EQ(mgr.getSpotLightCount(), 1u);
}

// Same deliberate change as the point-light case above.
TEST(LightManagerTest, AddSpotLight_AcceptsBeyondTheUploadBudget) {
    LightManager mgr;
    for (uint32_t i = 0; i < MAX_SPOT_LIGHTS * 3; i++) {
        EXPECT_GE(mgr.addSpotLight(LightSource::Api, glm::vec3(static_cast<float>(i), 0, 0), glm::vec3(0, -1, 0)), 0);
    }
    EXPECT_EQ(mgr.getSpotLightCount(), MAX_SPOT_LIGHTS * 3);
    EXPECT_EQ(mgr.getGPUData().numSpotLights, MAX_SPOT_LIGHTS);
}

// =============================================================================================
// U3.1 GATE — spatial selection. "The nearest light to the player is always among those
// uploaded", and "a 100-fixture city has no permanently-dark fixture."
// =============================================================================================

TEST(LightManagerTest, U31_TheNearestLightIsAlwaysUploadedNoMatterWhenItWasRegistered) {
    LightManager mgr;
    // Fill the budget with distant lights FIRST, so under the old first-come rule they would own
    // every slot forever.
    for (uint32_t i = 0; i < MAX_POINT_LIGHTS; i++) {
        mgr.addPointLight(LightSource::Api, glm::vec3(1000.0f + static_cast<float>(i), 0, 0), glm::vec3(1), 1.0f, 5.0f);
    }
    // Now the torch in the player's hand — registered LAST, and the whole point of the fix.
    const int torch = mgr.addPointLight(LightSource::Api, glm::vec3(0.5f, 0, 0), glm::vec3(1, 0.8f, 0.5f), 2.0f, 8.0f);
    ASSERT_GE(torch, 0);

    mgr.setViewerWorld(glm::vec3(0.0f));
    const auto& gpu = mgr.getGPUData();
    ASSERT_EQ(gpu.numPointLights, MAX_POINT_LIGHTS);

    bool torchUploaded = false;
    for (uint32_t i = 0; i < gpu.numPointLights; ++i) {
        // Positions are viewer-relative, and the viewer is at the origin here.
        if (glm::length(glm::vec3(gpu.pointLights[i].positionAndRadius) - glm::vec3(0.5f, 0, 0))
                < 1e-4f) {
            torchUploaded = true;
        }
    }
    EXPECT_TRUE(torchUploaded)
        << "the nearest light was not uploaded — first-come selection is still in force";
    EXPECT_EQ(mgr.droppedPointLights(), 1u) << "exactly one distant light should have lost its slot";
}

TEST(LightManagerTest, U31_TheUploadedSetFollowsTheViewer) {
    LightManager mgr;
    // Two clusters, far apart. Each is exactly the budget size, so only one can be uploaded.
    for (uint32_t i = 0; i < MAX_POINT_LIGHTS; i++)
        mgr.addPointLight(LightSource::Api, glm::vec3(-500.0f, 0, static_cast<float>(i)), glm::vec3(1), 1.0f, 4.0f);
    for (uint32_t i = 0; i < MAX_POINT_LIGHTS; i++)
        mgr.addPointLight(LightSource::Api, glm::vec3(500.0f, 0, static_cast<float>(i)), glm::vec3(1), 1.0f, 4.0f);

    auto meanX = [&mgr](const glm::vec3& viewer) {
        mgr.setViewerWorld(viewer);
        // Selection changes are deliberately faded in bounded batches; allow
        // the resident set to converge before checking its destination.
        for (int frame = 0; frame < 240; ++frame) (void)mgr.getGPUData();
        const auto& g = mgr.getGPUData();
        float sum = 0.0f;
        for (uint32_t i = 0; i < g.numPointLights; ++i)
            sum += g.pointLights[i].positionAndRadius.x + viewer.x;   // back to world space
        return sum / static_cast<float>(std::max(1u, g.numPointLights));
    };

    EXPECT_LT(meanX(glm::vec3(-500.0f, 0, 0)), -400.0f)
        << "standing in the west cluster, the east cluster was uploaded instead";
    EXPECT_GT(meanX(glm::vec3(500.0f, 0, 0)), 400.0f)
        << "the uploaded set did not follow the viewer across the world";
}

TEST(LightManagerTest, KESF08_HysteresisPreventsCapBoundaryChatter) {
    LightManager mgr;
    for (uint32_t i = 0; i < MAX_POINT_LIGHTS - 1; ++i)
        mgr.addPointLight(LightSource::Api,
                          glm::vec3(0.0f, 0.0f, static_cast<float>(i) * 0.01f),
                          glm::vec3(1.0f), 1.0f, 1.0f);
    mgr.addPointLight(LightSource::Api, glm::vec3(-10.0f, 0.0f, 0.0f),
                      glm::vec3(1.0f), 1.0f, 1.0f);
    mgr.addPointLight(LightSource::Api, glm::vec3(10.0f, 0.0f, 0.0f),
                      glm::vec3(1.0f), 1.0f, 1.0f);

    mgr.setViewerWorld(glm::vec3(0.0f));
    (void)mgr.getGPUData();
    mgr.setViewerWorld(glm::vec3(0.2f, 0.0f, 0.0f));
    const auto& gpu = mgr.getGPUData();

    bool keptWest = false;
    bool swappedEast = false;
    for (uint32_t i = 0; i < gpu.numPointLights; ++i) {
        const float worldX = gpu.pointLights[i].positionAndRadius.x + 0.2f;
        keptWest |= std::abs(worldX + 10.0f) < 1.0e-4f;
        swappedEast |= std::abs(worldX - 10.0f) < 1.0e-4f;
    }
    EXPECT_TRUE(keptWest) << "a 0.2-unit camera nudge replaced the cap-boundary light";
    EXPECT_FALSE(swappedEast) << "cap selection is still chattering at the distance boundary";
}

TEST(LightManagerTest, KESF08_LargeViewerMovesFadeABoundedNumberOfSlots) {
    LightManager mgr;
    for (uint32_t i = 0; i < MAX_POINT_LIGHTS; ++i)
        mgr.addPointLight(LightSource::Api, glm::vec3(-500.0f, 0.0f, static_cast<float>(i)),
                          glm::vec3(1.0f), 1.0f, 4.0f);
    for (uint32_t i = 0; i < MAX_POINT_LIGHTS; ++i)
        mgr.addPointLight(LightSource::Api, glm::vec3(500.0f, 0.0f, static_cast<float>(i)),
                          glm::vec3(1.0f), 1.0f, 4.0f);

    mgr.setViewerWorld(glm::vec3(-500.0f, 0.0f, 0.0f));
    (void)mgr.getGPUData();
    mgr.setViewerWorld(glm::vec3(500.0f, 0.0f, 0.0f));
    const auto& firstTransition = mgr.getGPUData();
    uint32_t fading = 0;
    uint32_t east = 0;
    for (uint32_t i = 0; i < firstTransition.numPointLights; ++i) {
        const float intensity = firstTransition.pointLights[i].colorAndIntensity.w;
        if (intensity > 0.0f && intensity < 1.0f) ++fading;
        const float worldX = firstTransition.pointLights[i].positionAndRadius.x + 500.0f;
        if (worldX > 400.0f) ++east;
    }
    EXPECT_GT(fading, 0u) << "the old set was cut immediately instead of faded";
    EXPECT_LE(fading, 4u) << "too many lights transitioned at once";
    EXPECT_LT(east, MAX_POINT_LIGHTS)
        << "the entire lighting set changed in one visible frame";

    for (int frame = 0; frame < 240; ++frame) (void)mgr.getGPUData();
    const auto& settled = mgr.getGPUData();
    east = 0;
    for (uint32_t i = 0; i < settled.numPointLights; ++i) {
        const float worldX = settled.pointLights[i].positionAndRadius.x + 500.0f;
        if (worldX > 400.0f) ++east;
        EXPECT_NEAR(settled.pointLights[i].colorAndIntensity.w, 1.0f, 1.0e-4f);
    }
    EXPECT_EQ(east, MAX_POINT_LIGHTS) << "the replacement set never converged";
}

TEST(LightManagerTest, U31_ABigDistantLightBeatsATinyNearerOneOnlyWhenItsRadiusReaches) {
    // Relevance is distance to the light's SPHERE, not to its centre — otherwise a hearth whose
    // glow fills a room loses its slot to a candle just outside the room.
    LightManager mgr;
    mgr.setViewerWorld(glm::vec3(0.0f));
    const int hearth = mgr.addPointLight(LightSource::Api, glm::vec3(20, 0, 0), glm::vec3(1), 3.0f, 30.0f); // reaches
    const int candle = mgr.addPointLight(LightSource::Api, glm::vec3(15, 0, 0), glm::vec3(1), 0.5f, 2.0f);  // does not
    ASSERT_GE(hearth, 0);
    ASSERT_GE(candle, 0);

    const auto lights = mgr.getPointLights();
    ASSERT_EQ(lights.size(), 2u);
    // Both fit in the budget, so this asserts the ORDERING the selector would use.
    const auto& gpu = mgr.getGPUData();
    ASSERT_EQ(gpu.numPointLights, 2u);
    EXPECT_NEAR(gpu.pointLights[0].positionAndRadius.x, 20.0f, 1e-4f)
        << "the hearth whose radius reaches the viewer should rank first";
}

TEST(LightManagerTest, U31_SelectionIsStableBetweenFramesAtEqualRelevance) {
    // Two lights at identical relevance must not swap places frame to frame — that would flicker.
    LightManager mgr;
    mgr.setViewerWorld(glm::vec3(0.0f));
    for (uint32_t i = 0; i < MAX_POINT_LIGHTS + 4; i++)
        mgr.addPointLight(LightSource::Api, glm::vec3(0, 0, 10.0f), glm::vec3(1), 1.0f, 5.0f);   // all identical

    std::vector<float> first;
    const auto& a = mgr.getGPUData();
    for (uint32_t i = 0; i < a.numPointLights; ++i) first.push_back(a.pointLights[i].colorAndIntensity.w);

    mgr.setViewerWorld(glm::vec3(0.0f, 0.0f, 0.0f));   // force a repack with no actual change
    mgr.setViewerWorld(glm::vec3(0.0f, 0.0f, 1e-6f));
    mgr.setViewerWorld(glm::vec3(0.0f));
    const auto& b = mgr.getGPUData();
    ASSERT_EQ(a.numPointLights, b.numPointLights);
    for (uint32_t i = 0; i < b.numPointLights; ++i)
        EXPECT_FLOAT_EQ(first[i], b.pointLights[i].colorAndIntensity.w);
}

TEST(LightManagerTest, L1_CapTieBreakIsByPositionNotRegistrationOrder) {
    // docs/PerfProgram2026-09.md L1: at the upload cap, lights of EQUAL relevance must be chosen by
    // world position, not by id. Emissive lights are registered by walking the chunk list, so an id
    // tie-break let chunk iteration order decide which lights were dropped. Here 36 lights all have
    // relevance exactly 5 (distance 10+i, radius 5+i, exact in float). Registered in opposite orders,
    // both managers must upload the SAME 32. With the id tie-break, order A kept i=0..31 and the
    // reversed order kept i=4..35.
    const uint32_t n = MAX_POINT_LIGHTS + 4;
    auto uploadedXs = [&](bool reversed) {
        LightManager mgr;
        mgr.setViewerWorld(glm::vec3(0.0f));
        for (uint32_t k = 0; k < n; ++k) {
            const uint32_t i = reversed ? (n - 1 - k) : k;
            mgr.addPointLight(LightSource::Api, glm::vec3(10.0f + float(i), 0, 0), glm::vec3(1), 1.0f, 5.0f + float(i));
        }
        const auto& g = mgr.getGPUData();
        std::vector<float> xs;
        for (uint32_t j = 0; j < g.numPointLights; ++j) xs.push_back(g.pointLights[j].positionAndRadius.x);
        std::sort(xs.begin(), xs.end());
        return xs;
    };
    const auto a = uploadedXs(false), b = uploadedXs(true);
    ASSERT_EQ(a.size(), MAX_POINT_LIGHTS);
    EXPECT_EQ(a, b) << "registration order changed which lights made the cap";
    EXPECT_FLOAT_EQ(a.front(), 10.0f);   // position order keeps the lowest x
}

TEST(LightManagerTest, UpdateSpotLight) {
    LightManager mgr;
    int id = mgr.addSpotLight(LightSource::Api, glm::vec3(0, 0, 0), glm::vec3(0, -1, 0));

    SpotLight updated;
    updated.position = glm::vec3(100, 50, 0);
    updated.direction = glm::normalize(glm::vec3(1, -1, 0));
    updated.color = glm::vec3(1, 0.5f, 0);
    updated.intensity = 10.0f;
    updated.radius = 80.0f;
    updated.innerCone = 0.95f;
    updated.outerCone = 0.85f;
    EXPECT_TRUE(mgr.updateSpotLight(id, updated));

    const SpotLight* retrieved = mgr.getSpotLight(id);
    ASSERT_NE(retrieved, nullptr);
    EXPECT_FLOAT_EQ(retrieved->position.x, 100.0f);
    EXPECT_FLOAT_EQ(retrieved->intensity, 10.0f);
}

// ============================================================================
// Enable / Disable
// ============================================================================

TEST(LightManagerTest, SetLightEnabled_PointLight) {
    LightManager mgr;
    int id = mgr.addPointLight(LightSource::Api, glm::vec3(0, 0, 0));
    EXPECT_TRUE(mgr.setLightEnabled(id, false));

    const auto& gpu = mgr.getGPUData();
    EXPECT_EQ(gpu.numPointLights, 0u);

    EXPECT_TRUE(mgr.setLightEnabled(id, true));
    const auto& gpu2 = mgr.getGPUData();
    EXPECT_EQ(gpu2.numPointLights, 1u);
}

// ============================================================================
// GPU Data
// ============================================================================

TEST(LightManagerTest, GetGPUData_Empty) {
    LightManager mgr;
    const auto& gpu = mgr.getGPUData();
    EXPECT_EQ(gpu.numPointLights, 0u);
    EXPECT_EQ(gpu.numSpotLights, 0u);
}

TEST(LightManagerTest, GetGPUData_PacksPointLights) {
    LightManager mgr;
    mgr.addPointLight(LightSource::Api, glm::vec3(1, 2, 3), glm::vec3(1, 0, 0), 5.0f, 20.0f);
    mgr.addPointLight(LightSource::Api, glm::vec3(4, 5, 6), glm::vec3(0, 1, 0), 3.0f, 15.0f);

    const auto& gpu = mgr.getGPUData();
    EXPECT_EQ(gpu.numPointLights, 2u);
    EXPECT_FLOAT_EQ(gpu.pointLights[0].positionAndRadius.x, 1.0f);
    EXPECT_FLOAT_EQ(gpu.pointLights[0].positionAndRadius.w, 20.0f);
    EXPECT_FLOAT_EQ(gpu.pointLights[0].colorAndIntensity.w, 5.0f);
    EXPECT_FLOAT_EQ(gpu.pointLights[1].positionAndRadius.x, 4.0f);
}

TEST(LightManagerTest, GetGPUData_PacksSpotLights) {
    LightManager mgr;
    mgr.addSpotLight(LightSource::Api, glm::vec3(10, 20, 30), glm::vec3(0, -1, 0),
                     glm::vec3(1, 1, 1), 8.0f, 50.0f, 0.9f, 0.8f);

    const auto& gpu = mgr.getGPUData();
    EXPECT_EQ(gpu.numSpotLights, 1u);
    EXPECT_FLOAT_EQ(gpu.spotLights[0].positionAndRadius.x, 10.0f);
    EXPECT_FLOAT_EQ(gpu.spotLights[0].positionAndRadius.w, 50.0f);
    EXPECT_FLOAT_EQ(gpu.spotLights[0].directionAndInnerCone.w, 0.9f);
    EXPECT_FLOAT_EQ(gpu.spotLights[0].outerConeAndPadding.x, 0.8f);
    EXPECT_FLOAT_EQ(gpu.spotLights[0].colorAndIntensity.w, 8.0f);
}

TEST(LightManagerTest, GetGPUData_SkipsDisabledLights) {
    LightManager mgr;
    int id1 = mgr.addPointLight(LightSource::Api, glm::vec3(1, 0, 0));
    int id2 = mgr.addPointLight(LightSource::Api, glm::vec3(2, 0, 0));
    mgr.setLightEnabled(id1, false);

    const auto& gpu = mgr.getGPUData();
    EXPECT_EQ(gpu.numPointLights, 1u);
    EXPECT_FLOAT_EQ(gpu.pointLights[0].positionAndRadius.x, 2.0f);
    (void)id2; // suppress unused
}

// ============================================================================
// Clear
// ============================================================================

TEST(LightManagerTest, Clear_RemovesAllLights) {
    LightManager mgr;
    mgr.addPointLight(LightSource::Api, glm::vec3(0, 0, 0));
    mgr.addPointLight(LightSource::Api, glm::vec3(1, 0, 0));
    mgr.addSpotLight(LightSource::Api, glm::vec3(2, 0, 0), glm::vec3(0, -1, 0));
    EXPECT_EQ(mgr.getTotalLightCount(), 3u);

    mgr.clear();
    EXPECT_EQ(mgr.getTotalLightCount(), 0u);
    EXPECT_EQ(mgr.getPointLightCount(), 0u);
    EXPECT_EQ(mgr.getSpotLightCount(), 0u);
}

// ============================================================================
// getPointLights / getSpotLights
// ============================================================================

TEST(LightManagerTest, GetPointLights_ReturnsWithIds) {
    LightManager mgr;
    int id1 = mgr.addPointLight(LightSource::Api, glm::vec3(1, 0, 0));
    int id2 = mgr.addPointLight(LightSource::Api, glm::vec3(2, 0, 0));

    auto lights = mgr.getPointLights();
    ASSERT_EQ(lights.size(), 2u);
    EXPECT_EQ(lights[0].id, id1);
    EXPECT_EQ(lights[1].id, id2);
    EXPECT_FLOAT_EQ(lights[0].position.x, 1.0f);
    EXPECT_FLOAT_EQ(lights[1].position.x, 2.0f);
}

TEST(LightManagerTest, GetSpotLights_ReturnsWithIds) {
    LightManager mgr;
    int id = mgr.addSpotLight(LightSource::Api, glm::vec3(5, 10, 15), glm::vec3(0, -1, 0));

    auto lights = mgr.getSpotLights();
    ASSERT_EQ(lights.size(), 1u);
    EXPECT_EQ(lights[0].id, id);
    EXPECT_FLOAT_EQ(lights[0].position.x, 5.0f);
}

// ============================================================================
// Unique IDs across types
// ============================================================================

TEST(LightManagerTest, IdsAreUniqueAcrossTypes) {
    LightManager mgr;
    int pid = mgr.addPointLight(LightSource::Api, glm::vec3(0, 0, 0));
    int sid = mgr.addSpotLight(LightSource::Api, glm::vec3(0, 0, 0), glm::vec3(0, -1, 0));
    EXPECT_NE(pid, sid);
}

// game.json render.maxPointLights (feedback 2026-12-28, EndarSpire2: 755 registered lights, the 32-light loop cost
// ~15 FPS). The budget caps what is uploaded; every light stays registered and is still RANKED, so the uploaded set
// follows the viewer.
TEST(LightManagerTest, PointBudgetCapsTheUploadAndStillFollowsTheViewer) {
    LightManager mgr;
    mgr.setExtraBudget(16);   // tile extras on: a lowered budget must cap them too
    std::vector<int> ids;
    for (int i = 0; i < 100; ++i)
        ids.push_back(mgr.addPointLight(LightSource::Api, glm::vec3(static_cast<float>(i) * 10.0f, 0, 0)));
    mgr.setViewerWorld(glm::vec3(0.0f));
    EXPECT_EQ(mgr.getGPUData().numPointLights, MAX_POINT_LIGHTS);
    EXPECT_GT(mgr.getGPUData().numExtraPointLights, 0u);

    mgr.setPointBudget(8);
    EXPECT_EQ(mgr.pointBudget(), 8);
    const auto& near0 = mgr.getGPUData();
    EXPECT_EQ(near0.numPointLights, 8u);
    EXPECT_EQ(near0.numExtraPointLights, 0u);
    EXPECT_EQ(mgr.getPointLightCount(), 100u);           // nothing deleted
    EXPECT_EQ(mgr.droppedPointLights(), 92u);
    EXPECT_TRUE(mgr.pointUploaded(ids[0]));
    EXPECT_FALSE(mgr.pointUploaded(ids[50]));

    // Walk to the far end: the 8 slots move with the viewer (after the fade envelope settles).
    mgr.setViewerWorld(glm::vec3(990.0f, 0, 0));
    for (int f = 0; f < 600; ++f) mgr.getGPUData();
    EXPECT_EQ(mgr.getGPUData().numPointLights, 8u);
    EXPECT_TRUE(mgr.pointUploaded(ids[99]));
    EXPECT_FALSE(mgr.pointUploaded(ids[0]));

    mgr.setPointBudget(0);
    EXPECT_EQ(mgr.getGPUData().numPointLights, 0u);
    mgr.setPointBudget(1000);                            // clamped
    EXPECT_EQ(mgr.pointBudget(), static_cast<int>(MAX_POINT_LIGHTS));
    EXPECT_EQ(mgr.getGPUData().numPointLights, MAX_POINT_LIGHTS);
}

// Feedback 2026-12-29 (EndarSpire2): a held energy blade's lights (4 m from the viewer, radius 3.5) were never uploaded:
// 32+ large area lights the viewer stood inside ranked first on "distance minus radius". Actor lights near the viewer
// (item effects, VFX) now rank ahead of every ordinary light.
TEST(LightManagerTest, NearbyHeldItemLightsWinSlotsOverLargeLightsTheViewerIsInside) {
    LightManager mgr;
    for (int i = 0; i < 40; ++i)
        mgr.addPointLight(LightSource::Scene, glm::vec3(static_cast<float>(i % 8), 2.0f, static_cast<float>(i / 8)),
                          glm::vec3(1), 1.0f, 30.0f);   // the viewer is inside all of them
    std::vector<int> blade;
    for (int k = 0; k < 4; ++k)
        blade.push_back(mgr.addPointLight(LightSource::ItemEffect, glm::vec3(4.0f, 1.0f, 0.3f * k), glm::vec3(1, 0, 0),
                                          1.4f, 3.5f));
    const int farBlade = mgr.addPointLight(LightSource::ItemEffect, glm::vec3(200.0f, 1.0f, 0.0f), glm::vec3(1, 0, 0), 1.4f, 3.5f);
    mgr.setViewerWorld(glm::vec3(0.0f));
    EXPECT_EQ(mgr.getGPUData().numPointLights, MAX_POINT_LIGHTS);
    for (int id : blade) EXPECT_TRUE(mgr.pointUploaded(id)) << "held light " << id << " starved";
    EXPECT_FALSE(mgr.pointUploaded(farBlade)) << "an actor light far from the viewer gets no priority";
}
