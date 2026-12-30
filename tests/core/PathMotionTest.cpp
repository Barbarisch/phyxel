// Timed paths (core/PathMotion.h): feedback 2026-12-17 (skytest) asked for an authored opening ride -- a camera and a
// prop on a timed route, riders attached, dialogue cues at markers, control handed back at arrival.
#include "core/PathMotion.h"
#include "core/Props.h"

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

// --- Vehicles: seats on props, seated riders, draft animals that lead along the path (feedback 2026-12-17, skytest:
// a horse-drawn cart whose driver/passengers and horse stay attached). General: any cart, wagon, sled, boat or lift.
namespace {
struct Rig {
    PathMotion m;
    std::map<std::string, PathPose> placed;
    std::vector<nlohmann::json> ran;
    Rig() {
        m.setApply([&](const PathTarget& t, const PathPose& p, std::string*) {
            placed[t.kind + ":" + t.name] = p;
            return true;
        });
        m.setRunActions([&](const nlohmann::json& actions, const std::string&) {
            for (const auto& a : actions) ran.push_back(a);
        });
    }
    std::vector<std::string> clipsFor(const std::string& npc) const {
        std::vector<std::string> out;
        for (const auto& a : ran)
            if (a.value("type", "") == "play_npc_animation" && a.value("name", "") == npc) out.push_back(a.value("clip", ""));
        return out;
    }
};

nlohmann::json lRoad(float duration) {   // 10 m north, then 10 m east, 1 m/s, straight segments
    return {{"id", "cartride"},
            {"target", "prop:wagon"},
            {"smooth", false},
            {"face_motion", true},
            {"duration", duration},
            {"points",
             {{{"position", {{"x", 0}, {"y", 0}, {"z", 0}}}},
              {{"position", {{"x", 0}, {"y", 0}, {"z", 10}}}},
              {{"position", {{"x", 10}, {"y", 0}, {"z", 10}}}}}}};
}
}  // namespace

TEST(PathMotion, ASeatedRiderTakesThePropSeatAndHoldsItsClip) {
    clearPropSeats();
    setPropSeats("wagon", {{"driver", {0.5f, 1.0f, 1.25f}, 0.0f, "sitting_idle"},
                           {"rear", {0.5f, 1.0f, -0.5f}, 180.0f, ""}});
    Rig r;
    nlohmann::json a = lRoad(20.0f);
    a["riders"] = {{{"target", "npc:Driver"}, {"seat", "driver"}},
                   {{"target", "npc:Guest"}, {"seat", "rear"}, {"clip", "sitting_idle"}, {"end_clip", "idle"}}};
    std::string err;
    ASSERT_TRUE(r.m.start(a, &err)) << err;
    EXPECT_NEAR(r.placed["npc:Driver"].position.x, 0.5f, 1e-4f);   // the seat offset, at heading 0 (+Z)
    EXPECT_NEAR(r.placed["npc:Driver"].position.y, 1.0f, 1e-4f);
    EXPECT_NEAR(r.placed["npc:Driver"].position.z, 1.25f, 1e-4f);
    EXPECT_NEAR(r.placed["npc:Guest"].yaw, 180.0f, 1e-3f);          // the seat's yaw (faces backwards)
    EXPECT_EQ(r.clipsFor("Driver"), std::vector<std::string>{"sitting_idle"});   // the seat's clip, at the start
    for (int i = 0; i < 120; ++i) r.m.tick(0.1f);   // past the corner: heading +X, the seat turned with the wagon
    EXPECT_NEAR(r.placed["prop:wagon"].position.x, 2.0f, 1e-3f);
    EXPECT_NEAR(r.placed["npc:Driver"].position.x, 2.0f + 1.25f, 1e-3f) << "seat offset +Z became +X";
    EXPECT_NEAR(r.placed["npc:Driver"].position.z, 10.0f - 0.5f, 1e-3f);
    for (int i = 0; i < 100; ++i) r.m.tick(0.1f);
    EXPECT_EQ(r.clipsFor("Driver"), std::vector<std::string>{"sitting_idle"}) << "a seated rider stays seated";
    EXPECT_EQ(r.clipsFor("Guest"), (std::vector<std::string>{"sitting_idle", "idle"})) << "an authored end_clip";

    // an unknown seat, or a seat on a path whose target is not a prop, refuses the start and names the seats
    a["riders"] = {{{"target", "npc:Driver"}, {"seat", "roof"}}};
    EXPECT_FALSE(r.m.start(a, &err));
    EXPECT_NE(err.find("no seat 'roof'"), std::string::npos) << err;
    EXPECT_NE(err.find("driver"), std::string::npos) << err;
    nlohmann::json cam = lRoad(5.0f);
    cam["target"] = "camera";
    cam["riders"] = {{{"target", "npc:Driver"}, {"seat", "driver"}}};
    EXPECT_FALSE(r.m.start(cam, &err));
    EXPECT_NE(err.find("seat"), std::string::npos) << err;
    clearPropSeats();
}

TEST(PathMotion, ALeadRiderWalksThePathAheadAndRoundsTheCorner) {
    Rig r;
    nlohmann::json a = lRoad(20.0f);
    a["riders"] = {{{"target", "npc:Horse"}, {"lead", 3.0}, {"clip", "walk"}},
                   {{"target", "npc:Rigid"}, {"offset", {{"x", 0}, {"y", 0}, {"z", 3}}}}};   // the old way, a control
    std::string err;
    ASSERT_TRUE(r.m.start(a, &err)) << err;
    EXPECT_NEAR(r.placed["npc:Horse"].position.z, 3.0f, 1e-2f);   // 3 m ahead along the road
    for (int i = 0; i < 50; ++i) r.m.tick(0.1f);   // t = 5: wagon at z 5
    EXPECT_NEAR(r.placed["npc:Horse"].position.z, 8.0f, 2e-2f);
    EXPECT_NEAR(r.placed["npc:Horse"].yaw, 0.0f, 0.5f);
    for (int i = 0; i < 60; ++i) r.m.tick(0.1f);   // t = 11: wagon at (1, 0, 10), 14 m along the road
    EXPECT_NEAR(r.placed["prop:wagon"].position.x, 1.0f, 2e-2f);
    EXPECT_NEAR(r.placed["npc:Horse"].position.x, 4.0f, 2e-2f) << "the horse is on the second leg";
    EXPECT_NEAR(r.placed["npc:Horse"].position.z, 10.0f, 2e-2f);
    EXPECT_NEAR(r.placed["npc:Horse"].yaw, 90.0f, 0.5f) << "and faces along it";
    EXPECT_NEAR(r.placed["npc:Rigid"].position.z, 10.0f, 2e-2f);   // control: a rigid offset swings with the wagon,
    EXPECT_NEAR(r.placed["npc:Rigid"].position.x, 4.0f, 2e-2f);    // equal here only on a straight leg ...
    for (int i = 0; i < 100; ++i) r.m.tick(0.1f);  // the end: the road is extended straight ahead, never back
    EXPECT_NEAR(r.placed["npc:Horse"].position.x, 13.0f, 2e-2f);
    EXPECT_NEAR(r.placed["npc:Horse"].position.z, 10.0f, 2e-2f);
    EXPECT_EQ(r.clipsFor("Horse"), (std::vector<std::string>{"walk", "idle"})) << "a lead rider stops walking";
    EXPECT_TRUE(r.clipsFor("Rigid").empty());

    // ... and at the corner itself the rigid rider cuts across while the lead rider stays on the road
    Rig c;
    ASSERT_TRUE(c.m.start(a, &err)) << err;
    for (int i = 0; i < 90; ++i) c.m.tick(0.1f);   // t = 9: wagon at z 9, 1 m before the corner
    EXPECT_NEAR(c.placed["npc:Horse"].position.x, 2.0f, 2e-2f);   // 12 m along: 2 m into the east leg
    EXPECT_NEAR(c.placed["npc:Horse"].position.z, 10.0f, 2e-2f);
    EXPECT_GT(c.placed["npc:Rigid"].position.z, 11.5f) << "the rigid offset leaves the road";

    // stopping a path stops its lead riders too
    Rig s;
    ASSERT_TRUE(s.m.start(a, &err)) << err;
    s.m.tick(1.0f);
    EXPECT_TRUE(s.m.stop("cartride"));
    EXPECT_EQ(s.clipsFor("Horse"), (std::vector<std::string>{"walk", "idle"}));
}

TEST(PathMotion, VehicleRiderOptionsAreCheckedAtParse) {
    PathDef p;
    std::string err;
    nlohmann::json a = lRoad(5.0f);
    a["riders"] = {{{"target", "npc:Horse"}, {"lead", "far"}}};
    EXPECT_FALSE(parsePath(a, &p, &err));
    EXPECT_NE(err.find("'lead' must be"), std::string::npos) << err;
    a["riders"] = {{{"target", "camera"}, {"clip", "walk"}}};
    EXPECT_FALSE(parsePath(a, &p, &err));
    EXPECT_NE(err.find("only an npc rider"), std::string::npos) << err;
    a["riders"] = {{{"target", "npc:Horse"}, {"lead", 2.0}, {"seat", "driver"}}};
    EXPECT_FALSE(parsePath(a, &p, &err));
    EXPECT_NE(err.find("either a 'seat' or a 'lead'"), std::string::npos) << err;
}

// Seats outlast a path (live check 2026-12-19: the driver dropped through the cart bed the moment the ride ended, because
// nothing held it any more). A seated NPC is held on its seat every tick -- following the prop wherever any later path
// takes it, listed as a rider or not -- until leave_seat.
namespace {
struct SeatRig : Rig {
    SeatRig() {
        m.setPropPose([this](const std::string& prop, glm::vec3* pos, float* yaw) {
            const auto it = placed.find("prop:" + prop);
            if (it == placed.end()) return false;
            *pos = it->second.position;
            *yaw = it->second.yaw;
            return true;
        });
    }
};
}  // namespace

TEST(PathMotion, SeatsHoldTheirRidersAfterThePathAndCarryThemOnTheNextTrip) {
    clearPropSeats();
    setPropSeats("wagon", {{"driver", {0.5f, 1.0f, 1.25f}, 0.0f, "sitting_idle"}, {"rear", {0.5f, 1.0f, -0.5f}, 180.0f, ""}});
    SeatRig r;
    std::string err;
    nlohmann::json a = lRoad(4.0f);
    a["riders"] = {{{"target", "npc:Driver"}, {"seat", "driver"}}};
    ASSERT_TRUE(r.m.start(a, &err)) << err;
    for (int i = 0; i < 50; ++i) r.m.tick(0.1f);   // arrived at t = 4
    EXPECT_EQ(r.m.activeCount(), 0u);
    r.placed["npc:Driver"].position.y = -5.0f;      // gravity / anything else moves the body ...
    r.m.tick(0.1f);
    EXPECT_NEAR(r.placed["npc:Driver"].position.y, 1.0f, 1e-4f) << "... the seat puts it back";

    // boarding without a path, then a trip that lists NO riders still carries both seated NPCs
    ASSERT_TRUE(r.m.takeSeat({{"name", "Guest"}, {"prop", "wagon"}, {"seat", "rear"}}, &err)) << err;
    EXPECT_EQ(r.clipsFor("Guest"), std::vector<std::string>{});   // the rear seat has no clip, none given
    EXPECT_FALSE(r.m.takeSeat({{"name", "Other"}, {"prop", "wagon"}, {"seat", "rear"}}, &err));
    EXPECT_NE(err.find("taken by 'Guest'"), std::string::npos) << err;
    EXPECT_FALSE(r.m.takeSeat({{"name", "Other"}, {"prop", "wagon"}, {"seat", "roof"}}, &err));
    EXPECT_NE(err.find("no seat 'roof'"), std::string::npos) << err;
    EXPECT_FALSE(r.m.takeSeat({{"name", "Other"}, {"prop", "barge"}, {"seat", "rear"}}, &err));
    nlohmann::json back = {{"id", "back"}, {"target", "prop:wagon"}, {"smooth", false}, {"duration", 2.0},
                           {"points", {{{"position", {{"x", 10}, {"y", 0}, {"z", 10}}}, {"yaw", 90}},
                                       {{"position", {{"x", 10}, {"y", 0}, {"z", 20}}}, {"yaw", 90}}}}};
    ASSERT_TRUE(r.m.start(back, &err)) << err;
    for (int i = 0; i < 30; ++i) r.m.tick(0.1f);
    // wagon at (10, 0, 20) facing +X: driver seat (0.5, 1, 1.25) -> (10 + 1.25, 1, 20 - 0.5); rear faces -X
    EXPECT_NEAR(r.placed["npc:Driver"].position.x, 11.25f, 1e-3f);
    EXPECT_NEAR(r.placed["npc:Driver"].position.z, 19.5f, 1e-3f);
    EXPECT_NEAR(r.placed["npc:Guest"].position.x, 9.5f, 1e-3f);
    EXPECT_NEAR(r.placed["npc:Guest"].yaw, 270.0f, 1e-3f);

    // leave_seat: no longer held, stands up (idle) at the given place
    ASSERT_TRUE(r.m.leaveSeat({{"name", "Driver"}, {"position", {{"x", 12}, {"y", 0}, {"z", 22}}}}, &err)) << err;
    EXPECT_NEAR(r.placed["npc:Driver"].position.x, 12.0f, 1e-4f);
    EXPECT_EQ(r.clipsFor("Driver").back(), "idle");
    r.placed["npc:Driver"].position.y = -5.0f;
    r.m.tick(0.1f);
    EXPECT_NEAR(r.placed["npc:Driver"].position.y, -5.0f, 1e-4f) << "released";
    EXPECT_FALSE(r.m.leaveSeat({{"name", "Driver"}}, &err));
    EXPECT_NE(err.find("not seated"), std::string::npos) << err;
    EXPECT_EQ(r.m.seatedStatus().size(), 1u);
    clearPropSeats();
}

// EndarSpire2 2026-12-27: play_camera_track = a camera path with per-keyframe fov and cubic / linear interpolation.
TEST(PathMotion, CameraTrackBecomesACameraPathWithFieldOfView) {
    const nlohmann::json track = {
        {"id", "intro"}, {"interpolation", "linear"},
        {"keyframes", {{{"time", 0}, {"position", {{"x", 0}, {"y", 0}, {"z", 0}}}, {"yaw", 0}, {"pitch", 0}, {"fov", 40}},
                       {{"time", 2}, {"position", {{"x", 4}, {"y", 0}, {"z", 0}}}, {"yaw", 20}, {"pitch", 10}, {"fov", 80}}}}};
    nlohmann::json path;
    std::string err;
    ASSERT_TRUE(cameraTrackToPath(track, &path, &err)) << err;
    PathDef def;
    ASSERT_TRUE(parsePath(path, &def, &err)) << err;
    EXPECT_EQ(def.target.kind, "camera");
    EXPECT_FALSE(def.smooth);
    const PathPose mid = samplePath(def, 1.0f);
    EXPECT_NEAR(mid.position.x, 2.0f, 1e-4f);
    EXPECT_NEAR(mid.yaw, 10.0f, 1e-4f);
    EXPECT_NEAR(mid.pitch, 5.0f, 1e-4f);
    EXPECT_NEAR(mid.fov, 60.0f, 1e-4f);
    EXPECT_NEAR(samplePath(def, 2.0f).fov, 80.0f, 1e-4f);

    nlohmann::json bad = track;
    bad["interpolation"] = "bezier";
    EXPECT_FALSE(cameraTrackToPath(bad, &path, &err));
    bad = track;
    bad["keyframes"][1]["fov"] = 0;
    ASSERT_TRUE(cameraTrackToPath(bad, &path, &err));
    EXPECT_FALSE(parsePath(path, &def, &err)) << "a zero fov is refused";
    EXPECT_NE(err.find("fov"), std::string::npos) << err;
}

// Feedback 2026-12-29 skytest: a running camera path held the camera through every orbit capture, with no way to
// release it. A paused path neither advances nor applies; resume continues from where it paused.
TEST(PathMotion, APausedPathNeitherAdvancesNorAppliesAndResumesWhereItPaused) {
    PathMotion m;
    int applies = 0;
    m.setApply([&](const PathTarget&, const PathPose&, std::string*) { ++applies; return true; });
    std::string err;
    nlohmann::json a = straight("prop:cart", 10.0f);
    a["id"] = "ride";
    ASSERT_TRUE(m.start(a, &err)) << err;
    m.tick(2.0f);
    EXPECT_FLOAT_EQ(m.status()[0]["elapsed"].get<float>(), 2.0f);
    EXPECT_EQ(m.setPaused("*", true), std::vector<std::string>{"ride"});
    EXPECT_TRUE(m.setPaused("ride", true).empty()) << "already paused: nothing changes";
    const int before = applies;
    m.tick(3.0f);
    EXPECT_EQ(applies, before) << "a paused path does not hold its target";
    EXPECT_FLOAT_EQ(m.status()[0]["elapsed"].get<float>(), 2.0f);
    EXPECT_TRUE(m.status()[0]["paused"].get<bool>());
    EXPECT_EQ(m.setPaused("ride", false), std::vector<std::string>{"ride"});
    m.tick(1.0f);
    EXPECT_GT(applies, before);
    EXPECT_FLOAT_EQ(m.status()[0]["elapsed"].get<float>(), 3.0f) << "continues from where it paused";
    EXPECT_TRUE(m.setPaused("nope", true).empty());
    // A host releases its authored-camera hold only for paths that move the camera.
    EXPECT_FALSE(m.drivesCamera({"ride"}));
    nlohmann::json cam = straight("camera", 10.0f);
    cam["id"] = "cam";
    ASSERT_TRUE(m.start(cam, &err)) << err;
    EXPECT_TRUE(m.drivesCamera({"cam"}));
    EXPECT_TRUE(m.drivesCamera({"ride", "cam"}));
}
