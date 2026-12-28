#pragma once
// Project-defined damage types (feedback 2026-12-24, EndarSpire2): a game names its own damage types -- with a
// label and aliases -- next to the built-in tabletop list, so a weapon's "Energy" keeps its exact meaning in
// strikes, resistances and readback instead of being reported as an unknown name or approximated as Lightning.
//
// game.json:  "damageTypes": ["Energy", {"id": "Ion", "label": "Ion", "aliases": ["ion_burst", "EMP"]}]
//
// Resolution order for a name (case-insensitive): a built-in DamageType -> "builtin"; a project id or alias ->
// "project" (the canonical id is returned); otherwise "unregistered" (kept verbatim, as before).
// One registry per loaded game definition: the loader clears and refills it on every load/reload.

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>
#include "core/DamageTypes.h"

namespace Phyxel {
namespace Core {

class DamageTypeRegistry {
public:
    struct Entry {
        std::string id;
        std::string label;
        std::vector<std::string> aliases;
    };

    static DamageTypeRegistry& instance() { static DamageTypeRegistry r; return r; }

    void clear() { m_entries.clear(); }
    bool empty() const { return m_entries.empty(); }
    const std::vector<Entry>& entries() const { return m_entries; }

    static std::string lower(std::string s) {
        for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }

    static bool isBuiltin(const std::string& name, std::string* canonical = nullptr) {
        try {
            const std::string c = damageTypeToString(damageTypeFromString(name.c_str()));
            if (canonical) *canonical = c;
            return true;
        } catch (...) { return false; }
    }

    /// "builtin" | "project" | "unregistered"; canonical = the name to use (built-in spelling / project id / as given).
    std::string resolve(const std::string& name, std::string& canonical) const {
        if (isBuiltin(name, &canonical)) return "builtin";
        const std::string l = lower(name);
        for (const auto& e : m_entries) {
            if (lower(e.id) == l) { canonical = e.id; return "project"; }
            for (const auto& a : e.aliases)
                if (lower(a) == l) { canonical = e.id; return "project"; }
        }
        canonical = name;
        return "unregistered";
    }

    /// Canonical name for resistance matching (aliases fold onto their id; built-ins keep their spelling).
    std::string canonical(const std::string& name) const { std::string c; resolve(name, c); return c; }

    /// Replace the registry from game.json "damageTypes". Returns one message per refused entry (the rest load).
    std::vector<std::string> load(const nlohmann::json& list) {
        clear();
        std::vector<std::string> errors;
        if (list.is_null()) return errors;
        if (!list.is_array()) { errors.push_back("damageTypes must be an array of names or {id, label, aliases}"); return errors; }
        for (size_t i = 0; i < list.size(); ++i) {
            const auto& j = list[i];
            const std::string at = "damageTypes[" + std::to_string(i) + "]";
            Entry e;
            if (j.is_string()) e.id = j.get<std::string>();
            else if (j.is_object()) {
                if (!j.contains("id") || !j["id"].is_string()) { errors.push_back(at + ": needs a string \"id\""); continue; }
                e.id = j["id"].get<std::string>();
                if (j.contains("label") && j["label"].is_string()) e.label = j["label"].get<std::string>();
                if (j.contains("aliases")) {
                    if (!j["aliases"].is_array()) { errors.push_back(at + ".aliases must be an array of names"); continue; }
                    for (const auto& a : j["aliases"])
                        if (a.is_string() && !a.get<std::string>().empty()) e.aliases.push_back(a.get<std::string>());
                }
                for (auto it = j.begin(); it != j.end(); ++it)
                    if (it.key() != "id" && it.key() != "label" && it.key() != "aliases")
                        errors.push_back(at + "." + it.key() + ": unknown key (known: id, label, aliases); ignored");
            } else { errors.push_back(at + ": must be a name or {id, label, aliases}"); continue; }
            if (e.id.empty()) { errors.push_back(at + ": id must not be empty"); continue; }
            if (e.label.empty()) e.label = e.id;
            std::string clash;
            if (isBuiltin(e.id, &clash)) { errors.push_back(at + ": '" + e.id + "' is already the built-in type '" + clash + "'"); continue; }
            bool bad = false;
            auto taken = [&](const std::string& n) -> std::string {
                const std::string l = lower(n);
                for (const auto& o : m_entries) {
                    if (lower(o.id) == l) return o.id;
                    for (const auto& a : o.aliases) if (lower(a) == l) return o.id;
                }
                return {};
            };
            if (const auto t = taken(e.id); !t.empty()) { errors.push_back(at + ": '" + e.id + "' is already declared (by '" + t + "')"); bad = true; }
            std::vector<std::string> kept;
            for (const auto& a : e.aliases) {
                std::string b;
                if (isBuiltin(a, &b)) { errors.push_back(at + ".aliases: '" + a + "' is the built-in type '" + b + "'; dropped"); continue; }
                if (const auto t = taken(a); !t.empty()) { errors.push_back(at + ".aliases: '" + a + "' already names '" + t + "'; dropped"); continue; }
                if (lower(a) == lower(e.id)) continue;
                kept.push_back(a);
            }
            if (bad) continue;
            e.aliases = kept;
            m_entries.push_back(std::move(e));
        }
        return errors;
    }

    nlohmann::json toJson() const {
        nlohmann::json out = nlohmann::json::array();
        for (const auto& e : m_entries) out.push_back({{"id", e.id}, {"label", e.label}, {"aliases", e.aliases}});
        return out;
    }

    /// Validation of a candidate definition uses ITS damageTypes without replacing the live game's.
    struct Scope {
        std::vector<Entry> saved;
        std::vector<std::string> errors;
        bool active = false;
        explicit Scope(const nlohmann::json& definition) {
            if (!definition.is_object() || !definition.contains("damageTypes")) return;
            saved = instance().m_entries;
            errors = instance().load(definition["damageTypes"]);
            active = true;
        }
        ~Scope() { if (active) instance().m_entries = saved; }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
    };

private:
    std::vector<Entry> m_entries;
};

} // namespace Core
} // namespace Phyxel
