#include <gtest/gtest.h>
#include <set>
#include "core/GameDefinitionLoader.h"
#include "core/voxfound/BootConfig.h"
#include "core/ChunkManager.h"
#include "core/NPCManager.h"
#include "core/ItemRegistry.h"
#include "core/Inventory.h"
#include "graphics/Camera.h"
#include "story/StoryEngine.h"
#include <cstdint>
#include <filesystem>
#include <fstream>

using namespace Phyxel::Core;
using json = nlohmann::json;

TEST(GameDefinitionTest, LoadStoryWorldVariablesReachTheLiveStoryEngine) {
    Phyxel::Story::StoryEngine story;
    GameSubsystems subs;
    subs.storyEngine = &story;
    const json def = {{"story", {{"world", {{"variables", {{"battle_damage", true}}}}}}}};

    const auto result = GameDefinitionLoader::load(def, subs);

    ASSERT_TRUE(result.success) << result.error;
    EXPECT_TRUE(result.storyLoaded);
    const auto* variable = story.getWorldState().getVariable("battle_damage");
    ASSERT_NE(variable, nullptr);
    ASSERT_TRUE(std::holds_alternative<bool>(variable->value));
    EXPECT_TRUE(std::get<bool>(variable->value));
}

// =============================================================================
// GameDefinitionLoader tests — verify game definition validation, parsing,
// and result reporting without requiring Vulkan or running subsystems.
// =============================================================================

// --- Validation Tests ---

TEST(GameDefinitionTest, ValidateEmptyDefinitionSucceeds) {
    auto [valid, err] = GameDefinitionLoader::validate(json::object());
    EXPECT_TRUE(valid);
    EXPECT_TRUE(err.empty());
}

TEST(GameDefinitionTest, ValidateNonObjectFails) {
    auto [valid, err] = GameDefinitionLoader::validate(json::array());
    EXPECT_FALSE(valid);
    EXPECT_NE(err.find("JSON object"), std::string::npos);
}

TEST(GameDefinitionTest, ValidateWorldTypePerlin) {
    json def = {{"world", {{"type", "Perlin"}}}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_TRUE(valid);
}

TEST(GameDefinitionTest, ValidateWorldTypeMountains) {
    json def = {{"world", {{"type", "Mountains"}}}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_TRUE(valid);
}

TEST(GameDefinitionTest, ValidateWorldTypeInvalid) {
    json def = {{"world", {{"type", "Lava"}}}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_FALSE(valid);
    EXPECT_NE(err.find("Lava"), std::string::npos);
}

// Feedback 2026-12-16 (EndarSpire2): an authored-interior world -- load_definition refused it with
// "Invalid world type: Empty" though the switched-world boot reads it.
TEST(GameDefinitionTest, ValidateWorldTypeEmpty) {
    for (const char* t : {"Empty", "empty", "EMPTY"}) {
        json def = {{"world", {{"type", t}}}};
        auto [valid, err] = GameDefinitionLoader::validate(def);
        EXPECT_TRUE(valid) << t << ": " << err;
    }
}

// The boot normalises "flat" -> "Flat"; the validator refused the lowercase spelling
// (TavernTest logged "Invalid world type: flat").
TEST(GameDefinitionTest, ValidateWorldTypeIsCaseInsensitive) {
    for (const char* t : {"flat", "perlin", "MOUNTAINS", "caves"}) {
        json def = {{"world", {{"type", t}}}};
        auto [valid, err] = GameDefinitionLoader::validate(def);
        EXPECT_TRUE(valid) << t << ": " << err;
    }
    EXPECT_EQ(GameDefinitionLoader::normalizeWorldType("flat"), "Flat");
    EXPECT_EQ(GameDefinitionLoader::normalizeWorldType("EMPTY"), "Empty");
}

TEST(GameDefinitionTest, ValidateWorldTypeNotStringFails) {
    json def = {{"world", {{"type", 3}}}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_FALSE(valid);
}

TEST(GameDefinitionTest, ValidateWorldNotObject) {
    json def = {{"world", "flat"}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_FALSE(valid);
}

TEST(GameDefinitionTest, ValidateNPCsMissingName) {
    json def = {{"npcs", json::array({{{"position", {{"x", 0}, {"y", 0}, {"z", 0}}}}})}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_FALSE(valid);
    EXPECT_NE(err.find("name"), std::string::npos);
}

TEST(GameDefinitionTest, ValidateNPCsWithName) {
    json def = {{"npcs", json::array({{{"name", "Guard"}}})}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_TRUE(valid);
}

TEST(GameDefinitionTest, ValidateNPCsNotArray) {
    json def = {{"npcs", "Guard"}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_FALSE(valid);
}

TEST(GameDefinitionTest, ValidateStructuresInvalidType) {
    json def = {{"structures", json::array({{{"type", "explode"}}})}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_FALSE(valid);
    EXPECT_NE(err.find("explode"), std::string::npos);
}

TEST(GameDefinitionTest, ValidateStructuresFill) {
    json def = {{"structures", json::array({{{"type", "fill"}}})}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_TRUE(valid);
}

TEST(GameDefinitionTest, ValidateStructuresTemplate) {
    json def = {{"structures", json::array({{{"type", "template"}}})}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_TRUE(valid);
}

TEST(GameDefinitionTest, ValidatesNavigationMetadataContract) {
    json def = {
        {"navigation", {{"materials", {{"Ceiling", "exclude"}, {"Floor", "include"}}}}},
        {"structures", json::array({
            {{"type", "fill"}, {"navigation", "exclude"}},
            {{"type", "template"}, {"navigation", {
                {"surface", "exclude"},
                {"bounds", {{"min", {{"x", 0}, {"y", 4}, {"z", 0}}},
                            {"max", {{"x", 8}, {"y", 5}, {"z", 8}}}}}
            }}}
        })}
    };
    EXPECT_TRUE(GameDefinitionLoader::validate(def).first);

    def["structures"][1]["navigation"].erase("bounds");
    EXPECT_FALSE(GameDefinitionLoader::validate(def).first);
    def["structures"][1]["navigation"]["bounds"] = {
        {"min", {{"x", 0}, {"y", 4}, {"z", 0}}},
        {"max", {{"x", 8}, {"y", 5}, {"z", 8}}}
    };
    def["navigation"]["materials"]["Ceiling"] = "maybe";
    EXPECT_FALSE(GameDefinitionLoader::validate(def).first);
}

TEST(GameDefinitionTest, LoadsPerMaterialNavigationMetadataIntoRuntimeOwner) {
    NPCManager npcs;
    GameSubsystems subs;
    subs.npcManager = &npcs;
    json def = {{"navigation", {{"materials", {{"Ceiling", "exclude"}, {"Floor", "include"}}}}}};
    const auto result = GameDefinitionLoader::load(def, subs);
    ASSERT_TRUE(result.success) << result.error;
    EXPECT_FALSE(npcs.navigationMetadata().permitsSupport({0, 0, 0}, "Ceiling"));
    EXPECT_TRUE(npcs.navigationMetadata().permitsSupport({0, 0, 0}, "Floor"));

    ASSERT_TRUE(GameDefinitionLoader::load(json::object(), subs).success);
    EXPECT_TRUE(npcs.navigationMetadata().permitsSupport({0, 0, 0}, "Ceiling"))
        << "scene metadata leaked into the next definition";
}

// EndarSpire2 2026-12-31: a manifest root's holdAcquiredItems:false was reset to true by every scene load (a scene
// definition carries no key) and by partial spawn loads ({"npcs": [...]}). Only a definition that names it sets it.
TEST(GameDefinitionTest, HoldAcquiredItemsChangesOnlyWhenTheDefinitionNamesIt) {
    struct Restore { ~Restore() { Inventory::setHoldAcquiredItems(true); } } restore;  // process-wide policy
    NPCManager npcs;
    GameSubsystems subs;
    subs.npcManager = &npcs;
    Inventory::setHoldAcquiredItems(false);
    ASSERT_TRUE(GameDefinitionLoader::load(json::object(), subs).success);
    EXPECT_FALSE(Inventory::holdAcquiredItems()) << "a scene definition without the key reset the root policy";
    ASSERT_TRUE(GameDefinitionLoader::load({{"npcs", json::array()}}, subs).success);
    EXPECT_FALSE(Inventory::holdAcquiredItems());
    ASSERT_TRUE(GameDefinitionLoader::load({{"holdAcquiredItems", true}}, subs).success);
    EXPECT_TRUE(Inventory::holdAcquiredItems());
}

TEST(GameDefinitionTest, ValidateStructuresMissingType) {
    json def = {{"structures", json::array({{{"material", "Stone"}}})}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_FALSE(valid);
}

TEST(GameDefinitionTest, ValidatePlayerNotObject) {
    json def = {{"player", "physics"}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_FALSE(valid);
}

TEST(GameDefinitionTest, ValidatesInteriorCameraCompositionVolumes) {
    json def = {{"camera", {{"compositionVolumes", json::array({{
        {"id", "corridor"},
        {"min", {{"x", 0}, {"y", 1}, {"z", 2}}},
        {"max", {{"x", 10}, {"y", 5}, {"z", 12}}},
        {"distance", 4.0}, {"pitch", -14.0}, {"safeHeading", 90.0},
        {"headingInfluence", 0.2}, {"blendDistance", 1.0}, {"priority", 2}
    }})}}}};
    EXPECT_TRUE(GameDefinitionLoader::validate(def).first);

    def["camera"]["compositionVolumes"][0]["headingInfluence"] = 2.0;
    EXPECT_FALSE(GameDefinitionLoader::validate(def).first);
    def["camera"]["compositionVolumes"][0]["headingInfluence"] = 0.2;
    def["camera"]["compositionVolumes"][0]["max"]["x"] = 0;
    EXPECT_FALSE(GameDefinitionLoader::validate(def).first);
}

TEST(GameDefinitionTest, ValidateAllWorldTypes) {
    for (const auto& type : {"Random", "Perlin", "Flat", "Empty", "Mountains", "Caves", "City"}) {
        json def = {{"world", {{"type", type}}}};
        auto [valid, err] = GameDefinitionLoader::validate(def);
        EXPECT_TRUE(valid) << "Type: " << type;
    }
}

// --- Result Serialization Tests ---

TEST(GameDefinitionTest, ResultToJsonSuccess) {
    GameDefinitionResult result;
    result.success = true;
    result.chunksGenerated = 3;
    result.structuresPlaced = 2;
    result.npcsSpawned = 4;
    result.playerSpawned = true;
    result.cameraSet = true;
    result.storyLoaded = true;
    result.warnings = {"Doors skipped"};
    result.skippedSections = {"doors"};

    auto j = result.toJson();
    EXPECT_TRUE(j["success"].get<bool>());
    EXPECT_EQ(j["chunks_generated"].get<int>(), 3);
    EXPECT_EQ(j["structures_placed"].get<int>(), 2);
    EXPECT_EQ(j["npcs_spawned"].get<int>(), 4);
    EXPECT_TRUE(j["player_spawned"].get<bool>());
    EXPECT_TRUE(j["camera_set"].get<bool>());
    EXPECT_TRUE(j["story_loaded"].get<bool>());
    EXPECT_TRUE(j["partial"].get<bool>());
    EXPECT_EQ(j["warnings"][0], "Doors skipped");
    EXPECT_EQ(j["skipped_sections"][0], "doors");
}

TEST(GameDefinitionTest, ResultToJsonFailure) {
    GameDefinitionResult result;
    result.success = false;
    result.error = "Something went wrong";

    auto j = result.toJson();
    EXPECT_FALSE(j["success"].get<bool>());
    EXPECT_EQ(j["error"].get<std::string>(), "Something went wrong");
}

TEST(GameDefinitionTest, ResultDefaultValues) {
    GameDefinitionResult result;
    EXPECT_FALSE(result.success);
    EXPECT_TRUE(result.error.empty());
    EXPECT_EQ(result.chunksGenerated, 0);
    EXPECT_EQ(result.structuresPlaced, 0);
    EXPECT_EQ(result.npcsSpawned, 0);
    EXPECT_FALSE(result.playerSpawned);
    EXPECT_FALSE(result.cameraSet);
    EXPECT_FALSE(result.storyLoaded);
}

// --- Load with null subsystems ---

TEST(GameDefinitionTest, LoadEmptyDefinitionWithNullSubsystems) {
    GameSubsystems subs;  // all null
    auto result = GameDefinitionLoader::load(json::object(), subs);
    EXPECT_TRUE(result.success);
}

TEST(GameDefinitionTest, LoadWorldWithoutChunkManagerFails) {
    GameSubsystems subs;
    json def = {{"world", {{"type", "Flat"}}}};
    auto result = GameDefinitionLoader::load(def, subs);
    EXPECT_FALSE(result.success);
    EXPECT_NE(result.error.find("ChunkManager"), std::string::npos);
}

TEST(GameDefinitionTest, LoadNPCsWithoutNPCManagerFails) {
    GameSubsystems subs;
    json def = {{"npcs", json::array({{{"name", "Guard"}}})}};
    auto result = GameDefinitionLoader::load(def, subs);
    EXPECT_FALSE(result.success);
    EXPECT_NE(result.error.find("NPCManager"), std::string::npos);
}

TEST(GameDefinitionTest, LoadPlayerWithoutSpawnerSkips) {
    GameSubsystems subs;
    json def = {{"player", {{"type", "physics"}, {"position", {{"x", 10}, {"y", 20}, {"z", 10}}}}}};
    auto result = GameDefinitionLoader::load(def, subs);
    EXPECT_TRUE(result.success);
    EXPECT_FALSE(result.playerSpawned);
}

TEST(GameDefinitionTest, LoadCameraWithoutCameraSkips) {
    GameSubsystems subs;
    json def = {{"camera", {{"position", {{"x", 50}, {"y", 50}, {"z", 50}}}}}};
    auto result = GameDefinitionLoader::load(def, subs);
    EXPECT_TRUE(result.success);
    EXPECT_FALSE(result.cameraSet);
}

TEST(GameDefinitionTest, MissingDoorManagersIsReportedAndLaterSectionsContinue) {
    Phyxel::Graphics::Camera camera;
    GameSubsystems subs;
    subs.camera = &camera;
    json def = {
        {"doors", json::array({{
            {"template", "ship_door"},
            {"position", {{"x", 1}, {"y", 2}, {"z", 3}}}
        }})},
        {"camera", {{"position", {{"x", 8}, {"y", 9}, {"z", 10}}}}}
    };

    const auto result = GameDefinitionLoader::load(def, subs);

    ASSERT_TRUE(result.success) << result.error;
    EXPECT_TRUE(result.cameraSet);
    ASSERT_EQ(result.skippedSections.size(), 1u);
    EXPECT_EQ(result.skippedSections[0], "doors");
    ASSERT_EQ(result.warnings.size(), 1u);
    EXPECT_NE(result.warnings[0].find("Doors skipped"), std::string::npos);
    EXPECT_TRUE(result.toJson()["partial"].get<bool>());
}

TEST(GameDefinitionTest, LoadInvalidDefinitionRejected) {
    GameSubsystems subs;
    auto result = GameDefinitionLoader::load(json::array(), subs);
    EXPECT_FALSE(result.success);
    EXPECT_NE(result.error.find("JSON object"), std::string::npos);
}

TEST(GameDefinitionTest, StaticTemplateUsesTheSwitchedWorldGrid8Path) {
    Phyxel::ChunkManager chunks;
    GameSubsystems subs;
    subs.chunkManager = &chunks;
    const auto definitionRoot = std::filesystem::temp_directory_path() /
                                "phyxel_definition_relative_template_test";
    subs.definitionDirectory = definitionRoot.string();
    json captured;
    std::string action;
    std::vector<bool> bulk;

    Phyxel::ChunkStreamingManager::setTodayWorldDisabled(true);
    GameDefinitionLoader::setSwitchedReady(true);
    GameDefinitionLoader::setSwitchedEdit(
        [&](const std::string& a, const json& p, json& response) {
            if (a.rfind("island_", 0) == 0) { response = {{"success", true}}; return true; }   // the island check
            if (a == "bulk_load") { bulk.push_back(p.value("on", false)); response = {{"success", true}}; return true; }
            action = a;
            captured = p;
            response = {{"success", true}};
            return true;
        });

    const json def = {{"structures", json::array({
        {{"type", "template"},
         {"template", "imported_room"},
         {"path", "templates_g8/kotor_rooms/imported_room.voxel"},
         {"position", {{"x", 10.125}, {"y", 14.625}, {"z", 15.125}}},
         {"rotation", 90},
         {"snap", false}}
    })}};
    const auto result = GameDefinitionLoader::load(def, subs);

    GameDefinitionLoader::setSwitchedEdit({});
    GameDefinitionLoader::setSwitchedReady(false);
    Phyxel::ChunkStreamingManager::setTodayWorldDisabled(false);

    ASSERT_TRUE(result.success) << result.error;
    EXPECT_EQ(result.structuresPlaced, 1);
    EXPECT_EQ(action, "spawn_template");
    // The placements are not undoable edits: the load turns bulk mode on before them and off after (feedback
    // 2026-12-26 skytest: recording each template for undo was 119 s of a 202 s load).
    EXPECT_EQ(bulk, (std::vector<bool>{true, false}));
    EXPECT_EQ(captured["name"], "imported_room");
    EXPECT_EQ(std::filesystem::path(captured["path"].get<std::string>()).lexically_normal(),
              (definitionRoot / "templates_g8/kotor_rooms/imported_room.voxel").lexically_normal());
    EXPECT_FLOAT_EQ(captured["position"]["x"].get<float>(), 10.125f);
    EXPECT_FLOAT_EQ(captured["position"]["y"].get<float>(), 14.625f);
    EXPECT_FLOAT_EQ(captured["position"]["z"].get<float>(), 15.125f);
    EXPECT_EQ(captured["rotation"], 1);
    EXPECT_FALSE(captured["snap"].get<bool>());
}

TEST(GameDefinitionTest, StaticTemplateUsesProjectLocalGrid8RootWithoutAuthoredPath) {
    namespace fs = std::filesystem;
    Phyxel::ChunkManager chunks;
    GameSubsystems subs;
    subs.chunkManager = &chunks;
    const fs::path projectRoot = fs::temp_directory_path() /
        ("phyxel_project_grid8_" + std::to_string(reinterpret_cast<std::uintptr_t>(&subs)));
    const fs::path templatePath = projectRoot / "resources/templates_g8/private/imported_room.voxel";
    fs::create_directories(templatePath.parent_path());
    std::ofstream(templatePath) << "# grid: 8\n";
    subs.definitionDirectory = projectRoot.string();
    subs.grid8TemplateRoot = (projectRoot / "resources/templates_g8").string();

    json captured;
    Phyxel::ChunkStreamingManager::setTodayWorldDisabled(true);
    GameDefinitionLoader::setSwitchedReady(true);
    GameDefinitionLoader::setSwitchedEdit(
        [&](const std::string& a, const json& p, json& response) {
            if (a.rfind("island_", 0) == 0) { response = {{"success", true}}; return true; }   // the island check
            if (a == "bulk_load") { response = {{"success", true}}; return true; }   // the load's no-undo mode
            captured = p;
            response = {{"success", true}};
            return true;
        });

    const json def = {{"structures", json::array({
        {{"type", "template"}, {"template", "imported_room"},
         {"position", {{"x", 0}, {"y", 0}, {"z", 0}}}, {"snap", false}}
    })}};
    const auto result = GameDefinitionLoader::load(def, subs);

    GameDefinitionLoader::setSwitchedEdit({});
    GameDefinitionLoader::setSwitchedReady(false);
    Phyxel::ChunkStreamingManager::setTodayWorldDisabled(false);
    fs::remove_all(projectRoot);

    ASSERT_TRUE(result.success) << result.error;
    EXPECT_EQ(result.structuresPlaced, 1);
    EXPECT_EQ(fs::path(captured["path"].get<std::string>()).lexically_normal(),
              fs::absolute(templatePath).lexically_normal());
}


// Feedback 2026-12-29 LOTR_FOFTR: an edited template file under the same game.json entry was never re-placed,
// because the definition ledger keyed the entry by its JSON only. The key now carries the file's contents.
TEST(GameDefinitionTest, EditedTemplateFileChangesItsLedgerKeySoItIsPlacedAgain) {
    namespace fs = std::filesystem;
    Phyxel::ChunkManager chunks;
    GameSubsystems subs;
    subs.chunkManager = &chunks;
    const fs::path projectRoot = fs::temp_directory_path() /
        ("phyxel_ledger_hash_" + std::to_string(reinterpret_cast<std::uintptr_t>(&subs)));
    const fs::path templatePath = projectRoot / "resources/templates_g8/bag_end.voxel";
    fs::create_directories(templatePath.parent_path());
    { std::ofstream(templatePath) << "# grid: 8\nC 0 0 0 Stone\n"; }
    subs.definitionDirectory = projectRoot.string();
    subs.grid8TemplateRoot = (projectRoot / "resources/templates_g8").string();

    // A fake switched world with a persistent ledger: placing records the key, prune drops keys not kept.
    std::set<std::string> ledger;
    int placements = 0;
    Phyxel::ChunkStreamingManager::setTodayWorldDisabled(true);
    GameDefinitionLoader::setSwitchedReady(true);
    GameDefinitionLoader::setSwitchedEdit(
        [&](const std::string& a, const json& p, json& response) {
            response = {{"success", true}};
            if (a == "definition_prune") {
                std::set<std::string> keep;
                for (const auto& k : p["keep"]) keep.insert(k.get<std::string>());
                json removed = json::array();
                for (auto it = ledger.begin(); it != ledger.end();)
                    if (!keep.count(*it)) { removed.push_back(*it); it = ledger.erase(it); } else ++it;
                response["removed"] = removed;
            } else if (a == "definition_ledger") {
                response["keys"] = json(std::vector<std::string>(ledger.begin(), ledger.end()));
            } else if (a == "spawn_template" && !p.value("dry_run", false)) {
                ++placements;
                if (p.contains("ledger_key")) ledger.insert(p["ledger_key"].get<std::string>());
            }
            return true;
        });

    const json def = {{"structures", json::array({
        {{"type", "template"}, {"template", "bag_end"},
         {"position", {{"x", 0}, {"y", 0}, {"z", 0}}}, {"snap", false}}
    })}};
    const auto first = GameDefinitionLoader::load(def, subs);
    const auto again = GameDefinitionLoader::load(def, subs);   // unchanged file: already present
    { std::ofstream(templatePath, std::ios::trunc) << "# grid: 8\nC 0 0 0 Wood\n"; }
    const auto edited = GameDefinitionLoader::load(def, subs);  // edited file: pruned, placed again

    GameDefinitionLoader::setSwitchedEdit({});
    GameDefinitionLoader::setSwitchedReady(false);
    Phyxel::ChunkStreamingManager::setTodayWorldDisabled(false);
    fs::remove_all(projectRoot);

    ASSERT_TRUE(first.success) << first.error;
    EXPECT_EQ(again.structuresAlreadyPresent, 1);
    EXPECT_EQ(edited.structuresRemoved, 1);
    EXPECT_EQ(edited.structuresAlreadyPresent, 0);
    EXPECT_EQ(placements, 2);
    EXPECT_EQ(ledger.size(), 1u);
}

// --- Export Tests ---

TEST(GameDefinitionTest, ExportWithNullSubsystems) {
    GameSubsystems subs;
    auto exported = GameDefinitionLoader::exportDefinition(subs);
    EXPECT_TRUE(exported.contains("name"));
    EXPECT_TRUE(exported.contains("version"));
}

// --- Full Definition Validation ---

TEST(GameDefinitionTest, ValidateCompleteDefinition) {
    json def = {
        {"name", "Test Game"},
        {"description", "A test game"},
        {"version", "1.0"},
        {"world", {
            {"type", "Perlin"},
            {"seed", 42},
            {"from", {{"x", 0}, {"y", 0}, {"z", 0}}},
            {"to", {{"x", 1}, {"y", 0}, {"z", 1}}}
        }},
        {"structures", json::array({
            {{"type", "fill"}, {"from", {{"x", 0}, {"y", 0}, {"z", 0}}},
             {"to", {{"x", 10}, {"y", 5}, {"z", 10}}}, {"material", "Stone"}},
            {{"type", "template"}, {"template", "tree.txt"},
             {"position", {{"x", 5}, {"y", 6}, {"z", 5}}}}
        })},
        {"player", {
            {"type", "physics"},
            {"position", {{"x", 16}, {"y", 20}, {"z", 16}}},
            {"id", "player1"}
        }},
        {"camera", {
            {"position", {{"x", 50}, {"y", 50}, {"z", 50}}},
            {"yaw", -135.0},
            {"pitch", -30.0}
        }},
        {"npcs", json::array({
            {{"name", "Guard"},
             {"animFile", "character.anim"},
             {"position", {{"x", 10}, {"y", 20}, {"z", 10}}},
             {"behavior", "patrol"},
             {"waypoints", json::array({{{"x", 10}, {"y", 20}, {"z", 10}}, {{"x", 20}, {"y", 20}, {"z", 10}}})},
             {"dialogue", {
                 {"id", "guard_talk"},
                 {"startNodeId", "start"},
                 {"nodes", json::array({{{"id", "start"}, {"speaker", "Guard"}, {"text", "Hello!"}}})}
             }},
             {"storyCharacter", {
                 {"id", "guard"},
                 {"faction", "town_guard"},
                 {"agencyLevel", 1},
                 {"traits", {{"openness", 0.3}, {"extraversion", 0.7}}},
                 {"goals", json::array({{{"id", "protect"}, {"description", "Protect the town"}, {"priority", 0.9}}})}
             }}}
        })},
        {"story", {
            {"arcs", json::array({
                {{"id", "main_quest"}, {"name", "The Main Quest"},
                 {"constraintMode", "Guided"},
                 {"beats", json::array({
                     {{"id", "beat1"}, {"description", "Meet the guard"}, {"type", "Hard"}}
                 })}}
            })}
        }}
    };

    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_TRUE(valid) << err;
}

TEST(GameDefinitionTest, ValidatesFollowFormationContract) {
    json def = {{"npcs", json::array({
        {{"name", "Companion"}, {"behavior", "follow"},
         {"follow", {{"target", "player"}, {"distance", 0.75f},
                     {"repathDistance", 1.0f}, {"teleportDistance", 40.0f},
                     {"lateralOffset", 1.25f}, {"trailingOffset", 2.5f}}}}
    })}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_TRUE(valid) << err;

    def["npcs"][0]["follow"]["trailingOffset"] = -1.0f;
    auto invalid = GameDefinitionLoader::validate(def);
    EXPECT_FALSE(invalid.first);
    EXPECT_NE(invalid.second.find("trailingOffset"), std::string::npos);

    def["npcs"][0]["follow"]["trailingOffset"] = 2.5f;
    def["npcs"][0]["behavior"] = "idle";
    invalid = GameDefinitionLoader::validate(def);
    EXPECT_FALSE(invalid.first);
    EXPECT_NE(invalid.second.find("requires behavior 'follow'"), std::string::npos);
}

TEST(GameDefinitionTest, LoadCameraMode) {
    Phyxel::Graphics::Camera cam;
    GameSubsystems subs;
    subs.camera = &cam;

    json def = {{"camera", {{"position", {{"x", 1}, {"y", 2}, {"z", 3}}},
                            {"mode", "first_person"}}}};
    auto result = GameDefinitionLoader::load(def, subs);
    EXPECT_TRUE(result.success);
    EXPECT_TRUE(result.cameraSet);
    EXPECT_TRUE(result.cameraModeSet);
    EXPECT_EQ(cam.getMode(), Phyxel::Graphics::CameraMode::FirstPerson);

    // Unknown mode: warn + leave mode alone, cameraModeSet stays false.
    cam.setMode(Phyxel::Graphics::CameraMode::Free);
    def["camera"]["mode"] = "cinematic";
    result = GameDefinitionLoader::load(def, subs);
    EXPECT_TRUE(result.success);
    EXPECT_FALSE(result.cameraModeSet);
    EXPECT_EQ(cam.getMode(), Phyxel::Graphics::CameraMode::Free);

    // No mode key: mode untouched, cameraModeSet false (hosts may then default).
    def["camera"].erase("mode");
    result = GameDefinitionLoader::load(def, subs);
    EXPECT_TRUE(result.success);
    EXPECT_FALSE(result.cameraModeSet);
    EXPECT_EQ(cam.getMode(), Phyxel::Graphics::CameraMode::Free);
}

// (G-93 / run 49 -- InlineWorldBlockLoadsSavedChunksInsteadOfRegenerating -- read today's Chunk store;
// retired with it in D4.)

// =============================================================================
// "dayNight" block (G-165). RED-BEFORE-GREEN: DayNightCycle is OFF by default and, before this
// block existed, nothing in a shipped game could turn it on - only the editor's ImGui panel and
// its HTTP route. Ravenmere therefore sat at a fixed noon (user, 2026-09-23: "i dont see
// day/night cycle going"). These pin the authored contract; the shell applies the result.
// =============================================================================

TEST(GameDefinitionTest, ValidateDayNightRejectsAnHourThatIsNotOnTheClock) {
    json def = {{"dayNight", {{"timeOfDay", 25.0}}}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_FALSE(valid) << "25 o'clock is a typo, not a time - it must be refused, not wrapped";
    EXPECT_NE(err.find("timeOfDay"), std::string::npos) << "the error must name the field: " << err;
}

TEST(GameDefinitionTest, ValidateDayNightRejectsAZeroLengthDay) {
    json def = {{"dayNight", {{"dayLengthSeconds", 0}}}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_FALSE(valid) << "a zero-second day divides by zero in update(); the cycle clamps to 1 s, "
                           "which turns an authoring mistake into a strobing sky";
    EXPECT_NE(err.find("dayLengthSeconds"), std::string::npos) << err;
}

TEST(GameDefinitionTest, ValidateDayNightRejectsANonObject) {
    json def = {{"dayNight", true}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_FALSE(valid);
    EXPECT_NE(err.find("dayNight"), std::string::npos) << err;
}

TEST(GameDefinitionTest, ValidateDayNightAcceptsAWellFormedBlock) {
    json def = {{"dayNight", {{"enabled", true}, {"timeOfDay", 9.0}, {"dayLengthSeconds", 1200},
                              {"timeScale", 1.0}, {"paused", false}, {"dayNumber", 1}}}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_TRUE(valid) << err;
}

TEST(GameDefinitionTest, LoadParsesTheDayNightBlockIntoTheResult) {
    GameSubsystems subs;  // no renderer here on purpose: core must not need graphics to parse it
    json def = {{"dayNight", {{"enabled", true}, {"timeOfDay", 9.0}, {"dayLengthSeconds", 1200}}}};
    auto result = GameDefinitionLoader::load(def, subs);
    ASSERT_TRUE(result.success) << result.error;
    EXPECT_TRUE(result.dayNightLoaded) << "the block was present and must be reported as loaded";
    ASSERT_TRUE(result.dayNight.enabled.has_value());
    EXPECT_TRUE(*result.dayNight.enabled);
    ASSERT_TRUE(result.dayNight.timeOfDay.has_value());
    EXPECT_FLOAT_EQ(*result.dayNight.timeOfDay, 9.0f);
    ASSERT_TRUE(result.dayNight.dayLengthSeconds.has_value());
    EXPECT_FLOAT_EQ(*result.dayNight.dayLengthSeconds, 1200.0f);
    EXPECT_FALSE(result.dayNight.paused.has_value()) << "an unset field stays unset, not defaulted";
}

TEST(GameDefinitionTest, LoadWithoutADayNightBlockLeavesItUnloaded) {
    GameSubsystems subs;
    auto result = GameDefinitionLoader::load(json::object(), subs);
    ASSERT_TRUE(result.success);
    EXPECT_FALSE(result.dayNightLoaded);
    EXPECT_FALSE(result.dayNight.any());
}

TEST(GameDefinitionTest, LoadRefusesAnInvalidDayNightBlockInsteadOfClampingIt) {
    GameSubsystems subs;
    json def = {{"dayNight", {{"dayLengthSeconds", -5}}}};
    auto result = GameDefinitionLoader::load(def, subs);
    EXPECT_FALSE(result.success) << "a bad block must fail the load with a message, not load and clamp";
    EXPECT_NE(result.error.find("dayLengthSeconds"), std::string::npos) << result.error;
}

TEST(GameDefinitionTest, ParseDayNightReadsTheTopLevelOfAMultiSceneDocument) {
    // A multi-scene game never passes its top-level document through load(); the shell reads
    // the world-level block with parseDayNight and applies it once.
    json def = {{"scenes", json::array()}, {"dayNight", {{"enabled", true}, {"timeOfDay", 21.5}}}};
    DayNightSettings dn;
    ASSERT_TRUE(GameDefinitionLoader::parseDayNight(def, dn));
    EXPECT_TRUE(dn.enabled.value_or(false));
    EXPECT_FLOAT_EQ(dn.timeOfDay.value_or(0.0f), 21.5f);
    DayNightSettings none;
    EXPECT_FALSE(GameDefinitionLoader::parseDayNight(json{{"scenes", json::array()}}, none));
}

// Feedback 2026-12-16 (EndarSpire2): loading a definition into a game that already has its player spawned a SECOND
// player at the same spot (the old one kept "player", the new one became an orphan "animated_N"). A reload must
// reuse the existing player: one spawn across two loads, one "player", at the definition's position.
// RED before the fix: the spawner ran twice.
#include "core/EntityRegistry.h"
#include "scene/Entity.h"
namespace {
struct StubEntity : Phyxel::Scene::Entity {
    void update(float) override {}
    void render(Phyxel::Graphics::RenderCoordinator*) override {}
};
}  // namespace

TEST(GameDefinitionTest, ReloadingADefinitionReusesTheExistingPlayer) {
    Phyxel::Core::EntityRegistry registry;
    std::vector<std::unique_ptr<StubEntity>> spawned;
    Phyxel::Core::GameSubsystems sub;
    sub.entityRegistry = &registry;
    sub.entitySpawner = [&](const std::string&, const glm::vec3& pos, const std::string&) -> Phyxel::Scene::Entity* {
        spawned.push_back(std::make_unique<StubEntity>());
        spawned.back()->setPosition(pos);
        return spawned.back().get();
    };
    nlohmann::json def = {{"name", "Reload"},
                          {"player", {{"type", "stub"}, {"position", {{"x", 1.0}, {"y", 2.0}, {"z", 3.0}}}}}};
    auto first = Phyxel::Core::GameDefinitionLoader::load(def, sub);
    ASSERT_TRUE(first.playerSpawned);
    def["player"]["position"] = {{"x", 5.0}, {"y", 6.0}, {"z", 7.0}};
    auto second = Phyxel::Core::GameDefinitionLoader::load(def, sub);
    EXPECT_TRUE(second.playerSpawned);
    EXPECT_EQ(spawned.size(), 1u) << "the reload spawned another player";
    auto* player = registry.getEntity("player");
    ASSERT_NE(player, nullptr);
    EXPECT_EQ(player, spawned.front().get());
    EXPECT_EQ(player->getPosition(), glm::vec3(5.0f, 6.0f, 7.0f)) << "the reused player moves to the new position";
}

// Feedback 2026-12-16 (EndarSpire2): on a cold boot the switched world is not up when the definition loads, so its
// structures are deferred -- but the player and NPCs were spawned at once and fell through the floors that were not
// there yet (an NPC landed 1.35 m low; a player fell for minutes). applyDeferred puts every authored character back
// at its authored position once the world content is in. RED before the fix: the player stayed where it fell.
TEST(GameDefinitionTest, DeferredWorldRestagesTheCharactersAtTheirAuthoredPositions) {
    Phyxel::Core::EntityRegistry registry;
    std::vector<std::unique_ptr<StubEntity>> spawned;
    GameSubsystems sub;
    sub.entityRegistry = &registry;
    sub.entitySpawner = [&](const std::string&, const glm::vec3& pos, const std::string&) -> Phyxel::Scene::Entity* {
        spawned.push_back(std::make_unique<StubEntity>());
        spawned.back()->setPosition(pos);
        return spawned.back().get();
    };
    Phyxel::ChunkStreamingManager::setTodayWorldDisabled(true);
    GameDefinitionLoader::setSwitchedReady(false);
    const json def = {{"player", {{"type", "stub"}, {"position", {{"x", 15.0}, {"y", 30.75}, {"z", 20.0}}}}}};
    const auto result = GameDefinitionLoader::load(def, sub);
    ASSERT_TRUE(result.playerSpawned);
    auto* player = registry.getEntity("player");
    ASSERT_NE(player, nullptr);
    player->setPosition(glm::vec3(15.0f, -3.2e6f, 20.0f));   // it fell while the world was coming up
    GameDefinitionLoader::setSwitchedReady(true);
    const json applied = GameDefinitionLoader::applyDeferred();
    GameDefinitionLoader::setSwitchedReady(false);
    Phyxel::ChunkStreamingManager::setTodayWorldDisabled(false);
    EXPECT_EQ(applied.value("characters_restaged", 0), 1);
    EXPECT_EQ(player->getPosition(), glm::vec3(15.0f, 30.75f, 20.0f));
}

// game.json "containers" (feedback 2026-12-16): each needs a stable unique id (it keys the saved contents) and a
// position; a bad entry is a validation error with its index, not a silently missing chest.
// Feedback 2026-12-28 (skytest): "items" loaded an empty chest and "quantity" a count of 1, both with valid:true.
TEST(GameDefinitionTest, ContainerFieldMisspellingsAreRefusedByName) {
    auto chest = [](json extra) {
        json c = {{"id", "test_chest"}, {"position", {{"x", 0}, {"y", 1}, {"z", 0}}}};
        c.update(extra);
        return json{{"containers", json::array({c})}};
    };
    auto v = GameDefinitionLoader::validate(chest({{"items", json::array({{{"item", "iron_sword"}, {"quantity", 1}}})}}));
    EXPECT_FALSE(v.first);
    EXPECT_NE(v.second.find("'items' is not a container field"), std::string::npos) << v.second;
    v = GameDefinitionLoader::validate(chest({{"contents", json::array({{{"item", "health_potion"}, {"quantity", 2}}})}}));
    EXPECT_FALSE(v.first);
    EXPECT_NE(v.second.find("'quantity' is not read"), std::string::npos) << v.second;
    v = GameDefinitionLoader::validate(chest({{"contents", json::array({{{"item", "health_potion"}, {"count", 2}}})}}));
    EXPECT_TRUE(v.first) << v.second;
}

TEST(GameDefinitionTest, ContainersNeedAUniqueIdAndAPosition) {
    const json pos = {{"x", 1}, {"y", 2}, {"z", 3}};
    EXPECT_TRUE(GameDefinitionLoader::validate(
        {{"containers", json::array({{{"id", "locker_1"}, {"position", pos},
                                      {"contents", json::array({{{"item", "medpac"}, {"count", 2}}})}}})}}).first);
    const auto noId = GameDefinitionLoader::validate({{"containers", json::array({{{"position", pos}}})}});
    EXPECT_FALSE(noId.first);
    EXPECT_NE(noId.second.find("index 0"), std::string::npos) << noId.second;
    const auto dup = GameDefinitionLoader::validate({{"containers", json::array({{{"id", "a"}, {"position", pos}},
                                                                                {{"id", "a"}, {"position", pos}}})}});
    EXPECT_FALSE(dup.first);
    EXPECT_NE(dup.second.find("duplicate id 'a'"), std::string::npos) << dup.second;
    EXPECT_FALSE(GameDefinitionLoader::validate({{"containers", json::array({{{"id", "b"}}})}}).first);
}


// Feedback 2026-12-16: the live register_door API calls the door frame "origin"; game.json said "position" and
// refused "origin" at startup. Either name is accepted; both with different values is refused.
TEST(GameDefinitionTest, DoorsAcceptOriginOrPosition) {
    const json leaves = json::array({{{"template", "slide_leaf"}, {"offset", {{"x", 0}, {"y", 0}, {"z", 0}}},
                                      {"open", {{"x", 1}, {"y", 0}, {"z", 0}}}}});
    const json a = {{"x", 1}, {"y", 2}, {"z", 3}}, b = {{"x", 4}, {"y", 2}, {"z", 3}};
    const auto viaOrigin = GameDefinitionLoader::validate(
        {{"doors", json::array({{{"motion", "slide"}, {"origin", a}, {"leaves", leaves}}})}});
    EXPECT_TRUE(viaOrigin.first) << viaOrigin.second;
    EXPECT_TRUE(GameDefinitionLoader::validate(
        {{"doors", json::array({{{"motion", "slide"}, {"position", a}, {"leaves", leaves}}})}}).first);
    const auto clash = GameDefinitionLoader::validate(
        {{"doors", json::array({{{"motion", "slide"}, {"position", a}, {"origin", b}, {"leaves", leaves}}})}});
    EXPECT_FALSE(clash.first);
    EXPECT_NE(clash.second.find("differ"), std::string::npos) << clash.second;
    EXPECT_FALSE(GameDefinitionLoader::validate({{"doors", json::array({{{"motion", "slide"}, {"leaves", leaves}}})}}).first);
}

// Feedback 2026-12-17: a "combat" NPC holding a pistol closed to melee and swung it; "aggressive" (documented as an
// alias) silently fell back to idle. The one parser maps both, and a combat NPC whose weapon is a ranged item
// fights at range.
TEST(GameDefinitionNpcBehavior, CombatWithARangedWeaponBecomesRangedAndAggressiveIsCombat) {
    ASSERT_GT(ItemRegistry::instance().loadFromFile("resources/items.json"), 0);
    NPCBehaviorType t = NPCBehaviorType::Idle;
    ASSERT_TRUE(GameDefinitionLoader::parseNpcBehavior("combat", {{"weapon", "energy_pistol"}}, &t));
    EXPECT_EQ(t, NPCBehaviorType::RangedWeapon);
    ASSERT_TRUE(GameDefinitionLoader::parseNpcBehavior("aggressive", {{"weapon", "energy_pistol"}}, &t));
    EXPECT_EQ(t, NPCBehaviorType::RangedWeapon);
    ASSERT_TRUE(GameDefinitionLoader::parseNpcBehavior("aggressive", nlohmann::json::object(), &t));
    EXPECT_EQ(t, NPCBehaviorType::Combat);
    ASSERT_TRUE(GameDefinitionLoader::parseNpcBehavior("combat", {{"weapon", "energy_blade_red"}}, &t));
    EXPECT_EQ(t, NPCBehaviorType::Combat) << "a melee weapon stays melee";
    EXPECT_FALSE(GameDefinitionLoader::parseNpcBehavior("berserk", nlohmann::json::object(), &t));
    EXPECT_EQ(t, NPCBehaviorType::Idle);
}

// Feedback 2026-12-18 (EndarSpire2): deaths respawned at the engine default (45,55,45), outside the level, and
// game.json player.spawnPoint was ignored. The loader now reports the respawn point: the authored spawnPoint, else
// the player's start; a malformed spawnPoint is refused at validation.
TEST(GameDefinitionTest, PlayerSpawnPointIsAuthoredOrThePlayersStart) {
    Phyxel::Core::EntityRegistry registry;
    std::vector<std::unique_ptr<StubEntity>> spawned;
    Phyxel::Core::GameSubsystems sub;
    sub.entityRegistry = &registry;
    sub.entitySpawner = [&](const std::string&, const glm::vec3& pos, const std::string&) -> Phyxel::Scene::Entity* {
        spawned.push_back(std::make_unique<StubEntity>());
        spawned.back()->setPosition(pos);
        return spawned.back().get();
    };
    nlohmann::json def = {{"name", "Spawn"},
                          {"player", {{"type", "stub"}, {"position", {{"x", 1.0}, {"y", 2.0}, {"z", 3.0}}}}}};
    auto start = Phyxel::Core::GameDefinitionLoader::load(def, sub);
    ASSERT_TRUE(start.playerSpawnPointSet);
    EXPECT_FALSE(start.playerSpawnPointAuthored);
    EXPECT_EQ(start.playerSpawnPoint, glm::vec3(1.0f, 2.0f, 3.0f));

    def["player"]["spawnPoint"] = {{"x", 15.4248}, {"y", 30.75}, {"z", 20.1215}};
    auto authored = Phyxel::Core::GameDefinitionLoader::load(def, sub);
    ASSERT_TRUE(authored.playerSpawnPointSet);
    EXPECT_TRUE(authored.playerSpawnPointAuthored);
    EXPECT_NEAR(authored.playerSpawnPoint.x, 15.4248f, 1e-4f);
    EXPECT_NEAR(authored.playerSpawnPoint.y, 30.75f, 1e-4f);
    EXPECT_TRUE(authored.toJson().contains("spawn_point"));

    def["player"]["spawnPoint"] = {{"x", 1.0}, {"y", "up"}};
    auto bad = Phyxel::Core::GameDefinitionLoader::validate(def);
    EXPECT_FALSE(bad.first);
    EXPECT_NE(bad.second.find("player.spawnPoint"), std::string::npos) << bad.second;
}

// A fill's from/to as [x, y, z] (how "world" from/to are written) used to read as all-zero corners: the floor was
// never placed and nothing said so (2026-12-19: a player fell through the "floor" of a test level). Both forms now
// place the same box; anything else fails loudly and is counted.
TEST(GameDefinitionTest, FillCornersAcceptArraysAndObjectsAlikeAndRefuseOtherShapes) {
    Phyxel::ChunkManager chunks;
    GameSubsystems subs;
    subs.chunkManager = &chunks;
    std::vector<std::pair<std::string, json>> calls;
    Phyxel::ChunkStreamingManager::setTodayWorldDisabled(true);
    GameDefinitionLoader::setSwitchedReady(true);
    GameDefinitionLoader::setSwitchedEdit([&](const std::string& a, const json& p, json& response) {
        calls.emplace_back(a, p);
        response = {{"success", true}, {"placed", 1}, {"changed", 1}, {"cells", 1}};
        return true;
    });
    auto run = [&](const json& from, const json& to) {
        calls.clear();
        const json def = {{"structures", json::array({
            {{"type", "fill"}, {"from", from}, {"to", to}, {"material", "Stone"}}})}};
        return GameDefinitionLoader::load(def, subs);
    };
    const auto objRes = run({{"x", 1}, {"y", 2}, {"z", 3}}, {{"x", 4}, {"y", 5}, {"z", 6}});
    const auto objCalls = calls;
    const auto arrRes = run(json::array({1, 2, 3}), json::array({4, 5, 6}));
    const auto arrCalls = calls;
    const auto badRes = run("nowhere", json::array({4, 5}));
    const auto badCalls = calls;

    GameDefinitionLoader::setSwitchedEdit({});
    GameDefinitionLoader::setSwitchedReady(false);
    Phyxel::ChunkStreamingManager::setTodayWorldDisabled(false);

    // The fill edits (the ledger bookkeeping calls and the ledger key, a hash of the authored JSON, differ by spelling).
    auto boxes = [](const std::vector<std::pair<std::string, json>>& cs) {
        std::vector<json> out;
        for (const auto& [a, p] : cs)
            if (p.contains("x1")) {
                json b = p;
                b.erase("ledger_key");
                out.push_back(b);
            }
        return out;
    };
    ASSERT_EQ(boxes(objCalls).size(), 1u) << "the object form places one box through the switched world";
    EXPECT_EQ(objRes.structuresFailed, 0);
    EXPECT_EQ(arrRes.structuresFailed, 0);
    EXPECT_EQ(boxes(arrCalls), boxes(objCalls)) << "an array fill places the same box as the object form";
    EXPECT_EQ(badRes.structuresFailed, 1) << "malformed corners are a counted failure, never a box at the origin";
    EXPECT_TRUE(boxes(badCalls).empty()) << "nothing is placed for malformed corners";
}

// A destructive reload pre-flights its templates (feedback 2026-12-21 skytest): every static template is sent as a DRY
// RUN (nothing painted) and each refusal is reported with its reason, so the reload can refuse before clearing.
TEST(GameDefinitionTest, PreflightDryRunsEveryStaticTemplateAndReportsRefusals) {
    Phyxel::ChunkManager chunks;
    GameSubsystems subs;
    subs.chunkManager = &chunks;
    std::vector<json> seen;
    Phyxel::ChunkStreamingManager::setTodayWorldDisabled(true);
    GameDefinitionLoader::setSwitchedEdit([&](const std::string& a, const json& p, json& response) {
        EXPECT_EQ(a, "spawn_template");
        seen.push_back(p);
        if (p.value("name", std::string()) == "too_big")
            response = {{"success", false}, {"fits", false}, {"error", "template extends outside the editable region"}};
        else
            response = {{"success", true}, {"dry_run", true}};
        return true;
    });
    const json def = {{"structures", json::array({
        {{"type", "template"}, {"name", "fits.voxel"}, {"position", json::array({1, 2, 3})}, {"snap", false}},
        {{"type", "template"}, {"template", "too_big"}, {"position", {{"x", 400}, {"y", 0}, {"z", 0}}}},
        {{"type", "template"}, {"template", "moving"}, {"dynamic", true}},
        {{"type", "fill"}, {"from", json::array({0, 0, 0})}, {"to", json::array({1, 1, 1})}, {"material", "Stone"}}
    })}};
    const auto problems = GameDefinitionLoader::preflightTemplates(def, subs);
    GameDefinitionLoader::setSwitchedEdit({});
    Phyxel::ChunkStreamingManager::setTodayWorldDisabled(false);

    ASSERT_EQ(seen.size(), 2u) << "static templates only";
    for (const auto& p : seen) EXPECT_TRUE(p.value("dry_run", false)) << p.dump();
    EXPECT_EQ(seen[0]["name"], "fits");
    EXPECT_FLOAT_EQ(seen[0]["position"]["z"].get<float>(), 3.0f) << "array positions are read";
    ASSERT_EQ(problems.size(), 1u);
    EXPECT_NE(problems[0].find("too_big"), std::string::npos);
    EXPECT_NE(problems[0].find("outside the editable region"), std::string::npos);
}

// Feedback 2026-12-28 LOTR_FOFTR: one switch turns off all ecology; misplaced or mistyped switches are refused.
TEST(GameDefinitionTest, EcologySwitchesResolveAndAreValidated) {
    using namespace Phyxel::Core::VoxFound;
    EXPECT_TRUE(bootFloraOn(nlohmann::json::object()));
    EXPECT_TRUE(bootFaunaOn(nlohmann::json::object()));
    EXPECT_FALSE(bootFloraOn({{"ecology", false}}));
    EXPECT_FALSE(bootFaunaOn({{"ecology", false}}));
    EXPECT_FALSE(bootFloraOn({{"flora", false}}));
    EXPECT_TRUE(bootFaunaOn({{"flora", false}})) << "flora alone keeps wildlife";
    EXPECT_FALSE(bootFaunaOn({{"fauna", false}}));
    EXPECT_TRUE(bootFloraOn({{"flora", {{"spacing", 3}}}})) << "a tuning object means flora on";

    using Phyxel::Core::GameDefinitionLoader;
    EXPECT_TRUE(GameDefinitionLoader::validate({{"world", {{"type", "Perlin"}, {"ecology", false}}}}).first);
    auto top = GameDefinitionLoader::validate({{"world", {{"type", "Perlin"}}}, {"flora", false}});
    EXPECT_FALSE(top.first);
    EXPECT_NE(top.second.find("belongs inside \"world\""), std::string::npos) << top.second;
    auto typed = GameDefinitionLoader::validate({{"world", {{"type", "Perlin"}, {"fauna", "no"}}}});
    EXPECT_FALSE(typed.first);
    EXPECT_NE(typed.second.find("world.fauna must be true or false"), std::string::npos) << typed.second;
}

// game.json "pickups" (feedback 2026-12-29 LOTR_FOFTR): checked by validate, each named by index.
TEST(GameDefinitionTest, PickupsAreValidatedWithTheirProblemNamed) {
    auto ok = GameDefinitionLoader::validate(json::parse(
        R"({"pickups":[{"id":"deed","item":"bag_end_deed","position":{"x":1,"y":2,"z":3}},
                       {"item":"key","position":[4,5,6],"yaw":90,"snap":false}]})"));
    EXPECT_TRUE(ok.first) << ok.second;
    auto noPos = GameDefinitionLoader::validate(json::parse(R"({"pickups":[{"item":"key"}]})"));
    EXPECT_FALSE(noPos.first);
    EXPECT_NE(noPos.second.find("position"), std::string::npos) << noPos.second;
    auto typo = GameDefinitionLoader::validate(json::parse(R"({"pickups":[{"item":"key","position":[0,0,0],"count":2}]})"));
    EXPECT_FALSE(typo.first);
    EXPECT_NE(typo.second.find("count"), std::string::npos) << typo.second;
    auto dup = GameDefinitionLoader::validate(json::parse(
        R"({"pickups":[{"id":"a","item":"k","position":[0,0,0]},{"id":"a","item":"k","position":[1,0,0]}]})"));
    EXPECT_FALSE(dup.first);
    EXPECT_NE(dup.second.find("duplicate"), std::string::npos) << dup.second;
    std::string id;
    EXPECT_EQ(GameDefinitionLoader::pickupProblem(json::parse(R"({"item":"key","position":[1,2,3]})"), &id), "");
    EXPECT_EQ(id, "key@1.000,2.000,3.000") << "no id: one from the item and position";
}

// EndarSpire2 2027-01-01: a character-creation menu stores player_appearance_id; the world scene's player spawns with
// the matching entry of player.appearances instead of the fixed animFile.
TEST(GameDefinitionTest, PlayerAppearanceFollowsTheStoryChoice) {
    Phyxel::Core::EntityRegistry registry;
    Phyxel::Story::StoryEngine story;
    std::vector<std::unique_ptr<StubEntity>> spawned;
    std::vector<std::string> rigs;
    Phyxel::Core::GameSubsystems sub;
    sub.entityRegistry = &registry;
    sub.storyEngine = &story;
    sub.entitySpawner = [&](const std::string&, const glm::vec3& pos, const std::string& anim) -> Phyxel::Scene::Entity* {
        rigs.push_back(anim);
        spawned.push_back(std::make_unique<StubEntity>());
        spawned.back()->setPosition(pos);
        return spawned.back().get();
    };
    nlohmann::json def = {{"name", "Chargen"},
                          {"player", {{"type", "stub"}, {"animFile", "resources/animated_characters/default.anim"},
                                      {"appearances", {{"scout_f", "resources/animated_characters/scout_f.anim"},
                                                       {"soldier_m", {{"animFile", "resources/animated_characters/soldier_m.anim"}}}}}}}};
    Phyxel::Core::GameDefinitionLoader::load(def, sub);
    ASSERT_EQ(rigs.size(), 1u);
    EXPECT_EQ(rigs.back(), "resources/animated_characters/default.anim") << "no choice -> the authored rig";

    registry.unregisterEntity("player");
    story.getWorldState().setVariable("player_appearance_id", std::string("scout_f"));
    Phyxel::Core::GameDefinitionLoader::load(def, sub);
    ASSERT_EQ(rigs.size(), 2u);
    EXPECT_EQ(rigs.back(), "resources/animated_characters/scout_f.anim");

    registry.unregisterEntity("player");
    story.getWorldState().setVariable("player_appearance_id", std::string("soldier_m"));
    Phyxel::Core::GameDefinitionLoader::load(def, sub);
    EXPECT_EQ(rigs.back(), "resources/animated_characters/soldier_m.anim");

    registry.unregisterEntity("player");
    story.getWorldState().setVariable("player_appearance_id", std::string("wookiee"));
    auto unknown = Phyxel::Core::GameDefinitionLoader::load(def, sub);
    EXPECT_EQ(rigs.back(), "resources/animated_characters/default.anim");
    bool warned = false;
    for (const auto& w : unknown.warnings) warned |= w.find("wookiee") != std::string::npos;
    EXPECT_TRUE(warned);
}

// Packaged smoke 2027-01-01: a player authored 1 m above a flat floor with no structures was held in the air for
// the whole 15 s stage hold (W did nothing). Restaged characters wait for the floor only while structures arrive.
TEST(GameDefinitionTest, RestageWaitsForTheFloorOnlyWhileStructuresArrive) {
    using Phyxel::Core::GameDefinitionLoader;
    EXPECT_FALSE(GameDefinitionLoader::restageWaitsForFloor(nlohmann::json()));
    EXPECT_FALSE(GameDefinitionLoader::restageWaitsForFloor(nlohmann::json::array()));
    EXPECT_FALSE(GameDefinitionLoader::restageWaitsForFloor(nlohmann::json::object()));
    EXPECT_TRUE(GameDefinitionLoader::restageWaitsForFloor(
        nlohmann::json::array({{{"template", "tavern"}, {"position", {0, 0, 0}}}})));
    EXPECT_TRUE(GameDefinitionLoader::restageWaitsForFloor(nlohmann::json{{"hall", {{"template", "hall"}}}}));
}
