#pragma once
// docs/archive/VoxFoundMerge.md step 4: how the switched world's boot reads a game.json "world" block. Kept here so the
// reads are pinned by tests (VoxFoundBootConfigTest) -- a project's world block is user data, and the boot must
// read it the way main's GameDefinitionLoader does, never throw on a shape main accepts.
#include <nlohmann/json.hpp>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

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

// Normalize a game-definition world into the switched-world boot contract. A
// fixed authored world owns an exact inclusive chunk box; centering a generic
// 4x2x4 window on the camera clips structures and silently changes play bounds.
inline nlohmann::json defaultBootWorldConfig(const nlohmann::json& worldOrNull) {
    nlohmann::json w = worldOrNull.is_object() ? worldOrNull : nlohmann::json::object();
    for (auto it = w.begin(); it != w.end();) it = it->is_null() ? w.erase(it) : std::next(it);
    if (w.contains("type") && w["type"].is_string()) {
        std::string t = w["type"].get<std::string>();
        for (size_t k = 0; k < t.size(); ++k)
            t[k] = char(k == 0 ? std::toupper(uint8_t(t[k])) : std::tolower(uint8_t(t[k])));
        w["type"] = t;
    }

    if (w.value("streaming", false) || w.contains("type")) {
        const bool stream = w.value("streaming", false);
        nlohmann::json v = {{"enabled", true}, {"size", {4, 2, 4}}, {"y_from", 0},
                            {"load_saved", true}, {"stream", stream}, {"default", true},
                            {"overlay_world_db", true}};
        const auto validCoord = [](const nlohmann::json& p) {
            return (p.is_array() && p.size() == 3 && p[0].is_number_integer() &&
                    p[1].is_number_integer() && p[2].is_number_integer()) ||
                   (p.is_object() && p.contains("x") && p.contains("y") && p.contains("z") &&
                    p["x"].is_number_integer() && p["y"].is_number_integer() &&
                    p["z"].is_number_integer());
        };
        if (!stream && w.contains("from") && w.contains("to") && validCoord(w["from"]) && validCoord(w["to"]))
            v["region"] = {{"from", w["from"]}, {"to", w["to"]}};
        w["voxfound"] = std::move(v);
    } else {
        w["voxfound"] = {{"enabled", true}, {"source", "world_db"}, {"load_saved", true},
                          {"stream", false}, {"default", true}};
    }
    return w;
}

}  // namespace Phyxel::Core::VoxFound
