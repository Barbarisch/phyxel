// Timed paths (core/PathMotion.h): feedback 2026-12-17 (skytest) asked for an authored opening ride -- a camera and a
// prop on a timed route, riders attached, dialogue cues at markers, control handed back at arrival.
#include "core/PathMotion.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>

using namespace Phyxel::Core;

namespace {
nlohmann::json straight(const std::string& target, float duration) {
    return {{"id", "ride"},
            {"target", target},
            {"duration", duration},
            {"smooth", false},
            {"points", {{{"position", {{"x", 0}, {"y", 0}, {"z", 0}}}}, {{"position", {{"x", 0}, {"y", 0}, {"z", 10}}}}}}};
}
}  // namespace

TEST(PathMotion, PointsWithoutTimesAreSpreadByDistance) {
    PathDef p;
    std::string err;
    const nlohmann::json a = {{"target", "camera"},
                              {"duration", 6.0},
                              {"points",
                               {{{"position", {{"x", 0}, {"y", 0}, {"z", 0}}}},
                                {{"position", {{"x", 1}, {"y", 0}, {"z", 0}}}},
                                {{"position", {{"x", 3}, {"y", 0}, {"z", 0}}}}}}};
    ASSERT_TRUE(parsePath(a, &p, &err)) << err;
    ASSERT_EQ(p.times.size(), 3u);
    EXPECT_FLOAT_EQ(p.times[1], 2.0f);   // 1 m of 3 m
    EXPECT_FLOAT_EQ(p.times[2], 6.0f);
}

TEST(PathMotion, SmoothPathPassesThroughEveryPointAndStaysWithinTheEnds) {
    PathDef p;
    std::string err;
    const nlohmann::json a = {{"target", "prop:cart"},
                              {"points",
                               {{{"t", 0}, {"position", {{"x", 0}, {"y", 0}, {"z", 0}}}},
                                {{"t", 2}, {"position", {{"x", 4}, {"y", 0}, {"z", 2}}}},
                                {{"t", 5}, {"position", {{"x", 8}, {"y", 1}, {"z", 0}}}}}}};
    ASSERT_TRUE(parsePath(a, &p, &err)) << err;
    for (size_t i = 0; i < p.points.size(); ++i) {
        const PathPose s = samplePath(p, p.times[i]);
        EXPECT_NEAR(glm::length(s.position - p.points[i].position), 0.0f, 1e-4f) << "point " << i;
    }
    EXPECT_NEAR(glm::length(samplePath(p, -1.0f).position - p.points.front().position), 0.0f, 1e-4f);   // clamped
    EXPECT_NEAR(glm::length(samplePath(p, 99.0f).position - p.points.back().position), 0.0f, 1e-4f);
}

TEST(PathMotion, YawTakesTheShortWayAndFaceMotionFollowsTravel) {
    PathDef p;
    std::string err;
    nlohmann::json a = {{"target", "npc:Iona"},
                        {"smooth", false},
                        {"points",
                         {{{"t", 0}, {"position", {{"x", 0}, {"y", 0}, {"z", 0}}}, {"yaw", 170}},
                          {{"t", 1}, {"position", {{"x", 0}, {"y", 0}, {"z", 1}}}, {"yaw", -170}}}}};
    ASSERT_TRUE(parsePath(a, &p, &err)) << err;
    EXPECT_NEAR(samplePath(p, 0.5f).yaw, 180.0f, 1e-3f);   // 170 -> 190 (= -170), not back through 0

    a["face_motion"] = true;
    for (auto& q : a["points"]) q.erase("yaw");
    a["points"][1]["position"] = {{"x", 5}, {"y", 0}, {"z", 0}};   // travelling +X: facing yaw 90
    ASSERT_TRUE(parsePath(a, &p, &err)) << err;
    EXPECT_NEAR(samplePath(p, 0.5f).yaw, 90.0f, 1e-2f);
}

TEST(PathMotion, RidersFollowAtTheirOffsetTurnedByTheHeading) {
    PathPose base;
    base.position = {10, 0, 10};
    PathRider r;
    r.target = {"npc", "Iona"};
    r.offset = {0, 1, 2};   // 2 m ahead at heading 0 (+Z)
    PathPose at = riderPose(base, 90.0f, r);   // heading +X: "ahead" is +X now
    EXPECT_NEAR(at.position.x, 12.0f, 1e-4f);
    EXPECT_NEAR(at.position.y, 1.0f, 1e-4f);
    EXPECT_NEAR(at.position.z, 10.0f, 1e-4f);
    EXPECT_NEAR(at.yaw, 90.0f, 1e-4f);
    r.target = {"camera", ""};   // a camera rider looks along the heading in the CAMERA convention
    EXPECT_NEAR(riderPose(base, 90.0f, r).yaw, 0.0f, 1e-4f);   // camera yaw 0 looks +X
}

TEST(PathMotion, CuesFireInOrderAndCompletionRunsOnCompleteOnce) {
    PathMotion m;
    std::map<std::string, glm::vec3> placed;
    std::vector<std::string> ran, events;
    m.setApply([&](const PathTarget& t, const PathPose& p, std::string*) {
        placed[t.kind + ":" + t.name] = p.position;
        return true;
    });
    m.setRunActions([&](const nlohmann::json& actions, const std::string&) {
        for (const auto& a : actions) ran.push_back(a.value("type", ""));
    });
    m.setEmit([&](const std::string& type, const nlohmann::json&) { events.push_back(type); });
    nlohmann::json a = straight("prop:cart", 4.0f);
    a["riders"] = {{{"target", "player"}, {"offset", {{"x", 0}, {"y", 1}, {"z", 0}}}}};
    a["cues"] = {{{"t", 3.0}, {"actions", {{{"type", "second"}}}}}, {{"t", 1.0}, {"actions", {{{"type", "first"}}}}}};
    a["on_complete"] = {{"type", "release_camera"}};
    std::string err;
    ASSERT_TRUE(m.start(a, &err)) << err;
    EXPECT_NEAR(placed["player:"].y, 1.0f, 1e-4f);   // the first pose is applied at start
    for (int i = 0; i < 50; ++i) m.tick(0.1f);       // 5 s
    EXPECT_EQ(ran, (std::vector<std::string>{"first", "second", "release_camera"}));
    EXPECT_NEAR(placed["prop:cart"].z, 10.0f, 1e-4f);   // the last pose exactly
    EXPECT_NEAR(placed["player:"].z, 10.0f, 1e-4f);
    EXPECT_EQ(std::count(events.begin(), events.end(), std::string("path_complete")), 1);
    EXPECT_EQ(m.activeCount(), 0u);
}

TEST(PathMotion, AMissingTargetRefusesTheStartAndAVanishedOneStopsWithPathFailed) {
    PathMotion m;
    bool cartExists = false;
    std::vector<std::string> events;
    m.setApply([&](const PathTarget& t, const PathPose&, std::string* e) {
        if (t.kind == "prop" && !cartExists) return (*e = "no prop 'cart'", false);
        return true;
    });
    m.setEmit([&](const std::string& type, const nlohmann::json&) { events.push_back(type); });
    std::string err;
    EXPECT_FALSE(m.start(straight("prop:cart", 2.0f), &err));
    EXPECT_NE(err.find("no prop 'cart'"), std::string::npos) << err;
    EXPECT_EQ(m.activeCount(), 0u);
    cartExists = true;
    ASSERT_TRUE(m.start(straight("prop:cart", 2.0f), &err)) << err;
    cartExists = false;
    m.tick(0.1f);
    EXPECT_EQ(m.activeCount(), 0u);
    EXPECT_NE(std::find(events.begin(), events.end(), "path_failed"), events.end());
}

TEST(PathMotion, MalformedPathsAreRefusedWithAReason) {
    PathDef p;
    std::string err;
    EXPECT_FALSE(parsePath({{"target", "boat"}, {"points", nlohmann::json::array()}}, &p, &err));
    EXPECT_NE(err.find("target must be"), std::string::npos) << err;
    nlohmann::json a = straight("camera", 2.0f);
    a["points"][0]["t"] = 0;   // only one point timed
    a.erase("duration");
    EXPECT_FALSE(parsePath(a, &p, &err));
    EXPECT_NE(err.find("every point has a 't' or none"), std::string::npos) << err;
    a = straight("camera", 2.0f);
    a["cues"] = {{{"t", 9}, {"actions", {{{"type", "x"}}}}}};
    EXPECT_FALSE(parsePath(a, &p, &err));
    EXPECT_NE(err.find("outside the path"), std::string::npos) << err;
    a = straight("prop:cart", 2.0f);
    a["riders"] = {{{"target", "prop:cart"}}};
    EXPECT_FALSE(parsePath(a, &p, &err));
    EXPECT_NE(err.find("own target"), std::string::npos) << err;
}
