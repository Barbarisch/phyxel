#include "core/WorldFixtures.h"

#include "core/PlacedObjectManager.h"
#include "utils/Logger.h"

#include <algorithm>
#include <cmath>

namespace Phyxel::Core {

namespace {
const char* kType = "fixture";
std::string anchorName(const std::string& id) { return "world_fixture_anchor_" + id; }
}

bool WorldFixtures::parse(const nlohmann::json& j, FixtureDef& out, std::string& why) {
    if (!j.is_object()) { why = "a fixture must be an object"; return false; }
    out = FixtureDef{};
    out.id = j.value("id", std::string());
    if (out.id.empty()) { why = "a fixture needs a string 'id'"; return false; }
    const auto& p = j.value("position", nlohmann::json());
    if (!p.is_object() || !p.contains("x") || !p.contains("y") || !p.contains("z")) {
        why = "fixture '" + out.id + "' needs a position {x, y, z}"; return false;
    }
    out.position = {p.value("x", 0.0f), p.value("y", 0.0f), p.value("z", 0.0f)};
    out.name = j.value("name", out.id);
    out.prompt = j.value("prompt", "Use " + out.name);
    out.radius = j.value("radius", 1.8f);
    out.viewAngleHalf = j.value("view_angle_half", 90.0f);
    if (!(out.radius > 0.0f) || out.radius > 16.0f) {
        why = "fixture '" + out.id + "': radius must be in (0, 16] m"; return false;
    }
    out.enabled = j.value("enabled", true);
    out.once = j.value("once", false);
    if (j.contains("enabled_if")) {
        if (!j["enabled_if"].is_object() || !j["enabled_if"].contains("variable")) {
            why = "fixture '" + out.id + "': enabled_if must be {variable, equals|not_equals|gte|lte|exists}"; return false;
        }
        out.enabledIf = j["enabled_if"];
    }
    out.actions = nlohmann::json::array();
    if (j.contains("dialogue")) {
        nlohmann::json sd = {{"type", "start_dialogue"}, {"speaker", j.value("speaker", out.name)}};
        if (j["dialogue"].is_string()) sd["file"] = j["dialogue"];
        else if (j["dialogue"].is_object()) sd["tree"] = j["dialogue"];
        else { why = "fixture '" + out.id + "': dialogue must be a file name or an inline tree"; return false; }
        out.actions.push_back(std::move(sd));
    }
    if (j.contains("actions")) {
        if (!j["actions"].is_array()) { why = "fixture '" + out.id + "': actions must be an array"; return false; }
        for (const auto& a : j["actions"]) {
            if (!a.is_object() || !a.contains("type") || !a["type"].is_string()) {
                why = "fixture '" + out.id + "': every action needs a string 'type'"; return false;
            }
            out.actions.push_back(a);
        }
    }
    if (out.actions.empty()) {
        why = "fixture '" + out.id + "' does nothing: give it a dialogue or actions"; return false;
    }
    return true;
}

void WorldFixtures::clear(PlacedObjectManager* placed) {
    if (placed)
        for (const auto& e : m_fixtures)
            if (!e.objectId.empty()) placed->remove(e.objectId);
    m_fixtures.clear();
}

int WorldFixtures::load(const nlohmann::json& defs, PlacedObjectManager& placed, std::vector<std::string>* warnings) {
    clear(&placed);
    auto warn = [&](const std::string& w) {
        LOG_WARN("WorldFixtures", "{}", w);
        if (warnings) warnings->push_back(w);
    };
    if (defs.is_null()) return 0;
    if (!defs.is_array()) { warn("'fixtures' must be an array"); return 0; }
    for (size_t i = 0; i < defs.size(); ++i) {
        FixtureDef def;
        std::string why;
        if (!parse(defs[i], def, why)) { warn("fixtures[" + std::to_string(i) + "]: " + why); continue; }
        if (find(def.id)) { warn("fixtures[" + std::to_string(i) + "]: duplicate id '" + def.id + "'"); continue; }
        InteractionPointDef point;
        point.pointId = "use";
        point.type = kType;
        point.interactionRadius = def.radius;
        point.viewAngleHalf = def.viewAngleHalf;
        placed.registerTemplateDefs(anchorName(def.id), {point});
        const glm::ivec3 bmin = glm::ivec3(glm::floor(def.position - glm::vec3(0.5f)));
        const glm::ivec3 bmax = glm::ivec3(glm::ceil(def.position + glm::vec3(0.5f)));
        const std::string objectId = placed.registerFixture(anchorName(def.id), def.position, 0, bmin, bmax);
        if (objectId.empty()) { warn("fixture '" + def.id + "': could not register its interaction point"); continue; }
        placed.setMetadata(objectId, "fixture_id", def.id);
        Entry e;
        e.def = def;
        e.objectId = objectId;
        e.enabled = def.enabled;
        m_fixtures.push_back(std::move(e));
    }
    LOG_INFO("WorldFixtures", "Loaded {} of {} fixture(s)", m_fixtures.size(), defs.size());
    return static_cast<int>(m_fixtures.size());
}

const WorldFixtures::Entry* WorldFixtures::find(const std::string& id) const {
    for (const auto& e : m_fixtures) if (e.def.id == id) return &e;
    return nullptr;
}
WorldFixtures::Entry* WorldFixtures::find(const std::string& id) {
    for (auto& e : m_fixtures) if (e.def.id == id) return &e;
    return nullptr;
}

bool WorldFixtures::available(const std::string& id, std::string* why) const {
    const Entry* e = find(id);
    auto no = [&](const std::string& w) { if (why) *why = w; return false; };
    if (!e) return no("no fixture '" + id + "'");
    if (!e->enabled) return no("fixture '" + id + "' is disabled");
    if (e->def.once && e->uses > 0) return no("fixture '" + id + "' is single-use and already used");
    if (!e->def.enabledIf.is_null() && !evaluateVariableCondition(e->def.enabledIf, m_resolve))
        return no("fixture '" + id + "': enabled_if " + e->def.enabledIf.dump() + " does not hold");
    return true;
}

bool WorldFixtures::use(const std::string& id, std::string* why) {
    if (!available(id, why)) return false;
    Entry* e = find(id);
    ++e->uses;
    const nlohmann::json actions = e->def.actions;  // copy: an action may reload fixtures
    const int uses = e->uses;
    if (m_run)
        for (const auto& a : actions) m_run(a, "fixture:" + id);
    if (m_emit) m_emit("fixture_used", {{"fixture", id}, {"uses", uses}});
    return true;
}

bool WorldFixtures::setEnabled(const std::string& id, bool enabled) {
    Entry* e = find(id);
    if (!e) return false;
    e->enabled = enabled;
    return true;
}

std::string WorldFixtures::idForObject(const std::string& objectId) const {
    for (const auto& e : m_fixtures) if (e.objectId == objectId) return e.def.id;
    return {};
}

std::string WorldFixtures::promptFor(const std::string& id) const {
    const Entry* e = find(id);
    return e ? e->def.prompt : std::string();
}

nlohmann::json WorldFixtures::stateJson() const {
    nlohmann::json out = nlohmann::json::array();
    for (const auto& e : m_fixtures) out.push_back({{"id", e.def.id}, {"enabled", e.enabled}, {"uses", e.uses}});
    return out;
}

void WorldFixtures::applyState(const nlohmann::json& state) {
    if (!state.is_array()) return;
    for (const auto& s : state) {
        if (!s.is_object()) continue;
        if (Entry* e = find(s.value("id", std::string()))) {
            e->enabled = s.value("enabled", e->enabled);
            e->uses = std::max(0, s.value("uses", e->uses));
        }
    }
}

nlohmann::json WorldFixtures::list() const {
    nlohmann::json out = nlohmann::json::array();
    for (const auto& e : m_fixtures) {
        std::string why;
        const bool ok = available(e.def.id, &why);
        nlohmann::json f = {{"id", e.def.id}, {"name", e.def.name}, {"prompt", e.def.prompt},
                            {"object_id", e.objectId},
                            {"position", {{"x", e.def.position.x}, {"y", e.def.position.y}, {"z", e.def.position.z}}},
                            {"radius", e.def.radius}, {"enabled", e.enabled}, {"once", e.def.once},
                            {"uses", e.uses}, {"available", ok}, {"actions", e.def.actions}};
        if (!e.def.enabledIf.is_null()) f["enabled_if"] = e.def.enabledIf;
        if (!ok) f["unavailable_reason"] = why;
        out.push_back(std::move(f));
    }
    return out;
}

nlohmann::json WorldFixtures::api(const std::string& action, const nlohmann::json& params) {
    if (action == "fixtures") return {{"success", true}, {"fixtures", list()}};
    const std::string id = params.value("id", std::string());
    if (action == "fixtures/use") {
        std::string why;
        if (!use(id, &why)) return {{"success", false}, {"error", why}};
        return {{"success", true}, {"fixture", id}, {"uses", find(id) ? find(id)->uses : 0}};
    }
    if (action == "fixtures/set_enabled") {
        if (!params.contains("enabled") || !params["enabled"].is_boolean())
            return {{"success", false}, {"error", "set_enabled needs a boolean 'enabled'"}};
        if (!setEnabled(id, params["enabled"].get<bool>()))
            return {{"success", false}, {"error", "no fixture '" + id + "'"}};
        return {{"success", true}, {"fixture", id}, {"enabled", params["enabled"]}};
    }
    return {{"success", false}, {"error", "unknown fixtures action '" + action + "'"},
            {"valid", {"fixtures", "fixtures/use", "fixtures/set_enabled"}}};
}

} // namespace Phyxel::Core
