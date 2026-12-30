#include <gtest/gtest.h>
#include "core/SceneDefinition.h"
#include "core/SceneManager.h"
#include "core/GameDefinitionLoader.h"
#include <nlohmann/json.hpp>

using namespace Phyxel::Core;
using json = nlohmann::json;

// ============================================================================
// SceneDefinition Tests
// ============================================================================

TEST(SceneDefinitionTest, FromJsonBasic) {
    json j = {
        {"id", "overworld"},
        {"name", "The Overworld"},
        {"worldDatabase", "overworld.db"},
        {"description", "Main game area"},
        {"world", {{"type", "Perlin"}, {"seed", 42}}}
    };

    auto scene = SceneDefinition::fromJson(j);
    EXPECT_EQ(scene.id, "overworld");
    EXPECT_EQ(scene.name, "The Overworld");
    EXPECT_EQ(scene.worldDatabase, "overworld.db");
    EXPECT_EQ(scene.description, "Main game area");
    // The definition should contain "world" but not "id", "name", etc.
    EXPECT_TRUE(scene.definition.contains("world"));
    EXPECT_FALSE(scene.definition.contains("id"));
    EXPECT_FALSE(scene.definition.contains("name"));
    EXPECT_FALSE(scene.definition.contains("worldDatabase"));
}

TEST(SceneDefinitionTest, FromJsonDefaultName) {
    json j = {{"id", "dungeon"}};
    auto scene = SceneDefinition::fromJson(j);
    EXPECT_EQ(scene.id, "dungeon");
    EXPECT_EQ(scene.name, "dungeon"); // defaults to id
}

TEST(SceneDefinitionTest, ToJsonRoundTrip) {
    json j = {
        {"id", "cave"},
        {"name", "Dark Cave"},
        {"worldDatabase", "cave.db"},
        {"onEnterScript", "scripts/enter_cave.py"},
        {"transitionStyle", "fade"},
        {"world", {{"type", "Caves"}}}
    };

    auto scene = SceneDefinition::fromJson(j);
    json out = scene.toJson();

    EXPECT_EQ(out["id"], "cave");
    EXPECT_EQ(out["name"], "Dark Cave");
    EXPECT_EQ(out["worldDatabase"], "cave.db");
    EXPECT_EQ(out["onEnterScript"], "scripts/enter_cave.py");
    EXPECT_EQ(out["transitionStyle"], "fade");
    EXPECT_TRUE(out.contains("world"));
    EXPECT_EQ(out["world"]["type"], "Caves");
}

TEST(SceneDefinitionTest, TransitionStyleParsing) {
    json j1 = {{"id", "a"}, {"transitionStyle", "cut"}};
    EXPECT_EQ(SceneDefinition::fromJson(j1).transitionStyle, SceneTransitionStyle::Cut);

    json j2 = {{"id", "b"}, {"transitionStyle", "fade"}};
    EXPECT_EQ(SceneDefinition::fromJson(j2).transitionStyle, SceneTransitionStyle::Fade);

    json j3 = {{"id", "c"}, {"transitionStyle", "loading_screen"}};
    EXPECT_EQ(SceneDefinition::fromJson(j3).transitionStyle, SceneTransitionStyle::LoadingScreen);

    // Default
    json j4 = {{"id", "d"}};
    EXPECT_EQ(SceneDefinition::fromJson(j4).transitionStyle, SceneTransitionStyle::LoadingScreen);
}

// ============================================================================
// SceneManifest Tests
// ============================================================================

TEST(SceneManifestTest, IsMultiScene) {
    json single = {{"world", {{"type", "Flat"}}}, {"player", {{"type", "animated"}}}};
    EXPECT_FALSE(SceneManifest::isMultiScene(single));

    json multi = {
        {"startScene", "a"},
        {"scenes", json::array({
            {{"id", "a"}},
            {{"id", "b"}}
        })}
    };
    EXPECT_TRUE(SceneManifest::isMultiScene(multi));

    // Empty scenes array still counts as multi-scene format
    json emptyScenes = {{"scenes", json::array()}};
    EXPECT_TRUE(SceneManifest::isMultiScene(emptyScenes));
}

TEST(SceneManifestTest, FromJsonBasic) {
    json j = {
        {"startScene", "overworld"},
        {"playerDefaults", {{"type", "animated"}}},
        {"scenes", json::array({
            {{"id", "overworld"}, {"name", "The Overworld"}, {"worldDatabase", "overworld.db"}},
            {{"id", "dungeon"}, {"name", "The Dungeon"}, {"worldDatabase", "dungeon.db"}}
        })}
    };

    auto manifest = SceneManifest::fromJson(j);
    EXPECT_EQ(manifest.startScene, "overworld");
    EXPECT_EQ(manifest.scenes.size(), 2u);
    EXPECT_EQ(manifest.scenes[0].id, "overworld");
    EXPECT_EQ(manifest.scenes[1].id, "dungeon");
    EXPECT_EQ(manifest.playerDefaults["type"], "animated");
}

TEST(SceneManifestTest, DefaultStartSceneToFirst) {
    json j = {
        {"scenes", json::array({
            {{"id", "level1"}},
            {{"id", "level2"}}
        })}
    };

    auto manifest = SceneManifest::fromJson(j);
    EXPECT_EQ(manifest.startScene, "level1");
}

TEST(SceneManifestTest, FindScene) {
    json j = {
        {"scenes", json::array({
            {{"id", "a"}, {"name", "Scene A"}},
            {{"id", "b"}, {"name", "Scene B"}}
        })}
    };

    auto manifest = SceneManifest::fromJson(j);
    EXPECT_NE(manifest.findScene("a"), nullptr);
    EXPECT_EQ(manifest.findScene("a")->name, "Scene A");
    EXPECT_NE(manifest.findScene("b"), nullptr);
    EXPECT_EQ(manifest.findScene("c"), nullptr);
}

TEST(SceneManifestTest, ToJsonRoundTrip) {
    json j = {
        {"startScene", "forest"},
        {"playerDefaults", {{"type", "physics"}}},
        {"globalStory", {{"arcs", json::array()}}},
        {"scenes", json::array({
            {{"id", "forest"}, {"name", "The Forest"}, {"worldDatabase", "forest.db"},
             {"world", {{"type", "Perlin"}}}},
            {{"id", "castle"}, {"name", "The Castle"}, {"worldDatabase", "castle.db"}}
        })}
    };

    auto manifest = SceneManifest::fromJson(j);
    json out = manifest.toJson();

    EXPECT_EQ(out["startScene"], "forest");
    EXPECT_EQ(out["playerDefaults"]["type"], "physics");
    EXPECT_TRUE(out.contains("globalStory"));
    ASSERT_EQ(out["scenes"].size(), 2u);
    EXPECT_EQ(out["scenes"][0]["id"], "forest");
    EXPECT_EQ(out["scenes"][1]["id"], "castle");
}

// ============================================================================
// SceneManager Tests
// ============================================================================

class SceneManagerTest : public ::testing::Test {
protected:
    void SetUp() override {
        manager = std::make_unique<SceneManager>();

        json manifestJson = {
            {"startScene", "level1"},
            {"scenes", json::array({
                {{"id", "level1"}, {"name", "Level 1"}, {"worldDatabase", "level1.db"}},
                {{"id", "level2"}, {"name", "Level 2"}, {"worldDatabase", "level2.db"}},
                {{"id", "level3"}, {"name", "Level 3"}, {"worldDatabase", "level3.db"}}
            })}
        };
        manifest = SceneManifest::fromJson(manifestJson);
    }

    std::unique_ptr<SceneManager> manager;
    SceneManifest manifest;
};

TEST_F(SceneManagerTest, InitialState) {
    EXPECT_EQ(manager->getState(), SceneState::Idle);
    EXPECT_FALSE(manager->isTransitioning());
    EXPECT_TRUE(manager->getActiveSceneId().empty());
    EXPECT_EQ(manager->getActiveScene(), nullptr);
    EXPECT_FALSE(manager->hasManifest());
}

TEST_F(SceneManagerTest, LoadManifest) {
    manager->loadManifest(manifest);
    EXPECT_TRUE(manager->hasManifest());
    EXPECT_EQ(manager->getSceneIds().size(), 3u);
    EXPECT_NE(manager->findScene("level1"), nullptr);
    EXPECT_NE(manager->findScene("level2"), nullptr);
    EXPECT_NE(manager->findScene("level3"), nullptr);
    EXPECT_EQ(manager->findScene("nonexistent"), nullptr);
}

TEST_F(SceneManagerTest, TransitionToUnknownSceneFails) {
    manager->loadManifest(manifest);
    EXPECT_FALSE(manager->transitionTo("nonexistent"));
    EXPECT_EQ(manager->getState(), SceneState::Idle);
}

TEST_F(SceneManagerTest, TransitionToFirstScene) {
    manager->loadManifest(manifest);
    EXPECT_TRUE(manager->transitionTo("level1"));
    // No active scene yet, so goes straight to Loading
    EXPECT_EQ(manager->getState(), SceneState::Loading);
    EXPECT_TRUE(manager->isTransitioning());
}

TEST_F(SceneManagerTest, LoadStartScene) {
    manager->loadManifest(manifest);
    EXPECT_TRUE(manager->loadStartScene());
    EXPECT_EQ(manager->getState(), SceneState::Loading);
}

TEST_F(SceneManagerTest, AFailedLoadReportsItsReasonThroughTheCallbackAndTheLastResult) {
    // EndarSpire2 2026-12-27: an accepted transition whose load failed left the old scene up, silently.
    manager->loadManifest(manifest);
    SceneCallbacks cb;
    int failures = 0;
    SceneTransitionResult seen;
    cb.onTransitionFailed = [&](const SceneTransitionResult& r) { ++failures; seen = r; };
    manager->setCallbacks(cb);
    ASSERT_TRUE(manager->transitionTo("level1"));   // no subsystems configured: the load must fail
    for (int i = 0; i < 4 && manager->isTransitioning(); ++i) manager->update(0.016f);
    EXPECT_FALSE(manager->isTransitioning());
    EXPECT_EQ(failures, 1);
    EXPECT_EQ(seen.toScene, "level1");
    EXPECT_FALSE(seen.success);
    EXPECT_FALSE(seen.error.empty());
    EXPECT_FALSE(manager->getLastTransitionResult().success);
    EXPECT_EQ(manager->getLastTransitionResult().error, seen.error);
}

TEST_F(SceneManagerTest, CannotTransitionWhileTransitioning) {
    manager->loadManifest(manifest);
    manager->transitionTo("level1");
    EXPECT_TRUE(manager->isTransitioning());
    EXPECT_FALSE(manager->transitionTo("level2"));
}

TEST_F(SceneManagerTest, AddScene) {
    manager->loadManifest(manifest);
    EXPECT_EQ(manager->getSceneIds().size(), 3u);

    SceneDefinition newScene;
    newScene.id = "bonus";
    newScene.name = "Bonus Level";
    manager->addScene(newScene);

    EXPECT_EQ(manager->getSceneIds().size(), 4u);
    EXPECT_NE(manager->findScene("bonus"), nullptr);
}

TEST_F(SceneManagerTest, RemoveScene) {
    manager->loadManifest(manifest);
    EXPECT_TRUE(manager->removeScene("level3"));
    EXPECT_EQ(manager->getSceneIds().size(), 2u);
    EXPECT_EQ(manager->findScene("level3"), nullptr);
}

TEST_F(SceneManagerTest, CannotRemoveNonexistentScene) {
    manager->loadManifest(manifest);
    EXPECT_FALSE(manager->removeScene("nonexistent"));
}

TEST_F(SceneManagerTest, GetManifest) {
    manager->loadManifest(manifest);
    const auto& m = manager->getManifest();
    EXPECT_EQ(m.startScene, "level1");
    EXPECT_EQ(m.scenes.size(), 3u);
}

TEST_F(SceneManagerTest, TransitionToSameSceneFails) {
    manager->loadManifest(manifest);
    // Simulate that we're already in level1 by directly setting state
    // The only way to get there normally is through update(), which needs callbacks.
    // Test the guard: transitionTo same scene shouldn't work
    // First transition starts
    manager->transitionTo("level1");
    // Can't transition to level1 again while already transitioning
    EXPECT_FALSE(manager->transitionTo("level1"));
}

// skytest 2026-12-27: a single-world game that gains scenes at runtime. Its loaded world is adopted as an active scene
// WITHOUT loading, so the next transition UNLOADS it (it used to load the new scene on top of the old world).
TEST_F(SceneManagerTest, AnAdoptedLoadedWorldIsActiveAndTheNextTransitionUnloadsIt) {
    manager->loadManifest(manifest);
    EXPECT_FALSE(manager->adoptLoadedScene("nonexistent"));
    ASSERT_TRUE(manager->adoptLoadedScene("level1"));
    EXPECT_EQ(manager->getActiveSceneId(), "level1");
    EXPECT_FALSE(manager->isTransitioning());
    ASSERT_TRUE(manager->transitionTo("level2"));
    EXPECT_EQ(manager->getState(), SceneState::Unloading) << "the adopted world is unloaded first, not loaded over";
    EXPECT_FALSE(manager->adoptLoadedScene("level3")) << "never while a transition runs";
}

// skytest 2026-12-27: a world scene {type:"Empty"} with one template structure built only the default box and showed
// nothing. Its switched-world load now carries the chunk box of its authored content; a streaming world does not.
TEST(SceneWorldContentBox, ASceneWorldCarriesItsAuthoredContentBoxUnlessItStreams) {
    json def = {{"world", {{"type", "Empty"}}},
                {"player", {{"position", {{"x", 200.0}, {"y", 40.0}, {"z", -70.0}}}}},
                {"structures", json::array({{{"type", "template"}, {"template", "x"},
                                             {"position", {{"x", 300.0}, {"y", 35.0}, {"z", -10.0}}}}})}};
    json w = SceneManager::sceneWorldWithContentBox(def);
    ASSERT_TRUE(w.contains("_content_box")) << w.dump();
    EXPECT_EQ(w["type"], "Empty");
    EXPECT_EQ(w["_content_box"]["from"][0], 6) << w.dump();    // 200 m / 32 m
    EXPECT_EQ(w["_content_box"]["to"][0], 9) << w.dump();      // (300 + 16) / 32
    EXPECT_EQ(w["_content_box"]["from"][2], -3) << w.dump();   // -70 / 32 floors to -3

    def["world"]["streaming"] = true;
    EXPECT_FALSE(SceneManager::sceneWorldWithContentBox(def).contains("_content_box"));

    json dbOnly = {{"player", {{"position", {{"x", 1.0}, {"y", 1.0}, {"z", 1.0}}}}}};
    json d = SceneManager::sceneWorldWithContentBox(dbOnly);
    EXPECT_TRUE(d.contains("_content_box")) << "a DB-only scene covers its content as a DB-only single world does";
    EXPECT_FALSE(d.contains("type"));
    EXPECT_TRUE(SceneManager::sceneWorldWithContentBox(json::object()).is_null()) << "nothing authored: unchanged";
}

// EndarSpire2 2026-12-29: interiorVisibility inside a scene's definition was ignored - the switched world only receives
// the scene's "world" block. It now rides along as "_visibility" (streaming or not, DB-only too).
TEST(SceneWorldContentBox, ASceneWorldCarriesItsInteriorVisibility) {
    const json vis = {{"rooms", json::array({{{"id", "hall"}, {"min", {0, 0, 0}}, {"max", {8, 4, 8}}}})},
                      {"portals", json::array()}};
    json def = {{"world", {{"type", "Empty"}}}, {"interiorVisibility", vis}};
    EXPECT_EQ(SceneManager::sceneWorldWithContentBox(def)["_visibility"], vis);
    def["world"]["streaming"] = true;
    EXPECT_EQ(SceneManager::sceneWorldWithContentBox(def)["_visibility"], vis) << "a streaming scene keeps it too";
    json dbOnly = {{"interiorVisibility", vis}};
    EXPECT_EQ(SceneManager::sceneWorldWithContentBox(dbOnly)["_visibility"], vis) << "a DB-only scene too";
    EXPECT_FALSE(SceneManager::sceneWorldWithContentBox({{"world", {{"type", "Empty"}}}}).contains("_visibility"));
}

// Feedback EndarSpire2 2026-12-30: reloading a definition whose menu start scene is already active failed with
// "Failed to transition to start scene" (transitionTo refused the active scene). reloadIfActive rebuilds it; a plain
// transition into the active scene still refuses, now with its reason.
TEST(SceneManagerReload, TheActiveSceneReloadsOnlyWhenAsked) {
    SceneManager sm;
    sm.loadManifest(SceneManifest::fromJson(nlohmann::json::parse(R"({"startScene":"main_menu","scenes":[
        {"id":"main_menu","sceneType":"menu"},{"id":"world","definition":{}}]})")));
    GameSubsystems subs;   // a menu scene needs no world subsystems, only a host that has some
    sm.setSubsystems(&subs);
    ASSERT_TRUE(sm.adoptLoadedScene("main_menu"));
    ASSERT_EQ(sm.getActiveSceneId(), "main_menu");

    EXPECT_FALSE(sm.transitionTo("main_menu"));
    EXPECT_NE(sm.lastTransitionError().find("already in scene 'main_menu'"), std::string::npos) << sm.lastTransitionError();

    EXPECT_TRUE(sm.transitionTo("main_menu", /*reloadIfActive=*/true)) << sm.lastTransitionError();
    for (int i = 0; i < 20 && sm.isTransitioning(); ++i) sm.update(0.016f);
    EXPECT_FALSE(sm.isTransitioning());
    EXPECT_EQ(sm.getActiveSceneId(), "main_menu");
    EXPECT_TRUE(sm.getLastTransitionResult().success) << sm.getLastTransitionResult().error;

    EXPECT_FALSE(sm.transitionTo("nowhere"));
    EXPECT_NE(sm.lastTransitionError().find("not in the manifest"), std::string::npos);
}
