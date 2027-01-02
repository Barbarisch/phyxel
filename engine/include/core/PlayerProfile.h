#pragma once

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>
#include <string>
#include <sqlite3.h>

#include "core/ActionBar.h"
#include "core/SlainLedger.h"

namespace Phyxel {
namespace Core {

class PlayerProfile {
public:
    // Camera state
    glm::vec3 cameraPosition{50.0f, 50.0f, 50.0f};
    float cameraYaw = -135.0f;
    float cameraPitch = -30.0f;
    /// Camera mode/rig at save ("first_person" | "third_person" | "free" | a gameplay rig name). Empty = not saved
    /// (every save before 2026-12-26): a load leaves the current mode alone.
    std::string cameraMode;

    // Player character transform (feedback EndarSpire2 2026-12-26: save_player never stored it). Absent in older
    // saves -> hasPlayerTransform false and a load does not move the player.
    bool hasPlayerTransform = false;
    glm::vec3 playerPosition{0.0f};
    float playerYaw = 0.0f;   ///< radians, AnimatedVoxelCharacter::getYaw

    // Health state
    float health = 100.0f;
    float maxHealth = 100.0f;

    // Respawn state
    glm::vec3 spawnPoint{16.0f, 25.0f, 16.0f};
    int deathCount = 0;

    // Inventory (stored as JSON blob)
    nlohmann::json inventoryData = nlohmann::json::array();
    // Stable authored loot-container state (contents + lock/open/one-shot flags).
    nlohmann::json containerData = nlohmann::json::array();
    // game.json "fixtures" state (WorldFixtures::stateJson: [{id, enabled, uses}]).
    nlohmann::json fixtureData = nlohmann::json::array();
    std::string equippedMainHand;
    /// The player's armour/off slots the equipment screen fills (EquipmentSlots::toJson; core/EquipmentScreen.h).
    nlohmann::json equipmentData = nlohmann::json::object();
    /// Coins (CurrencySystem::Coins as json) - gold is money, not an inventory item.
    nlohmann::json currencyData = nlohmann::json::object();

    // Progression (StandaloneParityGaps.md — the save-format expansion):
    // XP + total level round-trip so a shipped game's character growth
    // survives relaunch. The host re-levels the sheet up to `level` on load.
    int xp = 0;
    int level = 1;

    // Action-bar layout (G-150). The player arranges the bar by dragging; without this
    // the arrangement would not survive a relaunch and arranging it would be pointless.
    ActionBar actionBar;
    /// G-171: authored NPCs the player has killed, per scene, so a re-entered scene does not
    /// re-spawn them. Consulted by GameDefinitionLoader::loadNPCs through GameSubsystems.
    SlainLedger slain;
    /// Checkpoint (EndarSpire2 2026-12-27): story state (StoryEngine::saveState: typed variables, factions,
    /// characters, director), objectives (ObjectiveTracker::toJson) and the scene the save was made in.
    /// Null / empty in saves written before them -- load reports them as not restored.
    nlohmann::json storyData;
    nlohmann::json objectiveData;
    std::string sceneId;
    /// The once:true triggers that had fired (TriggerSystem::firedOnceIds), so loading the checkpoint does not replay
    /// a consumed opening (EndarSpire2 2027-01-02). Empty in older saves.
    std::vector<std::string> firedTriggers;

    nlohmann::json toJson() const {
        return {
            {"camera", {
                {"x", cameraPosition.x}, {"y", cameraPosition.y}, {"z", cameraPosition.z},
                {"yaw", cameraYaw}, {"pitch", cameraPitch}, {"mode", cameraMode}
            }},
            {"player", hasPlayerTransform
                ? nlohmann::json{{"x", playerPosition.x}, {"y", playerPosition.y}, {"z", playerPosition.z},
                                 {"yaw", playerYaw}}
                : nlohmann::json(nullptr)},
            {"health", health},
            {"maxHealth", maxHealth},
            {"spawnPoint", {{"x", spawnPoint.x}, {"y", spawnPoint.y}, {"z", spawnPoint.z}}},
            {"deathCount", deathCount},
            {"inventory", inventoryData},
            {"containers", containerData},
            {"fixtures", fixtureData},
            {"equippedMainHand", equippedMainHand},
            {"equipment", equipmentData},
            {"currency", currencyData},
            {"xp", xp},
            {"level", level},
            {"actionBar", actionBar.toJson()},
            {"slainNpcs", slain.toJson()},
            {"story", storyData},
            {"objectives", objectiveData},
            {"scene", sceneId},
            {"firedTriggers", firedTriggers}
        };
    }

    void fromJson(const nlohmann::json& j) {
        if (j.contains("camera")) {
            auto& c = j["camera"];
            cameraPosition = glm::vec3(c.value("x", 50.0f), c.value("y", 50.0f), c.value("z", 50.0f));
            cameraYaw = c.value("yaw", -135.0f);
            cameraPitch = c.value("pitch", -30.0f);
            cameraMode = c.value("mode", std::string());
        } else {
            cameraMode.clear();
        }
        hasPlayerTransform = j.contains("player") && j["player"].is_object();
        if (hasPlayerTransform) {
            const auto& p = j["player"];
            playerPosition = glm::vec3(p.value("x", 0.0f), p.value("y", 0.0f), p.value("z", 0.0f));
            playerYaw = p.value("yaw", 0.0f);
        }
        health = j.value("health", 100.0f);
        maxHealth = j.value("maxHealth", 100.0f);
        if (j.contains("spawnPoint")) {
            auto& s = j["spawnPoint"];
            spawnPoint = glm::vec3(s.value("x", 16.0f), s.value("y", 25.0f), s.value("z", 16.0f));
        }
        deathCount = j.value("deathCount", 0);
        if (j.contains("inventory")) {
            inventoryData = j["inventory"];
        }
        if (j.contains("containers")) {
            containerData = j["containers"];
        }
        if (j.contains("fixtures")) fixtureData = j["fixtures"];
        equipmentData = j.contains("equipment") && j["equipment"].is_object() ? j["equipment"]
                                                                               : nlohmann::json::object();
        equippedMainHand = j.value("equippedMainHand", std::string());
        if (j.contains("currency") && j["currency"].is_object())
            currencyData = j["currency"];
        xp    = j.value("xp", 0);
        level = j.value("level", 1);
        // Absent in every save written before G-150: loads as "never arranged", which is
        // the signal for the host to lay out the default bar.
        if (j.contains("actionBar")) actionBar.fromJson(j["actionBar"]);
        else                         actionBar = ActionBar{};
        // Absent in every save written before G-171: nothing recorded, everyone spawns.
        if (j.contains("slainNpcs")) slain.fromJson(j["slainNpcs"]);
        else                         slain.clear();
        storyData     = j.contains("story") ? j["story"] : nlohmann::json();
        objectiveData = j.contains("objectives") ? j["objectives"] : nlohmann::json();
        sceneId       = j.value("scene", std::string());
        firedTriggers.clear();
        if (j.contains("firedTriggers") && j["firedTriggers"].is_array())
            for (const auto& id : j["firedTriggers"])
                if (id.is_string()) firedTriggers.push_back(id.get<std::string>());
    }

    bool saveToDb(sqlite3* db, const std::string& playerId = "default") const {
        if (!db) return false;

        const char* createSql = R"(
            CREATE TABLE IF NOT EXISTS player_state (
                player_id TEXT PRIMARY KEY,
                profile_json TEXT NOT NULL,
                modified_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
            );
        )";
        char* err = nullptr;
        sqlite3_exec(db, createSql, nullptr, nullptr, &err);
        if (err) { sqlite3_free(err); return false; }

        const char* upsertSql = R"(
            INSERT OR REPLACE INTO player_state (player_id, profile_json, modified_at)
            VALUES (?, ?, datetime('now'));
        )";
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db, upsertSql, -1, &stmt, nullptr) != SQLITE_OK) return false;

        std::string jsonStr = toJson().dump();
        sqlite3_bind_text(stmt, 1, playerId.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, jsonStr.c_str(), -1, SQLITE_TRANSIENT);

        bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
        sqlite3_finalize(stmt);
        return ok;
    }

    bool loadFromDb(sqlite3* db, const std::string& playerId = "default") {
        if (!db) return false;

        // Ensure table exists (no-op if already there)
        const char* createSql = R"(
            CREATE TABLE IF NOT EXISTS player_state (
                player_id TEXT PRIMARY KEY,
                profile_json TEXT NOT NULL,
                modified_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP
            );
        )";
        sqlite3_exec(db, createSql, nullptr, nullptr, nullptr);

        const char* selectSql = "SELECT profile_json FROM player_state WHERE player_id = ?;";
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db, selectSql, -1, &stmt, nullptr) != SQLITE_OK) return false;

        sqlite3_bind_text(stmt, 1, playerId.c_str(), -1, SQLITE_TRANSIENT);

        bool ok = false;
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const char* text = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
            if (text) {
                auto j = nlohmann::json::parse(text, nullptr, false);
                if (!j.is_discarded()) {
                    fromJson(j);
                    ok = true;
                }
            }
        }
        sqlite3_finalize(stmt);
        return ok;
    }
};

} // namespace Core
} // namespace Phyxel
