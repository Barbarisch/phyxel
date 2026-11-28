// WaterCore 58.6: a scene's loose pieces are saved with its world and put back exactly - the record must round-trip every field
// bit for bit, and a damaged record must restore nothing (never half a list).
#include "core/DebrisSceneRecord.h"

#include <gtest/gtest.h>
#include <cstring>

using namespace Phyxel::Core;

namespace {
bool sameBits(float a, float b) { return std::memcmp(&a, &b, sizeof(float)) == 0; }

DebrisBodyRecord body(float k) {
    DebrisBodyRecord b;
    b.position = {101.23456789f + k, 16.0000019f, -13.6f * k};
    b.prevPosition = b.position - glm::vec3(1e-7f, -0.0163333f, 3.3e-5f);
    b.rotation = {0.0123f, -0.7071068f, 0.0004f, 0.7070066f};
    b.angularVel = {-1.5f, 0.0f, 2.0e-9f};
    b.scale = glm::vec3(1.0f / 3.0f, 1.0f / 9.0f, 1.0f / 3.0f);
    b.flags = 0x80000005u;
    b.material = k > 0.5f ? "Stone" : "Wood";
    b.slice = 728;
    b.color = {15.0f, 3.0f, 0.0f, 12.0f};
    b.lifetime = 57.316f;
    b.maxLifetime = 60.0f;
    return b;
}
}  // namespace

TEST(DebrisSceneRecord, EveryFieldRoundTripsExactly) {
    const std::vector<DebrisBodyRecord> in = {body(0.0f), body(1.0f), body(0.25f)};
    std::vector<DebrisBodyRecord> out;
    std::string err;
    ASSERT_TRUE(parseDebrisBodies(serializeDebrisBodies(in), out, &err)) << err;
    ASSERT_EQ(out.size(), in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        const auto& a = in[i];
        const auto& b = out[i];
        for (int c = 0; c < 3; ++c) {
            EXPECT_TRUE(sameBits(a.position[c], b.position[c])) << i << " pos " << c;
            EXPECT_TRUE(sameBits(a.prevPosition[c], b.prevPosition[c])) << i << " prev " << c;
            EXPECT_TRUE(sameBits(a.angularVel[c], b.angularVel[c])) << i << " spin " << c;
            EXPECT_TRUE(sameBits(a.scale[c], b.scale[c])) << i << " scale " << c;
        }
        for (int c = 0; c < 4; ++c) {
            EXPECT_TRUE(sameBits(a.rotation[c], b.rotation[c])) << i << " rot " << c;
            EXPECT_TRUE(sameBits(a.color[c], b.color[c])) << i << " color " << c;
        }
        EXPECT_EQ(a.flags, b.flags);
        EXPECT_EQ(a.material, b.material);
        EXPECT_EQ(a.slice, b.slice);
        EXPECT_TRUE(sameBits(a.lifetime, b.lifetime));
        EXPECT_TRUE(sameBits(a.maxLifetime, b.maxLifetime));
    }
}

TEST(DebrisSceneRecord, NoRecordIsNoBodies) {
    std::vector<DebrisBodyRecord> out = {body(0.0f)};
    EXPECT_TRUE(parseDebrisBodies("", out));
    EXPECT_TRUE(out.empty());
    EXPECT_TRUE(parseDebrisBodies(serializeDebrisBodies({}), out));
    EXPECT_TRUE(out.empty());
}

TEST(DebrisSceneRecord, ADamagedRecordRestoresNothing) {
    std::string good = serializeDebrisBodies({body(0.0f), body(1.0f)});
    std::vector<DebrisBodyRecord> out;
    std::string err;
    // the second body loses its material: the whole list is refused, not the first body kept
    std::string bad = good;
    const size_t at = bad.rfind("\"m\":\"Stone\"");
    ASSERT_NE(at, std::string::npos);
    bad.replace(at, std::strlen("\"m\":\"Stone\""), "\"m\":7");
    EXPECT_FALSE(parseDebrisBodies(bad, out, &err));
    EXPECT_TRUE(out.empty());
    EXPECT_FALSE(err.empty());
    EXPECT_FALSE(parseDebrisBodies("{\"v\":2,\"bodies\":[]}", out, &err));   // a future format is not guessed at
    EXPECT_FALSE(parseDebrisBodies("not json", out, &err));
    EXPECT_FALSE(parseDebrisBodies(good.substr(0, good.size() / 2), out, &err));   // truncated
    EXPECT_TRUE(out.empty());
}
