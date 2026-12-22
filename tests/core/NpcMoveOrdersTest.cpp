// NpcMoveOrders (trigger action walk_npc_to, feedback 2026-12-18 EndarSpire2): a finite move order walks an existing
// NPC to a point or a live entity on the normal nav stack, reports arrival / failure, and runs follow-up actions.
// Headless: real NPCManager + humanoid rig on a flat 32 x 32 floor.
#include <gtest/gtest.h>

#include "CubeWorldReads.h"
#include "core/AssetManager.h"
#include "core/CombatSystem.h"
#include "core/ChunkManager.h"
#include "core/EntityRegistry.h"
#include "core/NPCManager.h"
#include "core/HostActions.h"
#include "core/NpcMoveOrders.h"
#include "physics/PhysicsWorld.h"
#include "physics/VoxelDynamicsWorld.h"
#include "physics/VoxelOccupancyGrid.h"
#include "scene/NPCEntity.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <thread>
#include <vector>

using namespace Phyxel;
using namespace Phyxel::Core;
using nlohmann::json;

namespace {
struct Rig {
    Phyxel::Testing::CubeWorldReads terrain;
    ChunkManager cm;
    Phyxel::Physics::PhysicsWorld physics;
    EntityRegistry registry;
    NPCManager npcs;
    NpcMoveOrders orders;
    std::vector<std::pair<std::string, json>> events;
    std::vector<std::pair<json, std::string>> ran;
    // The collision the characters stand on (world reads feed the nav grid; this feeds the body). Without it every
    // NPC fell through the floor - arrival only checked X/Z, so the old tests passed with NPCs hundreds of m down.
    Phyxel::Physics::VoxelOccupancyGrid grid;

    // A solid 1 m cube in both the world reads (nav) and the collision grid. Call before install()/buildNavGrid.
    void solid(glm::ivec3 c) {
        terrain.addCube(c);
        grid.setCube(c, true);
    }
    Rig() {
        cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
        grid.setChunkOrigin(glm::ivec3(0, 0, 0));
        for (int x = 0; x < 32; ++x)
            for (int z = 0; z < 32; ++z) solid(glm::ivec3(x, 15, z));
        terrain.install(cm);
        physics.initialize();
        physics.getVoxelWorld()->registerGrid(&grid);
        npcs.setChunkManager(&cm);
        npcs.setPhysicsWorld(&physics);
        npcs.setEntityRegistry(&registry);
        orders.setEmit([this](const std::string& t, const json& d) { events.push_back({t, d}); });
        orders.setRunActions([this](const json& a, const std::string& s) { ran.push_back({a, s}); });
    }
    ~Rig() { physics.getVoxelWorld()->unregisterGrid(&grid); }
    Scene::NPCEntity* spawn(const std::string& name, glm::vec3 at) {
        return npcs.spawnNPC(name, "resources/animated_characters/humanoid.anim", at, NPCBehaviorType::Idle);
    }
    void run(float seconds) {
        for (float t = 0; t < seconds; t += 1.0f / 30.0f) {
            npcs.update(1.0f / 30.0f);
            orders.tick(1.0f / 30.0f, &npcs);
        }
    }
    // Path searches run on a worker thread: under load the route can arrive after many simulated frames, so an
    // arrival test waits for the event (sim frames with a short sleep), capped by wall time, not a fixed frame count.
    bool runUntil(const std::string& event, int n, double wallSeconds = 30.0) {
        const auto t0 = std::chrono::steady_clock::now();
        while (count(event) < n) {
            if (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > wallSeconds) return false;
            run(1.0f / 30.0f);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }
    int count(const std::string& type) const {
        int n = 0;
        for (const auto& e : events) n += e.first == type;
        return n;
    }
};
float distXZ(glm::vec3 a, glm::vec3 b) { return glm::length(glm::vec2(a.x - b.x, a.z - b.z)); }
}  // namespace

TEST(NpcMoveOrders, WalksToAPointThenReportsAndRunsOnArriveOnce) {
    Rig r;
    auto* trask = r.spawn("Trask", {4.5f, 16.0f, 4.5f});
    ASSERT_NE(trask, nullptr);
    r.npcs.buildNavGrid();
    std::string err;
    ASSERT_TRUE(r.orders.start({{"npc", "Trask"}, {"to", {{"x", 14.5}, {"y", 16}, {"z", 4.5}}}, {"speed", "run"},
                                {"id", "beat1"}, {"timeout", 600}, {"on_arrive", {{{"type", "play_npc_animation"}, {"npc", "Trask"}}}}},
                               &r.npcs, &r.registry, &err)) << err;
    EXPECT_EQ(r.count("npc_move_started"), 1);
    ASSERT_TRUE(r.runUntil("npc_arrived", 1)) << "events: " << r.events.size();
    EXPECT_EQ(r.count("npc_arrived"), 1);
    EXPECT_EQ(r.count("npc_move_failed"), 0);
    EXPECT_LE(distXZ(trask->getPosition(), {14.5f, 16.0f, 4.5f}), 0.65f);
    ASSERT_EQ(r.ran.size(), 1u);   // on_arrive ran once, tagged with the order id
    EXPECT_EQ(r.ran[0].second, "walk_npc_to:beat1");
    EXPECT_EQ(r.orders.size(), 0u);
    // "hold" (default): it stays put afterwards
    const glm::vec3 at = trask->getPosition();
    r.run(2.0f);
    EXPECT_LT(distXZ(trask->getPosition(), at), 0.05f);
}

TEST(NpcMoveOrders, WalksToALiveEntityAndRestoresItsBehaviour) {
    Rig r;
    auto* a = r.spawn("Carth", {4.5f, 16.0f, 4.5f});
    auto* b = r.spawn("Bastila", {4.5f, 16.0f, 16.5f});
    ASSERT_TRUE(a && b);
    r.npcs.buildNavGrid();
    const std::string before = a->getBehavior()->getBehaviorName();
    std::string err;
    ASSERT_TRUE(r.orders.start({{"npc", "Carth"}, {"entity", "Bastila"}, {"radius", 1.5}, {"after", "restore"}, {"timeout", 600}},
                               &r.npcs, &r.registry, &err)) << err;   // a bare NPC name resolves to npc_Bastila
    EXPECT_EQ(a->getBehavior()->getBehaviorName(), "GoTo");
    ASSERT_TRUE(r.runUntil("npc_arrived", 1));
    EXPECT_LE(distXZ(a->getPosition(), b->getPosition()), 1.55f);
    EXPECT_EQ(a->getBehavior()->getBehaviorName(), before);   // its own behaviour is back
}

TEST(NpcMoveOrders, RefusalsChangeNothing) {
    Rig r;
    auto* a = r.spawn("Carth", {4.5f, 16.0f, 4.5f});
    ASSERT_NE(a, nullptr);
    const auto* beh = a->getBehavior();
    std::string err;
    auto refuse = [&](json j, const std::string& want) {
        err.clear();
        EXPECT_FALSE(r.orders.start(j, &r.npcs, &r.registry, &err));
        EXPECT_NE(err.find(want), std::string::npos) << err;
        EXPECT_EQ(a->getBehavior(), beh);
    };
    const json to = {{"x", 9}, {"y", 16}, {"z", 9}};
    refuse({{"npc", "Nobody"}, {"to", to}}, "no NPC 'Nobody'");
    refuse({{"npc", "Carth"}}, "exactly one of");
    refuse({{"npc", "Carth"}, {"to", to}, {"entity", "player"}}, "exactly one of");
    refuse({{"npc", "Carth"}, {"entity", "ghost"}}, "no entity 'ghost'");
    refuse({{"npc", "Carth"}, {"entity", "npc_Carth"}}, "cannot walk to itself");
    refuse({{"npc", "Carth"}, {"to", to}, {"speed", "sprint"}}, "\"speed\"");
    refuse({{"npc", "Carth"}, {"to", to}, {"radius", 0}}, "\"radius\"");
    refuse({{"npc", "Carth"}, {"to", to}, {"timeout", -1}}, "\"timeout\"");
    refuse({{"npc", "Carth"}, {"to", to}, {"after", "wander"}}, "\"after\"");
    refuse({{"npc", "Carth"}, {"to", {{"x", 1}}}}, "{x, y, z}");
    EXPECT_TRUE(r.events.empty());
}

TEST(NpcMoveOrders, TimeoutFailsRunsOnFailAndStopsTheWalk) {
    Rig r;
    auto* a = r.spawn("Carth", {4.5f, 16.0f, 4.5f});
    r.npcs.buildNavGrid();
    std::string err;
    ASSERT_TRUE(r.orders.start({{"npc", "Carth"}, {"to", {{"x", 28.5}, {"y", 16}, {"z", 28.5}}}, {"timeout", 0.5},
                                {"on_fail", {{{"type", "show_subtitle"}, {"text", "lost"}}}}},
                               &r.npcs, &r.registry, &err)) << err;
    r.run(1.0f);
    ASSERT_EQ(r.count("npc_move_failed"), 1);
    const auto& f = *std::find_if(r.events.begin(), r.events.end(),
                                  [](const auto& e) { return e.first == "npc_move_failed"; });
    EXPECT_NE(f.second.value("reason", std::string()).find("timed out"), std::string::npos) << f.second.dump();
    ASSERT_EQ(r.ran.size(), 1u);
    const glm::vec3 at = a->getPosition();
    r.run(1.0f);
    EXPECT_LT(distXZ(a->getPosition(), at), 0.1f);   // it stopped
}

TEST(NpcMoveOrders, ANewOrderReplacesTheOldAndStopCancels) {
    Rig r;
    auto* a = r.spawn("Carth", {4.5f, 16.0f, 4.5f});
    r.npcs.buildNavGrid();
    std::string err;
    ASSERT_TRUE(r.orders.start({{"npc", "Carth"}, {"id", "first"}, {"to", {{"x", 20.5}, {"y", 16}, {"z", 4.5}}},
                                {"after", "restore"}},
                               &r.npcs, &r.registry, &err));
    ASSERT_TRUE(r.orders.start({{"npc", "Carth"}, {"id", "second"}, {"to", {{"x", 4.5}, {"y", 16}, {"z", 20.5}}},
                                {"after", "restore"}},
                               &r.npcs, &r.registry, &err));
    EXPECT_EQ(r.count("npc_move_cancelled"), 1);
    EXPECT_EQ(r.orders.size(), 1u);
    EXPECT_EQ(r.orders.status(&r.npcs)["orders"][0].value("id", std::string()), "second");
    ASSERT_TRUE(r.orders.stop("second", &r.npcs));
    EXPECT_EQ(r.count("npc_move_cancelled"), 2);
    EXPECT_EQ(a->getBehavior()->getBehaviorName(), "Idle");   // the ORIGINAL behaviour, kept across the replacement
    EXPECT_FALSE(r.orders.stop("second", &r.npcs));
}

// Feedback 2026-12-17 (skytest cart): set_npc_position's "yaw" -- and so every NPC path rider -- only set the
// NPCEntity's own rotation field, never the body's facing, so a horse led along a road kept facing its spawn
// direction. The body turns now, and stays turned through updates.
TEST(NpcMoveOrders, SetNpcPositionYawTurnsTheBody) {
    Rig r;
    auto* npc = r.spawn("Horse", {10.5f, 16.0f, 10.5f});
    ASSERT_TRUE(npc && npc->getAnimatedCharacter());
    std::string err;
    ASSERT_TRUE(HostActions::setNpcPosition(
        {{"name", "Horse"}, {"position", {{"x", 12.5}, {"y", 16.0}, {"z", 10.5}}}, {"yaw", 90.0}, {"suspend_behavior", true}},
        &r.npcs, &err)) << err;
    r.run(0.5f);
    const glm::vec3 fwd = npc->getAnimatedCharacter()->getForwardDirection();
    EXPECT_NEAR(fwd.x, 1.0f, 1e-3f) << "yaw 90 faces +X";
    EXPECT_NEAR(fwd.z, 0.0f, 1e-3f);
}

// Feedback 2026-12-16 (skeletal import): an imported rig lives in the PROJECT's resources/animated_characters, and an
// NPC names it by the same project-relative path as the engine's own rigs. It loaded only from the engine's folder.
TEST(NpcMoveOrders, AProjectRelativeAnimFileLoadsTheProjectsRig) {
    namespace fs = std::filesystem;
    const fs::path proj = fs::temp_directory_path() / "phyxel_project_anim_test";
    fs::create_directories(proj / "resources" / "animated_characters");
    fs::copy_file("resources/animated_characters/horse_meshy.anim",
                  proj / "resources" / "animated_characters" / "proj_only_steed.anim",
                  fs::copy_options::overwrite_existing);
    ASSERT_FALSE(fs::exists("resources/animated_characters/proj_only_steed.anim")) << "must exist only in the project";
    auto& am = Core::AssetManager::instance();
    am.setProjectDir(proj.string());
    Rig r;
    auto* npc = r.npcs.spawnNPC("Steed", "resources/animated_characters/proj_only_steed.anim", {10.5f, 16.0f, 10.5f},
                                NPCBehaviorType::Idle);
    am.setProjectDir("");
    ASSERT_TRUE(npc && npc->getAnimatedCharacter());
    EXPECT_GT(npc->getAnimatedCharacter()->getSkeleton().bones.size(), 20u) << "the project's horse rig (27 bones)";
    const auto clips = npc->getAnimatedCharacter()->getAnimationNames();
    EXPECT_NE(std::find(clips.begin(), clips.end(), "walk"), clips.end());
    fs::remove_all(proj);
}

// Feedback 2026-12-19 (EndarSpire2): return-to-mark choreography. "to": "start" walks the NPC back to where it was
// spawned; out-and-back three times must land every time (the report: one success, then two 20 s timeouts).
TEST(NpcMoveOrders, ToStartReturnsToTheSpawnPointEveryCycle) {
    Rig r;
    const glm::vec3 home{6.5f, 16.0f, 6.5f};
    auto* bastila = r.spawn("Bastila", home);
    ASSERT_NE(bastila, nullptr);
    EXPECT_EQ(bastila->getSpawnPosition(), home);
    r.npcs.buildNavGrid();
    for (int cycle = 0; cycle < 3; ++cycle) {
        std::string err;
        ASSERT_TRUE(r.orders.start({{"npc", "Bastila"}, {"to", {{"x", 20.5}, {"y", 16}, {"z", 12.5}}},
                                    {"speed", 1.7}, {"radius", 1.0}, {"timeout", 600}},
                                   &r.npcs, &r.registry, &err)) << err;
        ASSERT_TRUE(r.runUntil("npc_arrived", 2 * cycle + 1)) << "outbound " << cycle;
        ASSERT_TRUE(r.orders.start({{"npc", "Bastila"}, {"to", "start"}, {"speed", 1.7}, {"radius", 1.0},
                                    {"timeout", 600}},
                                   &r.npcs, &r.registry, &err)) << err;
        const bool back = r.runUntil("npc_arrived", 2 * cycle + 2);
        if (!back) {
            std::string ev;
            for (const auto& e : r.events) ev += e.first + " " + e.second.dump() + "\n";
            const glm::vec3 p = bastila->getPosition();
            ADD_FAILURE() << "return " << cycle << " at (" << p.x << "," << p.y << "," << p.z << ")\n"
                          << r.orders.status(&r.npcs).dump() << "\n" << ev;
            return;
        }
        EXPECT_LE(distXZ(bastila->getPosition(), home), 1.05f) << "cycle " << cycle;
        EXPECT_NEAR(bastila->getPosition().y, 16.0f, 0.5f) << "standing on the floor, cycle " << cycle;
    }
    EXPECT_EQ(r.count("npc_move_failed"), 0);
    std::string err;
    EXPECT_FALSE(r.orders.start({{"npc", "Bastila"}, {"to", "home"}}, &r.npcs, &r.registry, &err));
    EXPECT_NE(err.find("\"start\""), std::string::npos) << err;
}

// A walk into something it cannot pass fails as "blocked" (with where it stopped) once it makes no progress for
// kBlockedSeconds, instead of pressing into the obstruction until the timeout. No nav grid: the direct line runs
// into a wall.
TEST(NpcMoveOrders, AWalkThatStopsMakingProgressFailsAsBlocked) {
    Rig r;
    for (int y = 16; y <= 18; ++y)
        for (int z = 0; z < 32; ++z) r.solid(glm::ivec3(10, y, z));
    r.terrain.install(r.cm);
    auto* npc = r.spawn("Carth", {5.5f, 16.0f, 5.5f});
    ASSERT_NE(npc, nullptr);
    std::string err;
    ASSERT_TRUE(r.orders.start({{"npc", "Carth"}, {"to", {{"x", 14.5}, {"y", 16}, {"z", 5.5}}}, {"timeout", 600}},
                               &r.npcs, &r.registry, &err)) << err;
    r.run(NpcMoveOrders::kBlockedSeconds + 6.0f);
    {
        const glm::vec3 p = npc->getPosition();
        std::string ev;
        for (const auto& e : r.events) ev += e.first + " " + e.second.dump() + "\n";
        ASSERT_EQ(r.count("npc_move_failed"), 1) << "at (" << p.x << "," << p.y << "," << p.z << ")\n"
                                                 << r.orders.status(&r.npcs).dump() << "\n" << ev;
    }
    const auto& f = *std::find_if(r.events.begin(), r.events.end(),
                                  [](const auto& e) { return e.first == "npc_move_failed"; });
    EXPECT_TRUE(f.second.value("blocked", false)) << f.second.dump();
    EXPECT_NE(f.second.value("reason", std::string()).find("blocked"), std::string::npos) << f.second.dump();
    EXPECT_LT(f.second.value("elapsed", 999.0f), 30.0f) << "fails long before the 600 s timeout";
    EXPECT_LT(f.second["position"]["x"].get<float>(), 10.0f) << "it stopped on its side of the wall";
}

// Feedback 2026-12-20 (EndarSpire2 + live rig): a goal off its column's centre (authored markers are arbitrary points,
// e.g. a cell corner) was never reached: the route ends at the column centre with a 0.5 m arrival, the order wants
// 0.6 m from the exact goal, and the NPC stood a cell short until "blocked". The order arrives within its radius.
TEST(NpcMoveOrders, AGoalOffItsColumnsCentreIsReachedWithinTheRadius) {
    Rig r;
    auto* npc = r.spawn("Walker", {4.5f, 16.0f, 4.5f});
    ASSERT_NE(npc, nullptr);
    r.npcs.buildNavGrid();
    for (const glm::vec3 goal : {glm::vec3(12.0f, 16.0f, 9.0f), glm::vec3(4.02f, 16.0f, 3.01f),
                                 glm::vec3(14.9f, 16.0f, 14.1f)}) {
        std::string err;
        const int before = r.count("npc_arrived");
        ASSERT_TRUE(r.orders.start({{"npc", "Walker"}, {"to", {{"x", goal.x}, {"y", goal.y}, {"z", goal.z}}},
                                    {"speed", 1.7}, {"radius", 0.6}, {"timeout", 30}},
                                   &r.npcs, &r.registry, &err)) << err;
        ASSERT_TRUE(r.runUntil("npc_arrived", before + 1, 20.0))
            << "goal (" << goal.x << ", " << goal.z << "): stopped at (" << npc->getPosition().x << ", "
            << npc->getPosition().z << "), failed " << r.count("npc_move_failed");
        EXPECT_LE(distXZ(npc->getPosition(), goal), 0.6f);
    }
    EXPECT_EQ(r.count("npc_move_failed"), 0);
}

// Combat knockback is a shove that settles, not a walk order (feedback 2026-12-21): a knocked-back idle NPC used to take
// the knockback as its walking velocity, which also set its walk input, and with no behaviour writing input again it
// walked away at ~2 m/s for good (30 m and counting in the live repro). It must slide a little and stop.
TEST(NpcMoveOrders, CombatKnockbackOnAnIdleNpcSettlesInsteadOfWalkingAway) {
    Rig r;
    auto* dummy = r.spawn("Dummy", glm::vec3(16.0f, 16.0f, 16.0f));
    ASSERT_NE(dummy, nullptr);
    dummy->getHealthComponent()->setMaxHealth(100.0f);
    dummy->getHealthComponent()->setHealth(100.0f);
    r.run(1.5f);                                   // stand on the floor
    const glm::vec3 before = dummy->getPosition();

    CombatSystem combat;
    combat.applyDamage(dummy, "npc_Dummy", 8.0f, "player", DamageType::Physical, glm::vec3(0.0f, 0.6f, 2.0f));
    r.run(2.0f);
    const glm::vec3 mid = dummy->getPosition();
    r.run(3.0f);
    const glm::vec3 after = dummy->getPosition();

    EXPECT_GT(distXZ(before, mid), 0.05f) << "the hit still shoves the body";
    EXPECT_LT(distXZ(before, after), 1.0f) << "it slid " << distXZ(before, after) << " m: it kept walking";
    EXPECT_LT(distXZ(mid, after), 0.02f) << "still moving 2 s after the hit";
    EXPECT_NEAR(after.y, 16.0f, 0.5f) << "standing on the floor";
}
