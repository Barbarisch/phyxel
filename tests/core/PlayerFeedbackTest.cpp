#include <gtest/gtest.h>

#include "core/PlayerFeedback.h"

using namespace Phyxel::Core;

namespace {
PlayerFeedback::Resolve at(glm::vec3* where, bool* alive) {
    return [where, alive](const std::string& id, glm::vec3& out) {
        if (id != "player" || !*alive) return false;
        out = *where;
        return true;
    };
}
}  // namespace

TEST(PlayerFeedbackTest, ShakeDecaysToZeroIsDeterministicAndReportsRumbleAsRecordedOnly) {
    PlayerFeedback a, b;
    PlayerFeedback::Events ev;
    std::string err;
    const nlohmann::json shake = {{"type", "camera_shake"}, {"intensity", 0.8}, {"duration", 0.5},
                                  {"rumble", {{"low", 0.6}, {"high", 0.3}}}};
    ASSERT_TRUE(a.start(shake, nullptr, &ev, &err)) << err;
    ASSERT_TRUE(b.start(shake, nullptr, nullptr, &err));
    ASSERT_EQ(ev.size(), 1u);
    EXPECT_EQ(ev[0].first, "player_feedback_started");
    EXPECT_FALSE(ev[0].second["rumble"]["device"].get<bool>());

    float maxMetres = 0.0f;
    for (int i = 0; i < 20; ++i) {
        a.tick(0.02f, nullptr, nullptr, &ev);
        b.tick(0.02f, nullptr, nullptr, nullptr);
        glm::vec3 pa, pb; float ya, yb, qa, qb;
        a.shake(&pa, &ya, &qa);
        b.shake(&pb, &yb, &qb);
        EXPECT_EQ(pa, pb);   // same inputs, same shake
        EXPECT_LE(glm::length(pa), PlayerFeedback::kMaxShakeMetres * 1.8f);
        EXPECT_LE(std::abs(ya), PlayerFeedback::kMaxShakeDegrees);
        maxMetres = std::max(maxMetres, glm::length(pa));
    }
    EXPECT_GT(maxMetres, 0.01f);   // it actually shook
    a.tick(0.2f, nullptr, nullptr, &ev);
    glm::vec3 p; float y, q;
    a.shake(&p, &y, &q);
    EXPECT_EQ(p, glm::vec3(0.0f));
    EXPECT_EQ(ev.back().first, "player_feedback_ended");
    EXPECT_EQ(ev.back().second["reason"], "done");
}

TEST(PlayerFeedbackTest, RefusesBadShakesWithAReason) {
    PlayerFeedback f;
    std::string err;
    EXPECT_FALSE(f.start({{"type", "camera_shake"}, {"intensity", 2}, {"duration", 1}}, nullptr, nullptr, &err));
    EXPECT_NE(err.find("intensity"), std::string::npos);
    EXPECT_FALSE(f.start({{"type", "camera_shake"}, {"intensity", 0.5}}, nullptr, nullptr, &err));
    EXPECT_NE(err.find("duration"), std::string::npos);
    EXPECT_FALSE(f.start({{"type", "camera_shake"}, {"intensity", 0.5}, {"duration", 1}, {"rumble", {{"low", 3}}}},
                         nullptr, nullptr, &err));
    EXPECT_NE(err.find("rumble"), std::string::npos);
}

TEST(PlayerFeedbackTest, AttachedEffectFollowsTheActorAndEndsWhenItIsGone) {
    PlayerFeedback f;
    glm::vec3 where(1, 2, 3);
    bool alive = true;
    auto resolve = at(&where, &alive);
    std::string err;
    PlayerFeedback::Events ev;
    EXPECT_FALSE(f.start({{"type", "attach_effect"}, {"effect", "sparks"}, {"to", "nobody"}, {"duration", 1}}, resolve,
                         nullptr, &err));
    EXPECT_NE(err.find("nobody"), std::string::npos) << err;
    EXPECT_FALSE(f.start({{"type", "attach_effect"}, {"effect", "no_such_fx"}, {"to", "player"}, {"duration", 1}}, resolve,
                         nullptr, &err));
    EXPECT_NE(err.find("unknown effect"), std::string::npos) << err;

    ASSERT_TRUE(f.start({{"type", "attach_effect"}, {"effect", "sparks"}, {"to", "player"}, {"duration", 1.0},
                         {"interval", 0.1}}, resolve, &ev, &err)) << err;
    for (int i = 0; i < 5; ++i) f.tick(0.1f, resolve, nullptr, &ev);   // half way: ~5 bursts so far
    const auto st = f.state();
    ASSERT_EQ(st["attached_effects"].size(), 1u);
    EXPECT_GE(st["attached_effects"][0]["bursts"].get<int>(), 5);
    alive = false;
    f.tick(0.1f, resolve, nullptr, &ev);
    EXPECT_EQ(f.state()["attached_effects"].size(), 0u);
    EXPECT_EQ(ev.back().second["reason"], "target gone");
}
