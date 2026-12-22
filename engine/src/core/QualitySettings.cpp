#include "core/QualitySettings.h"

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <vector>

namespace Phyxel::Core {

using nlohmann::json;

namespace {

enum class Kind : uint8_t { Bool, Int, Float };

template <typename T>
constexpr Kind kindOf() {
    return std::is_same_v<T, bool> ? Kind::Bool : (std::is_integral_v<T> ? Kind::Int : Kind::Float);
}

struct KnobDesc {
    const char* name;
    Kind kind;
    double lo, hi;
    double tierValue[static_cast<int>(QualityTier::Count)];
    const char* unit;
    const char* phase;
    bool wired;
    const char* doc;
};

constexpr int kN = QualitySettings::kKnobCount;

const KnobDesc kKnobs[kN] = {
#define PHX_Q_DESC(type, field, name, lo, hi, m, a, b, c, d, unit, phase, wired, doc)                      \
    {name, kindOf<type>(), double(lo), double(hi), {double(m), double(a), double(b), double(c), double(d)}, \
     unit, phase, wired, doc},
    PHX_QUALITY_KNOBS(PHX_Q_DESC)
#undef PHX_Q_DESC
};

template <typename T>
T fromDouble(double v) {
    if constexpr (std::is_same_v<T, bool>) return v != 0.0;
    else if constexpr (std::is_integral_v<T>) return static_cast<T>(std::llround(v));
    else return static_cast<T>(v);
}

void setField(QualityKnobs& k, int index, double v) {
    int i = 0;
#define PHX_Q_SET(type, field, ...) if (index == i++) { k.field = fromDouble<type>(v); return; }
    PHX_QUALITY_KNOBS(PHX_Q_SET)
#undef PHX_Q_SET
}

double getField(const QualityKnobs& k, int index) {
    int i = 0;
#define PHX_Q_GET(type, field, ...) if (index == i++) return static_cast<double>(k.field);
    PHX_QUALITY_KNOBS(PHX_Q_GET)
#undef PHX_Q_GET
    return 0.0;
}

int findKnob(const std::string& name) {
    for (int i = 0; i < kN; ++i)
        if (name == kKnobs[i].name) return i;
    return -1;
}

json toJson(Kind kind, double v) {
    switch (kind) {
        case Kind::Bool: return v != 0.0;
        case Kind::Int: return static_cast<int64_t>(std::llround(v));
        default: return static_cast<float>(v);  // knobs are stored as float; echo what is stored
    }
}

const char* kindName(Kind k) { return k == Kind::Bool ? "bool" : (k == Kind::Int ? "int" : "float"); }

// Reads one override value. A bool knob takes only a JSON boolean and a numeric knob only a JSON
// number (an int knob only a whole one): a silent 1 -> true or 2.7 -> 3 hides a caller's mistake.
// Numeric values are clamped to [lo, hi]; a non-finite value is refused.
bool readValue(const KnobDesc& d, const json& v, double& out, bool& clamped, std::string& why) {
    clamped = false;
    if (d.kind == Kind::Bool) {
        if (!v.is_boolean()) { why = "expects a boolean"; return false; }
        out = v.get<bool>() ? 1.0 : 0.0;
        return true;
    }
    if (!v.is_number()) { why = d.kind == Kind::Int ? "expects an integer" : "expects a number"; return false; }
    double x = v.get<double>();
    if (!std::isfinite(x)) { why = "must be finite"; return false; }
    if (d.kind == Kind::Int && x != std::floor(x)) { why = "expects an integer"; return false; }
    const double c = std::clamp(x, d.lo, d.hi);
    clamped = (c != x);
    // Store what a float knob can hold, so the echo equals the value in use.
    out = d.kind == Kind::Float ? static_cast<double>(static_cast<float>(c)) : c;
    return true;
}

}  // namespace

QualitySettings& QualitySettings::instance() {
    static QualitySettings s;
    return s;
}

const char* QualitySettings::tierName(QualityTier t) {
    switch (t) {
        case QualityTier::Moonshot: return "moonshot";
        case QualityTier::T30: return "30";
        case QualityTier::T60: return "60";
        case QualityTier::T120: return "120";
        case QualityTier::Above: return "above";
        default: return "?";
    }
}

bool QualitySettings::parseTier(const std::string& s, QualityTier& out) {
    for (int i = 0; i < static_cast<int>(QualityTier::Count); ++i) {
        if (s == tierName(static_cast<QualityTier>(i))) {
            out = static_cast<QualityTier>(i);
            return true;
        }
    }
    return false;
}

QualityKnobs QualitySettings::tierValues(QualityTier t) {
    QualityKnobs k;
    const int ti = static_cast<int>(t);
    if (ti < 0 || ti >= static_cast<int>(QualityTier::Count)) return k;
    for (int i = 0; i < kN; ++i) setField(k, i, kKnobs[i].tierValue[ti]);
    return k;
}

void QualitySettings::resolve() {
    m_resolved = tierValues(m_tier);
    for (int i = 0; i < kN; ++i)
        if (m_hasOverride[i]) setField(m_resolved, i, m_override[i]);
}

void QualitySettings::setTier(QualityTier t) {
    if (static_cast<int>(t) >= static_cast<int>(QualityTier::Count)) return;
    m_tier = t;
    resolve();
}

void QualitySettings::reset() {
    m_tier = kDefaultTier;
    m_hasOverride.fill(false);
    m_override.fill(0.0);
    resolve();
}

json QualitySettings::describe() const {
    json out;
    out["tier"] = tierName(m_tier);
    out["default_tier"] = tierName(kDefaultTier);
    json tiers = json::array();
    for (int i = 0; i < static_cast<int>(QualityTier::Count); ++i)
        tiers.push_back(tierName(static_cast<QualityTier>(i)));
    out["tiers"] = tiers;

    json overrides = json::object();
    json knobs = json::object();
    const int ti = static_cast<int>(m_tier);
    for (int i = 0; i < kN; ++i) {
        const KnobDesc& d = kKnobs[i];
        json k;
        k["value"] = toJson(d.kind, getField(m_resolved, i));
        k["source"] = m_hasOverride[i] ? "override" : "tier";
        k["tier_value"] = toJson(d.kind, d.tierValue[ti]);
        k["type"] = kindName(d.kind);
        k["unit"] = d.unit;
        k["phase"] = d.phase;
        k["wired"] = d.wired;
        k["doc"] = d.doc;
        if (d.kind != Kind::Bool) {
            k["min"] = toJson(d.kind, d.lo);
            k["max"] = toJson(d.kind, d.hi);
        }
        knobs[d.name] = std::move(k);
        if (m_hasOverride[i]) overrides[d.name] = toJson(d.kind, m_override[i]);
    }
    out["overrides"] = std::move(overrides);
    out["knobs"] = std::move(knobs);
    return out;
}

json QualitySettings::apply(const json& params) {
    auto refuse = [this](const std::string& why) {
        json r = describe();
        r["applied"] = false;
        r["error"] = why;
        return r;
    };
    if (!params.is_object()) return refuse("body must be a JSON object");

    // Validate everything first; nothing is applied unless all of it is good.
    for (auto it = params.begin(); it != params.end(); ++it) {
        const std::string& key = it.key();
        if (key != "tier" && key != "overrides" && key != "clear_overrides")
            return refuse("unknown field '" + key + "' (tier, overrides, clear_overrides)");
    }

    bool clearAll = false;
    if (params.contains("clear_overrides")) {
        if (!params["clear_overrides"].is_boolean()) return refuse("clear_overrides expects a boolean");
        clearAll = params["clear_overrides"].get<bool>();
    }

    QualityTier newTier = m_tier;
    if (params.contains("tier")) {
        const json& t = params["tier"];
        if (!t.is_string() || !parseTier(t.get<std::string>(), newTier))
            return refuse("tier must be one of the strings \"moonshot\", \"30\", \"60\", \"120\", \"above\"");
    }

    struct Change { int index; bool clear; double value; };
    std::vector<Change> changes;
    json clampedNames = json::array();
    if (params.contains("overrides")) {
        const json& o = params["overrides"];
        if (!o.is_object()) return refuse("overrides must be an object of knob name -> value or null");
        for (auto it = o.begin(); it != o.end(); ++it) {
            const int idx = findKnob(it.key());
            if (idx < 0) return refuse("unknown knob '" + it.key() + "'");
            if (it.value().is_null()) {
                changes.push_back({idx, true, 0.0});
                continue;
            }
            double v = 0.0;
            bool clamped = false;
            std::string why;
            if (!readValue(kKnobs[idx], it.value(), v, clamped, why))
                return refuse("knob '" + it.key() + "' " + why);
            if (clamped) clampedNames.push_back(it.key());
            changes.push_back({idx, false, v});
        }
    }

    if (clearAll) {
        m_hasOverride.fill(false);
        m_override.fill(0.0);
    }
    m_tier = newTier;
    for (const Change& c : changes) {
        m_hasOverride[c.index] = !c.clear;
        m_override[c.index] = c.clear ? 0.0 : c.value;
    }
    resolve();

    json r = describe();
    r["applied"] = true;
    r["clamped"] = std::move(clampedNames);
    return r;
}

}  // namespace Phyxel::Core
