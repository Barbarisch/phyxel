// Path clearance (core/PathClearance.h, feedback 2026-12-30 skytest): an authored path's body against the static
// world -- exact collision time ranges and the objects hit, the path itself untouched.
#include "core/PathClearance.h"

#include <gtest/gtest.h>

using namespace Phyxel::Core;

namespace {
PathDef straightPath() {   // x 0 -> 20 m over 10 s at y 0, z 0
    PathDef def;
    std::string err;
    const bool ok = parsePath(nlohmann::json::parse(R"({"id":"cart","target":"prop:cart","smooth":false,
        "points":[{"t":0,"position":{"x":0,"y":0,"z":0}},{"t":10,"position":{"x":20,"y":0,"z":0}}]})"), &def, &err);
    EXPECT_TRUE(ok) << err;
    return def;
}
// a wall: x 9.5 .. 10.5 m, y 0 .. 3 m, z -5 .. 5 m (1/8 m cells)
bool wall(const glm::ivec3& v) { return v.x >= 76 && v.x < 84 && v.y >= 0 && v.y < 24 && v.z >= -40 && v.z < 40; }
}   // namespace

TEST(PathClearance, ReportsTheTimesTheBodyIsInsideAWallAndNamesIt) {
    PathBody body;
    body.radius = 0.5f; body.minY = 0.25f; body.maxY = 1.5f;
    const auto r = checkPathClearance(straightPath(), body, 10.0f, wall,
                                      [](const glm::ivec3& v) { return wall(v) ? std::string("barn") : std::string(); });
    EXPECT_FALSE(r["clear"].get<bool>());
    ASSERT_EQ(r["ranges"].size(), 1u);
    // body front reaches x 9.5 when the centre is at 9.0 (t 4.5); its back leaves x 10.5 at centre 11.0 (t 5.5)
    EXPECT_NEAR(r["ranges"][0]["t0"].get<float>(), 4.5f, 0.11f);
    EXPECT_NEAR(r["ranges"][0]["t1"].get<float>(), 5.5f, 0.11f);
    ASSERT_EQ(r["objects"].size(), 1u);
    EXPECT_EQ(r["objects"][0]["name"], "barn");
    EXPECT_EQ(r["first_collision"]["object"], "barn");
}

TEST(PathClearance, ABodyAboveTheWallIsClearAndThePathIsNotChanged) {
    PathBody body;
    body.minY = 3.25f; body.maxY = 4.0f;   // rides over the 3 m wall
    const PathDef def = straightPath();
    const auto r = checkPathClearance(def, body, 10.0f, wall, nullptr);
    EXPECT_TRUE(r["clear"].get<bool>());
    EXPECT_EQ(r["collision_samples"].get<int>(), 0);
    EXPECT_EQ(r["samples"].get<int>(), 101);
    EXPECT_FLOAT_EQ(def.points.back().position.x, 20.0f);
}

TEST(PathClearance, TheBodyOffsetTurnsWithTheHeading) {
    // the body sits 3 m to the path's +Z (forward at heading 0); a path running along +X with faceMotion turns it
    PathDef def;
    std::string err;
    ASSERT_TRUE(parsePath(nlohmann::json::parse(R"({"target":"prop:cart","smooth":false,"face_motion":true,
        "points":[{"t":0,"position":{"x":0,"y":0,"z":-20}},{"t":10,"position":{"x":0,"y":0,"z":20}}]})"), &def, &err)) << err;
    PathBody body;
    body.radius = 0.25f; body.minY = 0.5f; body.maxY = 1.0f; body.offset = {0.0f, 0.0f, 0.0f};
    const auto centred = checkPathClearance(def, body, 10.0f, wall, nullptr);
    EXPECT_TRUE(centred["clear"].get<bool>()) << "x 0 never reaches the wall at x 9.5";
    body.offset = {10.0f, 0.0f, 0.0f};   // sideways 10 m in the body frame: into the wall's x band
    const auto shifted = checkPathClearance(def, body, 10.0f, wall, nullptr);
    EXPECT_FALSE(shifted["clear"].get<bool>());
}

TEST(PathClearance, ABadBodyIsRefusedByName) {
    PathBody b;
    std::string err;
    EXPECT_FALSE(parsePathBody(nlohmann::json::parse(R"({"radius":0})"), &b, &err));
    EXPECT_NE(err.find("radius"), std::string::npos);
    EXPECT_FALSE(parsePathBody(nlohmann::json::parse(R"({"radius":1,"min_y":2,"max_y":1})"), &b, &err));
    EXPECT_FALSE(parsePathBody(nlohmann::json::parse(R"({"radius":1,"height":2})"), &b, &err));
    EXPECT_NE(err.find("height"), std::string::npos);
    EXPECT_TRUE(parsePathBody(nlohmann::json::parse(R"({"radius":1,"min_y":0,"max_y":2,"offset":[0,0,1]})"), &b, &err));
}
