#pragma once
// docs/archive/VoxFoundMerge.md step 4: how the switched world's boot reads a game.json "world" block. Kept here so the
// reads are pinned by tests (VoxFoundBootConfigTest) -- a project's world block is user data, and the boot must
// read it the way main's GameDefinitionLoader does, never throw on a shape main accepts.
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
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
inline bool bootEcologyOn(const nlohmann::json& world) {   // world.ecology:false = no plants AND no wildlife
    const auto it = world.find("ecology");
    return it == world.end() || !it->is_boolean() || it->get<bool>();
}
inline bool bootFloraOn(const nlohmann::json& world) {
    if (!bootEcologyOn(world)) return false;
    const auto it = world.find("flora");
    return it == world.end() || !it->is_boolean() || it->get<bool>();
}
// world.fauna:false (or ecology:false): no biome wildlife spawns (feedback 2026-12-28 LOTR_FOFTR: flora:false left
// three wandering fauna NPCs in an authored world).
inline bool bootFaunaOn(const nlohmann::json& world) {
    if (!bootEcologyOn(world)) return false;
    const auto it = world.find("fauna");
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

// The chunk box a game definition's authored content needs (structures' fills and templates, the player, NPCs), or
// false when it names none. A world that lives only in its DB (no "world" object) boots the box of the DB's saved
// chunks; content placed outside it was clipped at a cold start while a live reload (which keeps the current region)
// placed it -- feedback 2026-12-17 (skytest). The boot unions this box in. Positions are metres; a template's extent
// is unknown here, so its box reaches 16 m past its origin on each axis (a template is placed from its min corner).
inline bool authoredContentChunkBox(const nlohmann::json& def, int (&lo)[3], int (&hi)[3]) {
    bool any = false;
    auto add = [&](double x, double y, double z) {
        const int c[3] = {int(std::floor(x / 32.0)), int(std::floor(y / 32.0)), int(std::floor(z / 32.0))};
        for (int k = 0; k < 3; ++k) {
            lo[k] = any ? std::min(lo[k], c[k]) : c[k];
            hi[k] = any ? std::max(hi[k], c[k]) : c[k];
        }
        any = true;
    };
    auto point = [](const nlohmann::json& p, double out[3]) {
        if (p.is_object() && p.contains("x") && p.contains("y") && p.contains("z") && p["x"].is_number() &&
            p["y"].is_number() && p["z"].is_number()) {
            out[0] = p["x"].get<double>(), out[1] = p["y"].get<double>(), out[2] = p["z"].get<double>();
            return true;
        }
        if (p.is_array() && p.size() == 3 && p[0].is_number() && p[1].is_number() && p[2].is_number()) {
            out[0] = p[0].get<double>(), out[1] = p[1].get<double>(), out[2] = p[2].get<double>();
            return true;
        }
        return false;
    };
    double a[3], b[3];
    if (def.contains("structures") && def["structures"].is_array())
        for (const auto& s : def["structures"]) {
            if (!s.is_object()) continue;
            if (s.contains("from") && s.contains("to") && point(s["from"], a) && point(s["to"], b)) {
                add(a[0], a[1], a[2]);
                add(b[0], b[1], b[2]);
            } else if (s.value("type", std::string()) == "heightfield" && s.contains("origin") &&
                       s["origin"].is_object() && s["origin"].contains("x") && s["origin"]["x"].is_number() &&
                       s["origin"].contains("z") && s["origin"]["z"].is_number() && s.contains("size") &&
                       s["size"].is_array() &&
                       s["size"].size() == 2 && s["size"][0].is_number() && s["size"][1].is_number()) {
                // A heightfield is in 1/8 m voxels: its columns span origin .. origin + size*cell, from base_y up to
                // each top (inline tops are read; a heights FILE is not opened here, so its box reaches base_y +
                // clear_above). skytest 2026-12-27: a scene of only terrain otherwise covered just the origin.
                const double cell = s.value("cell", 1), ox = s["origin"]["x"].get<double>(),
                             oz = s["origin"]["z"].get<double>(), baseY = s.value("base_y", 0);
                double topY = baseY + s.value("clear_above", 0);
                if (s.contains("heights") && s["heights"].is_array()) {
                    const double scale = s.value("height_scale", 1), offset = s.value("height_offset", 0);
                    for (const auto& h : s["heights"])
                        if (h.is_number()) topY = std::max(topY, offset + h.get<double>() * scale);
                }
                constexpr double kVoxelsPerMetre = 8.0;
                add(ox / kVoxelsPerMetre, baseY / kVoxelsPerMetre, oz / kVoxelsPerMetre);
                add((ox + s["size"][0].get<double>() * cell - 1.0) / kVoxelsPerMetre, topY / kVoxelsPerMetre,
                    (oz + s["size"][1].get<double>() * cell - 1.0) / kVoxelsPerMetre);
            } else if (s.contains("position") && point(s["position"], a)) {
                add(a[0], a[1], a[2]);
                add(a[0] + 16.0, a[1] + 16.0, a[2] + 16.0);
            }
        }
    if (def.contains("player") && def["player"].is_object() && def["player"].contains("position") &&
        point(def["player"]["position"], a))
        add(a[0], a[1], a[2]);
    if (def.contains("npcs") && def["npcs"].is_array())
        for (const auto& n : def["npcs"])
            if (n.is_object() && n.contains("position") && point(n["position"], a)) add(a[0], a[1], a[2]);
    return any;
}

}  // namespace Phyxel::Core::VoxFound
