#pragma once
// docs/archive/VoxFoundMerge.md step 4: how the switched world's boot reads a game.json "world" block. Kept here so the
// reads are pinned by tests (VoxFoundBootConfigTest) -- a project's world block is user data, and the boot must
// read it the way main's GameDefinitionLoader does, never throw on a shape main accepts.
#include <nlohmann/json.hpp>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace Phyxel::Core::VoxFound {

// world.flora: main's loader never reads this key (flora is always on for height worlds; tuning goes through
// world.floraOverride), so a bool is honoured and anything else -- absent, or an object such as DenseForestPerf's
// {"spacing":3,"density":0.95} -- means flora ON.
inline bool bootFloraOn(const nlohmann::json& world) {
    const auto it = world.find("flora");
    return it == world.end() || !it->is_boolean() || it->get<bool>();
}

// The project's game definition as the boot reads it. null = no switched boot (no project here). A game.json is
// parsed (a UTF-8 BOM skipped; a parse error throws, reported by the caller). No game.json but a worlds/ folder beside
// it (AxeChopTest, DamageLab, GrassLookLab: engine.json + worlds/ only) = an EMPTY definition: main opens such a
// project from its DB, so the boot takes the DB-only rule (no "world" object: source world_db).
inline nlohmann::json readBootGameDefinition(const std::filesystem::path& gameJson) {
    std::ifstream gin(gameJson, std::ios::binary);
    if (!gin) {
        std::error_code ec;
        return std::filesystem::is_directory(gameJson.parent_path() / "worlds", ec) ? nlohmann::json::object()
                                                                                     : nlohmann::json(nullptr);
    }
    std::string text((std::istreambuf_iterator<char>(gin)), std::istreambuf_iterator<char>());
    if (text.size() >= 3 && uint8_t(text[0]) == 0xEF && uint8_t(text[1]) == 0xBB && uint8_t(text[2]) == 0xBF)
        text.erase(0, 3);   // a UTF-8 BOM (PowerShell writes one)
    return nlohmann::json::parse(text);
}

}  // namespace Phyxel::Core::VoxFound
