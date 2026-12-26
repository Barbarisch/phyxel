// docs/VoxelFoundationPlan.md step 7 D4 follow-up -- U3.2 "emissive voxels are real lights" on the switched world
// (VoxFound::emissiveLightsOfChunk). Today's Chunk mesher produced these until D4 deleted it; the switched world had
// no feed (a glow block lit nothing). RED before: no function, no light. The model is today's (G-158 / G-157),
// restated on 1/8 m voxels -- the numbers below are that model's, computed by hand.
#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <cstring>

#include "core/MaterialRegistry.h"
#include "core/voxfound/EmissiveLights.h"
#include "core/voxfound/MaterialFaceFlags.h"

using namespace Phyxel::Core;
using namespace Phyxel::Core::VoxFound;

namespace {
struct EmissiveRig : ::testing::Test {
    static void SetUpTestSuite() { MaterialRegistry::instance().loadFromJson("resources/materials.json"); }
    std::vector<std::string> palette{"", "Stone", "glow"};
    BlockStore store{glm::ivec3(256)};
};
}  // namespace

TEST_F(EmissiveRig, NoEmitterInThePaletteMeansNoScan) {
    EXPECT_FALSE(anyEmitter(emitterMaterials({"", "Stone", "Grass"})));
    EXPECT_TRUE(anyEmitter(emitterMaterials(palette)));
}

TEST_F(EmissiveRig, EmissiveMaterialMarksEveryVoxFoundFaceAsSelfLit) {
    constexpr uint32_t kEmissiveFlagInFaceWord = 1u << 16;
    EXPECT_NE(Phyxel::voxFoundMaterialFlags("glow") & kEmissiveFlagInFaceWord, 0u)
        << "the light scan and face shader must agree that glow emits";
    EXPECT_EQ(Phyxel::voxFoundMaterialFlags("Stone") & kEmissiveFlagInFaceWord, 0u)
        << "ordinary material must not bypass lighting as self-emissive";
}

TEST_F(EmissiveRig, AGlowCubeIsOneLightAtItsCentreWithAFullCubesReach) {
    store.fillBlock(glm::ivec3(2, 3, 4), 2);   // a whole 1 m glow cube
    store.fillBlock(glm::ivec3(9, 9, 9), 1);   // Stone: no light (control)
    std::vector<EmissiveLight> out;
    emissiveLightsOfChunk(store, glm::ivec3(1, 0, 0), emitterMaterials(palette), out);
    ASSERT_EQ(out.size(), 1u);
    EXPECT_NEAR(out[0].worldPos.x, 32.0f + 2.5f, 1e-5f);   // chunk (1,0,0) starts at x = 32 m
    EXPECT_NEAR(out[0].worldPos.y, 3.5f, 1e-5f);
    EXPECT_NEAR(out[0].worldPos.z, 4.5f, 1e-5f);
    EXPECT_NEAR(out[0].intensity, 1.0f, 1e-6f);          // glow is fully emissive: t = 15 / 15
    EXPECT_NEAR(out[0].radius, 15.0f, 1e-4f);            // volume 1 cube: sizeScale 1
    EXPECT_NEAR(out[0].extent, std::sqrt(3.0f) * 0.5f, 1e-5f);   // excludes exactly its own cube
}

TEST_F(EmissiveRig, OneGlowVoxelIsOneSmallLightAtTheVoxel) {
    store.set(glm::ivec3(5 * 8, 5 * 8, 5 * 8), 2);   // one 1/8 m voxel, the cube's corner
    std::vector<EmissiveLight> out;
    emissiveLightsOfChunk(store, glm::ivec3(0), emitterMaterials(palette), out);
    ASSERT_EQ(out.size(), 1u);
    EXPECT_NEAR(out[0].worldPos.x, 5.0f + 1.0f / 16.0f, 1e-5f);   // at the voxel, not the cube centre (G-158)
    const float sizeScale = 1.0f + 0.25f * std::log(1.0f / 512.0f) / std::log(27.0f);   // 0.527
    EXPECT_NEAR(out[0].radius, 15.0f * sizeScale, 1e-3f);
    EXPECT_NEAR(out[0].extent, std::sqrt(3.0f) / 16.0f, 1e-5f);   // its own voxel only
}

TEST_F(EmissiveRig, ManyGlowVoxelsInOneCubeAreOneLightNotASum) {
    for (int i = 0; i < 64; ++i) store.set(glm::ivec3(8 + (i & 3), 8 + ((i >> 2) & 3), 8 + (i >> 4)), 2);
    store.set(glm::ivec3(16, 8, 8), 2);   // the next cube over: its own light
    std::vector<EmissiveLight> out;
    emissiveLightsOfChunk(store, glm::ivec3(0), emitterMaterials(palette), out);
    ASSERT_EQ(out.size(), 2u);
    EXPECT_NEAR(out[0].intensity, 1.0f, 1e-6f) << "the brightest constituent, never the sum of 64";
    EXPECT_NEAR(out[0].worldPos.x, 1.0f + 2.0f / 8.0f, 1e-5f);   // centroid of a 4^3 corner group: 1 + 2/8
}

TEST_F(EmissiveRig, ConnectedStripAcrossParentCubesBecomesOneAreaLight) {
    // A four-metre ceiling strip is visible geometry, but it must not cost four
    // independently selected lights or four occupancy marches per fragment.
    for (int bx = 0; bx < 4; ++bx)
        for (int vx = 0; vx < 8; ++vx)
            store.set(glm::ivec3(bx * 8 + vx, 8, 8), 2);
    std::vector<EmissiveLight> raw;
    emissiveLightsOfChunk(store, glm::ivec3(0), emitterMaterials(palette), raw);
    ASSERT_EQ(raw.size(), 4u);

    const auto grouped = groupConnectedEmissiveLights(raw);
    ASSERT_EQ(grouped.size(), 1u);
    EXPECT_GT(grouped[0].areaHalfExtent.x, 1.9f);
    EXPECT_LT(grouped[0].areaHalfExtent.y, 0.1f);
    EXPECT_EQ(grouped[0].intensity, 1.0f);
}

TEST_F(EmissiveRig, SeparatedFixturesAndDifferentColoursDoNotMerge) {
    EmissiveLight a, b, c;
    a.worldPos = glm::vec3(0.5f); a.color = glm::vec3(1.0f); a.intensity = 1.0f;
    a.boundsMin = glm::vec3(0.0f); a.boundsMax = glm::vec3(1.0f); a.power = a.volume = 1.0f;
    b = a; b.worldPos.x = 1.5f; b.boundsMin.x = 1.0f; b.boundsMax.x = 2.0f;
    c = b; c.color = glm::vec3(1.0f, 0.0f, 0.0f);
    c.worldPos.x = 2.5f; c.boundsMin.x = 2.0f; c.boundsMax.x = 3.0f;

    const auto grouped = groupConnectedEmissiveLights({a, b, c});
    ASSERT_EQ(grouped.size(), 2u);
    EXPECT_GT(grouped[0].areaHalfExtent.x, 0.9f);
    EXPECT_EQ(grouped[1].color, c.color);
}

TEST_F(EmissiveRig, CornerTouchingEmittersRemainSeparateFixtures) {
    EmissiveLight a, b;
    a.worldPos = glm::vec3(0.5f); a.color = glm::vec3(1.0f); a.intensity = 1.0f;
    a.boundsMin = glm::vec3(0.0f); a.boundsMax = glm::vec3(1.0f); a.power = a.volume = 1.0f;
    b = a;
    b.worldPos = glm::vec3(1.5f);
    b.boundsMin = glm::vec3(1.0f);
    b.boundsMax = glm::vec3(2.0f);

    const auto grouped = groupConnectedEmissiveLights({a, b});
    EXPECT_EQ(grouped.size(), 2u);
}

TEST_F(EmissiveRig, DeclaredCircuitKeepsFourSeparatedSparseLobes) {
    std::vector<EmissiveLight> panels;
    for (int i = 0; i < 4; ++i) {
        EmissiveLight l;
        l.worldPos = {float(i * 3), 4.0f, 0.0f};
        l.boundsMin = l.worldPos - glm::vec3(0.5f, 0.05f, 0.5f);
        l.boundsMax = l.worldPos + glm::vec3(0.5f, 0.05f, 0.5f);
        l.color = glm::vec3(1.0f);
        l.intensity = l.power = l.volume = 1.0f;
        panels.push_back(l);
    }
    EmissiveCircuit circuit;
    circuit.id = "ceiling_a";
    for (const auto& p : panels) circuit.lobes.push_back({p.boundsMin, p.boundsMax});
    const auto grouped = applyEmissiveCircuits(panels, {circuit});
    ASSERT_EQ(grouped.size(), 1u);
    EXPECT_EQ(grouped[0].circuitId, "ceiling_a");
    EXPECT_EQ(grouped[0].lobeCount, 4u);
    EXPECT_EQ(grouped[0].areaHalfExtent, glm::vec3(0.0f))
        << "a circuit must not become one luminous enclosing box";
    EXPECT_NE(grouped[0].stableIdentity, 0u);
}

TEST_F(EmissiveRig, CircuitFlickerIsSeededSmoothAndReturnsExactlyToSteady) {
    EmissiveLight::Flicker f;
    f.enabled = true;
    f.seed = 42;
    f.amplitude = 0.7f;
    f.frequencyMin = 2.0f;
    f.frequencyMax = 5.0f;
    f.duty = 0.55f;
    f.attackSeconds = 0.04f;
    f.recoverySeconds = 0.08f;
    for (int i = 0; i < 240; ++i) {
        const double t = i / 60.0;
        EXPECT_FLOAT_EQ(circuitFlickerFactor(f, t), circuitFlickerFactor(f, t));
        if (i > 0)
            EXPECT_LT(std::abs(circuitFlickerFactor(f, t) - circuitFlickerFactor(f, t - 1.0 / 60.0)), 0.5f)
                << "frame boundary " << i;
    }
    f.enabled = false;
    EXPECT_FLOAT_EQ(circuitFlickerFactor(f, 123.456), 1.0f);
}

// EndarSpire2 2026-12-25: a project needs to control the light its glow materials GENERATE (not the glow): turn it
// off, shorten its reach, or drop its per-fragment shadow trace. "emissiveLight" on the material, merged from a
// project materials file. RED before: the keys were ignored, every glow cube was a 15 m shadow-tracing light.
namespace {
struct EmissiveControlRig : ::testing::Test {
    static void SetUpTestSuite() {
        auto& reg = MaterialRegistry::instance();
        reg.loadFromJson("resources/materials.json");
        const std::string path = ::testing::TempDir() + "emissive_controls_materials.json";
        FILE* f = std::fopen(path.c_str(), "wb");
        ASSERT_NE(f, nullptr);
        const char* json = R"({"materials":[
          {"name":"lab_glow_noshadow","emissive":true,"emissiveLight":{"castShadows":false}},
          {"name":"lab_glow_short","emissive":true,"emissiveLight":{"radiusScale":0.5,"maxRadius":4.0}},
          {"name":"lab_glow_off","emissive":true,"emissiveLight":{"enabled":false}},
          {"name":"lab_glow_bad","emissive":true,"emissiveLight":{"radiusScale":-2,"castShadows":"no","bogus":1}}]})";
        std::fwrite(json, 1, std::strlen(json), f);
        std::fclose(f);
        ASSERT_GE(reg.mergeFromJson(path), 4);
    }
    BlockStore store{glm::ivec3(256)};
    std::vector<EmissiveLight> scan(const std::string& mat) {
        store.fillBlock(glm::ivec3(2, 3, 4), 1);
        std::vector<EmissiveLight> out;
        emissiveLightsOfChunk(store, glm::ivec3(0), emitterMaterials({"", mat}), out);
        return out;
    }
};
}  // namespace

TEST_F(EmissiveControlRig, DefaultGlowStillCastsShadowsWithItsFullReach) {
    auto out = scan("glow");
    ASSERT_EQ(out.size(), 1u);
    EXPECT_TRUE(out[0].castShadows);
    EXPECT_NEAR(out[0].radius, 15.0f, 1e-4f);
}

TEST_F(EmissiveControlRig, CastShadowsFalseReachesTheLight) {
    auto out = scan("lab_glow_noshadow");
    ASSERT_EQ(out.size(), 1u);
    EXPECT_FALSE(out[0].castShadows);
    EXPECT_NEAR(out[0].radius, 15.0f, 1e-4f) << "shadows off must not change reach";
}

TEST_F(EmissiveControlRig, RadiusScaleAndCapShortenTheReach) {
    auto out = scan("lab_glow_short");
    ASSERT_EQ(out.size(), 1u);
    EXPECT_NEAR(out[0].radius, 4.0f, 1e-4f) << "15 * 0.5 = 7.5, capped at 4";
}

TEST_F(EmissiveControlRig, EnabledFalseGlowsButMakesNoLight) {
    EXPECT_TRUE(scan("lab_glow_off").empty());
    const auto* md = MaterialRegistry::instance().getMaterial("lab_glow_off");
    ASSERT_NE(md, nullptr);
    EXPECT_TRUE(md->emissive) << "the surface still glows";
}

TEST_F(EmissiveControlRig, BadValuesFallBackToTheDefaults) {
    auto out = scan("lab_glow_bad");
    ASSERT_EQ(out.size(), 1u);
    EXPECT_TRUE(out[0].castShadows);
    EXPECT_NEAR(out[0].radius, 15.0f, 1e-4f);
}

TEST_F(EmissiveControlRig, ShadowAndNoShadowStripsNeverMergeIntoOneLight) {
    auto a = scan("glow");
    store = BlockStore(glm::ivec3(256));
    store.fillBlock(glm::ivec3(3, 3, 4), 1);   // face-touching neighbour
    std::vector<EmissiveLight> b;
    emissiveLightsOfChunk(store, glm::ivec3(0), emitterMaterials({"", "lab_glow_noshadow"}), b);
    ASSERT_EQ(a.size(), 1u);
    ASSERT_EQ(b.size(), 1u);
    b[0].color = a[0].color;   // same hue so only the shadow flag differs
    auto grouped = groupConnectedEmissiveLights({a[0], b[0]});
    EXPECT_EQ(grouped.size(), 2u);
}
