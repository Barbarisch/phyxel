// AmbientEmitters (game.json "ambient_emitters", feedback 2026-12-18 EndarSpire2): authored positional sound
// sources -- deterministic schedule and choices, range gating, continuous beds, validation.
#include "core/AmbientEmitters.h"
#include <gtest/gtest.h>
#include <set>

using namespace Phyxel::Core;
using json = nlohmann::json;

namespace {
struct Rec {
    struct P { std::string file; glm::vec3 pos; float vol, pitch, minD, maxD; };
    std::vector<P> shots;
    int loopsStarted = 0, loopsStopped = 0, nextLoop = 1;
};
void wire(AmbientEmitters& a, Rec& r) {
    a.setPlayer(
        [&r](const std::string& f, const glm::vec3& p, const std::string&, float v, float pi, float mn, float mx) {
            r.shots.push_back({f, p, v, pi, mn, mx});
            return true;
        },
        [&r](const std::string&, const glm::vec3&, const std::string&, float, float, float, float) {
            ++r.loopsStarted;
            return r.nextLoop++;
        },
        [&r](int) { ++r.loopsStopped; });
}
json hum(const json& extra = json::object()) {
    json e = {{"id", "drip"}, {"sounds", {"a.wav", "b.wav", "c.wav"}}, {"position", {{"x", 0}, {"y", 0}, {"z", 0}}},
              {"spread", {{"x", 2}, {"y", 0}, {"z", 2}}}, {"interval", 2.0}, {"interval_variation", 1.0},
              {"volume", 0.8}, {"volume_variation", 0.2}, {"pitch_variation", 0.1},
              {"min_distance", 2}, {"max_distance", 20}, {"seed", 7}};
    for (auto& [k, v] : extra.items()) e[k] = v;
    return json::array({e});
}
void run(AmbientEmitters& a, float seconds, const glm::vec3& listener) {
    for (float t = 0; t < seconds; t += 0.05f) a.update(0.05f, listener);
}
} // namespace

TEST(AmbientEmitters, ScheduleAndChoicesAreAPureFunctionOfTheDefinition) {
    Rec r1, r2;
    AmbientEmitters a, b;
    wire(a, r1);
    wire(b, r2);
    ASSERT_EQ(a.load(hum()), "");
    ASSERT_EQ(b.load(hum()), "");
    run(a, 60, glm::vec3(1, 0, 1));
    // the same definition updated with a different frame step plays the same sequence
    for (float t = 0; t < 60; t += 0.0125f) b.update(0.0125f, glm::vec3(1, 0, 1));
    ASSERT_GT(r1.shots.size(), 15u);   // ~60 s / 2 s
    ASSERT_EQ(r1.shots.size(), r2.shots.size());
    for (size_t i = 0; i < r1.shots.size(); ++i) {
        EXPECT_EQ(r1.shots[i].file, r2.shots[i].file) << i;
        EXPECT_FLOAT_EQ(r1.shots[i].pos.x, r2.shots[i].pos.x) << i;
        EXPECT_FLOAT_EQ(r1.shots[i].vol, r2.shots[i].vol) << i;
    }
    // reset replays it from the start
    Rec r3;
    wire(a, r3);
    a.reset();
    run(a, 60, glm::vec3(1, 0, 1));
    ASSERT_EQ(r3.shots.size(), r1.shots.size());
    EXPECT_EQ(r3.shots[0].file, r1.shots[0].file);
    // a different seed gives a different sequence
    Rec r4;
    AmbientEmitters c;
    wire(c, r4);
    ASSERT_EQ(c.load(hum({{"seed", 8}})), "");
    run(c, 60, glm::vec3(1, 0, 1));
    bool differs = r4.shots.size() != r1.shots.size();
    for (size_t i = 0; !differs && i < r1.shots.size(); ++i) differs = r4.shots[i].file != r1.shots[i].file;
    EXPECT_TRUE(differs);
}

TEST(AmbientEmitters, VariationStaysInsideItsAuthoredRanges) {
    Rec r;
    AmbientEmitters a;
    wire(a, r);
    ASSERT_EQ(a.load(hum()), "");
    run(a, 400, glm::vec3(0));
    ASSERT_GT(r.shots.size(), 150u);
    std::set<std::string> files;
    for (const auto& s : r.shots) {
        files.insert(s.file);
        EXPECT_LE(std::abs(s.pos.x), 2.0f);
        EXPECT_EQ(s.pos.y, 0.0f);
        EXPECT_LE(std::abs(s.pos.z), 2.0f);
        EXPECT_GE(s.vol, 0.6f - 1e-5f);
        EXPECT_LE(s.vol, 1.0f + 1e-5f);
        EXPECT_GE(s.pitch, 0.9f - 1e-5f);
        EXPECT_LE(s.pitch, 1.1f + 1e-5f);
        EXPECT_FLOAT_EQ(s.minD, 2.0f);
        EXPECT_FLOAT_EQ(s.maxD, 20.0f);
    }
    EXPECT_EQ(files.size(), 3u);   // every sound gets picked
    // intervals: 400 s at 2 +/- 1 s -> between 133 and 400 shots
    EXPECT_LE(r.shots.size(), 401u);
    EXPECT_GE(r.shots.size(), 133u);
}

TEST(AmbientEmitters, BeyondMaxDistanceShotsAreCountedButNotPlayed) {
    Rec r;
    AmbientEmitters a;
    wire(a, r);
    ASSERT_EQ(a.load(hum()), "");
    run(a, 30, glm::vec3(100, 0, 0));
    EXPECT_TRUE(r.shots.empty());
    const auto* s = a.find("drip");
    ASSERT_NE(s, nullptr);
    EXPECT_GT(s->skipped, 5u);
    EXPECT_EQ(s->played, 0u);
    // walking in: they play
    run(a, 30, glm::vec3(1, 0, 0));
    EXPECT_GT(r.shots.size(), 5u);
}

TEST(AmbientEmitters, AContinuousBedStartsInRangeStopsOutsideAndNeverThrashes) {
    Rec r;
    AmbientEmitters a;
    wire(a, r);
    json e = json::array({{{"id", "hum"}, {"continuous", true}, {"sounds", {"hum.wav"}},
                           {"position", {{"x", 0}, {"y", 0}, {"z", 0}}}, {"max_distance", 10}}});
    ASSERT_EQ(a.load(e), "");
    run(a, 1, glm::vec3(50, 0, 0));
    EXPECT_EQ(r.loopsStarted, 0);
    run(a, 1, glm::vec3(5, 0, 0));
    EXPECT_EQ(r.loopsStarted, 1);
    // hovering at the edge (10.0..10.4 m: inside the 5 % band) does not restart it
    for (int i = 0; i < 100; ++i) a.update(0.05f, glm::vec3(10.0f + 0.004f * float(i % 100), 0, 0));
    EXPECT_EQ(r.loopsStarted, 1);
    EXPECT_EQ(r.loopsStopped, 0);
    run(a, 1, glm::vec3(30, 0, 0));
    EXPECT_EQ(r.loopsStopped, 1);
    // deactivated: not started even in range
    ASSERT_TRUE(a.setActive("hum", false));
    run(a, 1, glm::vec3(1, 0, 0));
    EXPECT_EQ(r.loopsStarted, 1);
    ASSERT_TRUE(a.setActive("hum", true));
    run(a, 1, glm::vec3(1, 0, 0));
    EXPECT_EQ(r.loopsStarted, 2);
}

TEST(AmbientEmitters, InactiveEmittersAreSilentAndResumeWithoutABacklog) {
    Rec r;
    AmbientEmitters a;
    wire(a, r);
    ASSERT_EQ(a.load(hum({{"active", false}})), "");
    run(a, 60, glm::vec3(0));
    EXPECT_TRUE(r.shots.empty());
    ASSERT_TRUE(a.setActive("drip", true));
    a.update(0.05f, glm::vec3(0));
    EXPECT_LE(r.shots.size(), 1u);   // not 30 shots at once
}

TEST(AmbientEmitters, ValidationNamesTheEntryAndLoadsNothing) {
    AmbientEmitters a;
    ASSERT_EQ(a.load(hum()), "");
    EXPECT_NE(a.load(json::array({{{"id", "x"}}})).find("ambient_emitters[0]"), std::string::npos);
    EXPECT_EQ(a.size(), 1u);   // the bad load kept the old set
    EXPECT_NE(AmbientEmitters::validate(hum({{"max_distance", 1}})).find("min_distance"), std::string::npos);
    EXPECT_NE(AmbientEmitters::validate(hum({{"interval_variation", 5}})).find("interval_variation"), std::string::npos);
    EXPECT_NE(AmbientEmitters::validate(hum({{"channel", "music"}})).find("channel"), std::string::npos);
    json dup = hum();
    dup.push_back(dup[0]);
    EXPECT_NE(AmbientEmitters::validate(dup).find("duplicate"), std::string::npos);
    // unresolvable sound
    a.setResolver([](const std::string& n) { return n == "a.wav" ? std::string("/x/a.wav") : std::string(); });
    EXPECT_NE(a.load(hum()).find("sound not found: b.wav"), std::string::npos);
    // empty / absent = none
    EXPECT_EQ(a.load(json()), "");
    EXPECT_EQ(a.size(), 0u);
}

TEST(AmbientEmitters, ApiListsStateAndRefusesBadCalls) {
    Rec r;
    AmbientEmitters a;
    wire(a, r);
    ASSERT_EQ(a.load(hum()), "");
    run(a, 10, glm::vec3(0));
    json l = a.api("ambient_emitters", {});
    ASSERT_EQ(l["count"], 1);
    const json& e = l["emitters"][0];
    EXPECT_EQ(e["id"], "drip");
    EXPECT_GT(e["played"].get<int>(), 0);
    EXPECT_TRUE(e.contains("last"));
    EXPECT_TRUE(e.contains("next_in"));
    // first_shots: the opening sequence, identical after a reset whatever the listener did
    const json first = e["first_shots"];
    ASSERT_GE(first.size(), 3u);
    a.reset();
    run(a, 10, glm::vec3(500, 0, 0));   // out of range this time: same sounds/positions/times, played=false
    const json again = a.api("ambient_emitters", {})["emitters"][0]["first_shots"];
    ASSERT_EQ(again.size(), first.size());
    for (size_t i = 0; i < first.size(); ++i) {
        EXPECT_EQ(again[i]["sound"], first[i]["sound"]);
        EXPECT_EQ(again[i]["position"], first[i]["position"]);
        EXPECT_EQ(again[i]["time"], first[i]["time"]);
        EXPECT_FALSE(again[i]["played"].get<bool>());
    }
    EXPECT_FALSE(a.api("ambient_emitters/set_active", {{"id", "nope"}, {"active", true}})["success"].get<bool>());
    EXPECT_FALSE(a.api("ambient_emitters/set_active", {{"id", "drip"}})["success"].get<bool>());
    EXPECT_TRUE(a.api("ambient_emitters/set_active", {{"id", "drip"}, {"active", false}})["success"].get<bool>());
    EXPECT_FALSE(a.api("ambient_emitters", {})["emitters"][0]["active"].get<bool>());
}

// feedback 2026-12-18 EndarSpire2: unknown keys were ignored (a millisecond-style key defaulted silently)
TEST(AmbientEmitters, UnknownOrMistypedKeysAreRefusedWithTheKnownList) {
    AmbientEmitters a;
    std::string e = a.load(hum({{"interval_ms", 2000}}));
    EXPECT_NE(e.find("unknown key 'interval_ms'"), std::string::npos) << e;
    EXPECT_NE(e.find("times are seconds"), std::string::npos) << e;
    EXPECT_NE(e.find("interval_variation"), std::string::npos) << e;   // the known list
    e = a.load(hum({{"interval", "2"}}));
    EXPECT_NE(e.find("interval must be a number"), std::string::npos) << e;
    e = a.load(hum({{"positional", 0}}));
    EXPECT_NE(e.find("positional must be true or false"), std::string::npos) << e;
    EXPECT_TRUE(a.list().value("emitters", json::array()).empty());   // nothing loaded
}

TEST(AmbientEmitters, AContinuousLoopNeedsNoInterval) {
    Rec r;
    AmbientEmitters a;
    wire(a, r);
    json e = hum({{"continuous", true}, {"interval", 0}, {"interval_variation", 0}});
    ASSERT_EQ(a.load(e), "");
    json f = hum({{"continuous", true}});
    f[0].erase("interval");
    f[0].erase("interval_variation");
    ASSERT_EQ(a.load(f), "");
    run(a, 1, glm::vec3(1, 0, 1));
    EXPECT_EQ(r.loopsStarted, 1);
}

TEST(AmbientEmitters, NonPositionalAndListOrderAndPriority) {
    Rec r;
    AmbientEmitters a;
    wire(a, r);
    ASSERT_EQ(a.load(hum({{"positional", false}, {"random_selection", false}, {"priority", 21}})), "");
    run(a, 30, glm::vec3(1, 0, 1));
    ASSERT_GE(r.shots.size(), 6u);
    const char* order[] = {"a.wav", "b.wav", "c.wav"};
    for (size_t i = 0; i < r.shots.size(); ++i) {
        EXPECT_EQ(r.shots[i].file, order[i % 3]) << i;   // list order, wrapping
        EXPECT_GE(r.shots[i].minD, 0.99f * 20.0f) << i;   // no falloff inside max_distance
        EXPECT_FLOAT_EQ(r.shots[i].maxD, 20.0f);
    }
    const json l = a.list()["emitters"][0];
    EXPECT_EQ(l.value("priority", -1), 21);
    EXPECT_FALSE(l.value("positional", true));
    EXPECT_FALSE(l.value("random_selection", true));
    // the default stays positional and random
    Rec r2;
    AmbientEmitters b;
    wire(b, r2);
    ASSERT_EQ(b.load(hum()), "");
    run(b, 30, glm::vec3(1, 0, 1));
    ASSERT_FALSE(r2.shots.empty());
    EXPECT_FLOAT_EQ(r2.shots[0].minD, 2.0f);
}
