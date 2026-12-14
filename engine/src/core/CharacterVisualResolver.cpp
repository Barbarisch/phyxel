#include "core/CharacterVisualResolver.h"
#include "core/RaceDefinition.h"
#include "scene/AppearancePresetRegistry.h"
#include "scene/CharacterPartRegistry.h"
#include "utils/Logger.h"

#include <algorithm>

namespace Phyxel {
namespace Core {

namespace {

constexpr const char* kDefaultAnimFile = "resources/animated_characters/humanoid.anim";

Scene::MorphologyType morphologyFromAnimFile(const std::string& animFile) {
    std::string lower = animFile;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
    // creature_forge rigs (forge_ prefix) author their bones to satisfy
    // detectMorphology — defer like *_meshy below, BEFORE the substring
    // guesses: forge_boar has no morphology substring and would otherwise
    // be stamped Humanoid, while a forge biped named after an animal would
    // be mis-stamped by the animal word.
    if (lower.find("forge_") != std::string::npos)  return Scene::MorphologyType::Unknown;
    if (lower.find("wolf") != std::string::npos)   return Scene::MorphologyType::Quadruped;
    if (lower.find("spider") != std::string::npos) return Scene::MorphologyType::Arachnid;
    if (lower.find("dragon") != std::string::npos) return Scene::MorphologyType::Dragon;
    // Meshy-imported rigs (naming convention *_meshy) carry their own bone
    // markers (frontleg/backleg) — leave Unknown so detectMorphology decides
    // at load instead of stamping Humanoid here, which would suppress it and
    // route the rig to the wrong body plan (live-caught: bear_meshy spawned
    // with zero segment boxes).
    if (lower.find("_meshy") != std::string::npos) return Scene::MorphologyType::Unknown;
    // A2 (2026-09-29): the default is UNKNOWN, not Humanoid. Stamping Humanoid here
    // suppressed detectMorphology() at load, so every rig without a name marker
    // (deer, alpaca, stag, quad_husky, the Quaternius monsters...) adopted humanoid.json
    // and its plan clip vocabulary (Gallop, Idle_HitReact1, Death) was unreachable —
    // live-caught as a deer flinching into `Idle`. Unknown lets the skeleton decide
    // (BodyPlanScope.NpcResolvedRigsAdoptTheirScopedPlanAtRuntime); humanoids still
    // detect as Humanoid from their Hips marker, so the seeded palette is unchanged.
    return Scene::MorphologyType::Unknown;
}

/// Deterministically pick a skin tone from a race palette by NPC name.
void applyPaletteSkinTone(const nlohmann::json& palette, const std::string& name,
                          Scene::CharacterAppearance& app) {
    if (!palette.is_object() || !palette.contains("skinTones")) return;
    const auto& tones = palette["skinTones"];
    if (!tones.is_array() || tones.empty()) return;

    size_t idx = std::hash<std::string>{}(name + "_skin") % tones.size();
    const auto& t = tones[idx];
    app.skinColor = glm::vec4(
        t.value("r", app.skinColor.r),
        t.value("g", app.skinColor.g),
        t.value("b", app.skinColor.b),
        1.0f);
}

} // namespace

CharacterVisualResolver::Resolved CharacterVisualResolver::resolve(
        const nlohmann::json& def, const std::string& name) {
    Resolved out;
    out.animFile = kDefaultAnimFile;

    const std::string role = def.value("role", "");

    // ---- Race lookup ----
    out.raceId = def.value("race", def.value("raceId", ""));
    const RaceDefinition* race = nullptr;
    if (!out.raceId.empty()) {
        auto& races = RaceRegistry::instance();
        races.ensureLoaded();
        race = races.getRace(out.raceId);
        out.raceFound = (race != nullptr);
        if (!race) {
            LOG_WARN("CharacterVisualResolver", "Unknown race '{}' for '{}' — using defaults",
                     out.raceId, name);
        }
    }

    // ---- animFile: race visual, then explicit override ----
    if (race && race->hasVisual()) {
        out.animFile = race->visual.value("animFile", out.animFile);
    }
    if (def.contains("animFile") && def["animFile"].is_string()) {
        out.animFile = def["animFile"].get<std::string>();
    }

    const Scene::MorphologyType morph = morphologyFromAnimFile(out.animFile);
    const bool hasExplicitAppearance = def.contains("appearance") && def["appearance"].is_object();

    // ---- 1. Base appearance ----
    // Legacy semantics preserved for raceless NPCs: an explicit "appearance"
    // REPLACES the seeded one (defaults + given fields), it does not merge onto
    // seeded colors. With a race, the seed provides clothing colors and the
    // race/appearance layers merge on top.
    if (race || !hasExplicitAppearance) {
        out.appearance = Scene::CharacterAppearance::generateFromSeed(name, role, morph);
    }

    // ---- 2. Race visual block ----
    if (race && race->hasVisual()) {
        auto& presets = Scene::AppearancePresetRegistry::instance();
        presets.ensureLoaded();

        const std::string presetId = race->visual.value("appearancePreset", "");
        if (!presetId.empty()) {
            if (const auto* preset = presets.getPreset(presetId)) {
                out.appearance.applyProportionsFrom(*preset);
            } else {
                LOG_WARN("CharacterVisualResolver", "Race '{}' names unknown preset '{}'",
                         out.raceId, presetId);
            }
        }
        if (race->visual.contains("palette")) {
            applyPaletteSkinTone(race->visual["palette"], name, out.appearance);
        }
        if (race->visual.contains("appearanceOverrides") &&
            race->visual["appearanceOverrides"].is_object()) {
            out.appearance = Scene::CharacterAppearance::fromJson(
                race->visual["appearanceOverrides"], out.appearance);
        }
        if (race->visual.contains("animationMapping") &&
            race->visual["animationMapping"].is_object()) {
            for (const auto& [state, clip] : race->visual["animationMapping"].items()) {
                if (clip.is_string()) out.animationMapping[state] = clip.get<std::string>();
            }
        }
    }

    // ---- 3. Explicit appearance JSON (may itself name a preset) ----
    if (def.contains("appearance") && def["appearance"].is_object()) {
        const auto& aj = def["appearance"];
        const std::string presetId = aj.value("preset", aj.value("presetId", ""));
        if (!presetId.empty()) {
            auto& presets = Scene::AppearancePresetRegistry::instance();
            presets.ensureLoaded();
            if (const auto* preset = presets.getPreset(presetId)) {
                out.appearance.applyProportionsFrom(*preset);
            } else {
                LOG_WARN("CharacterVisualResolver", "Appearance for '{}' names unknown preset '{}'",
                         name, presetId);
            }
        }
        out.appearance = Scene::CharacterAppearance::fromJson(aj, out.appearance);
        auto& parts = Scene::CharacterPartRegistry::instance();
        parts.ensureLoaded();
        parts.applyReferences(aj, out.appearance);
    }

    // ---- 4. Definition-level animation mapping (overrides the race's) ----
    if (def.contains("animationMapping") && def["animationMapping"].is_object()) {
        for (const auto& [state, clip] : def["animationMapping"].items()) {
            if (clip.is_string()) out.animationMapping[state] = clip.get<std::string>();
        }
    }

    return out;
}

} // namespace Core
} // namespace Phyxel
