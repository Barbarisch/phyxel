#pragma once

#include <functional>
#include <optional>
#include <string>
#include <nlohmann/json.hpp>

namespace Phyxel::Core {

/// Resolves a story variable by name; nullopt = not set.
using VariableResolver = std::function<std::optional<nlohmann::json>(const std::string&)>;

/// The one condition shape used by dialogue choices and world fixtures:
/// {"variable": name, one of "equals" / "not_equals" / "gte" / "lte" / "exists"}.
/// Empty / non-object condition = true. A condition with no variable is malformed and passes
/// (it never hides content by accident). Comparisons fail CLOSED when the variable is missing
/// or no resolver is given: an unearned story flag must hide what it gates. A variable with no
/// recognised operator reads as "exists".
inline bool evaluateVariableCondition(const nlohmann::json& condition, const VariableResolver& resolve) {
    if (!condition.is_object() || condition.empty()) return true;
    const std::string varName = condition.value("variable", "");
    if (varName.empty()) return true;

    std::optional<nlohmann::json> value;
    if (resolve) value = resolve(varName);

    if (condition.contains("exists")) {
        const bool wantExists = condition["exists"].is_boolean() ? condition["exists"].get<bool>() : true;
        return value.has_value() == wantExists;
    }
    if (!value.has_value()) return false;
    const nlohmann::json& v = *value;

    if (condition.contains("equals"))     return v == condition["equals"];
    if (condition.contains("not_equals")) return v != condition["not_equals"];
    if (condition.contains("gte")) {
        if (!v.is_number() || !condition["gte"].is_number()) return false;
        return v.get<double>() >= condition["gte"].get<double>();
    }
    if (condition.contains("lte")) {
        if (!v.is_number() || !condition["lte"].is_number()) return false;
        return v.get<double>() <= condition["lte"].get<double>();
    }
    return true;
}

} // namespace Phyxel::Core
