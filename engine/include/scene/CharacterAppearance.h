#pragma once
#include <glm/glm.hpp>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace Phyxel {

// Forward-declare Skeleton (defined in Animation.h)
struct Skeleton;

namespace Scene {

/// Morphology types for character customization.
enum class MorphologyType {
    Humanoid,    ///< Bipedal human-like (Mixamo rigs: head, arm, leg, spine)
    Quadruped,   ///< Four-legged animal (wolf: pelvis, chest, paw, tail)
    Arachnid,    ///< Eight-legged (spider: root, thorax, abdomen, leg1-4)
    Dragon,      ///< Winged quadruped (dragon: pelvis, wing, neck_1-4, tail)
    Unknown      ///< Unrecognized skeleton — falls back to Humanoid behavior
};

/// One box in a bone-local appearance cluster. A cluster keeps several small,
/// differently colored voxel pieces under one logical attachment so authored
/// faces, uniforms, hair, and armor do not consume the full attachment budget.
struct AppearanceAttachmentPart {
    glm::vec3 size{0.1f};
    glm::vec3 offset{0.0f};
    glm::vec4 color{0.7f, 0.7f, 0.7f, 1.0f};
    std::string label;
    // Lightweight surface response for the character shader. Values stay
    // normalized and deliberately avoid coupling appearance details to the
    // world material registry.
    float roughness = 0.5f;
    float metallic = 0.0f;
};

/// One lightweight visual form parented to a skeleton bone. These are appearance
/// details rather than gameplay items: helmets, badges, shoulder plates, packs,
/// and similar silhouette pieces that should follow animation without requiring
/// a separate character mesh. Values are expressed in the target bone's local
/// model space.
struct AppearanceAttachment {
    std::string bone;
    glm::vec3 size{0.1f};
    glm::vec3 offset{0.0f};
    glm::vec4 color{0.7f, 0.7f, 0.7f, 1.0f};
    std::string label;
    // Euler degrees applied in bone-local space after the attachment offset.
    // This keeps authored equipment aligned to the animated bone while allowing
    // crossed straps, swept hair, holsters, and canted armor silhouettes.
    glm::vec3 rotationDegrees{0.0f};
    // "box" keeps the legacy single cuboid. "tapered" emits four stacked
    // voxel slices along local Y, scaling the X/Z cross-section toward +Y.
    // "rounded" emits a compact 3x5x3 voxel ellipsoid for heads and other
    // forms that need a readable silhouette from more than one view. "capsule"
    // emits five symmetric tapered slices for inexpensive limb/body contours.
    // "faceted" emits five solid cross-sections whose X/Z extent interpolates
    // toward tipScale, removing box corners from tunics, armor, and body shells.
    // Every form is still one logical attachment and one animated bone group.
    std::string shape{"box"};
    glm::vec3 tipScale{1.0f};
    float roughness = 0.5f;
    float metallic = 0.0f;
    // Used only by shape="cluster". Part offsets are relative to the attachment
    // transform after its own offset and rotation have been applied.
    std::vector<AppearanceAttachmentPart> parts;
};

/// Detect morphology from a skeleton's bone names.
MorphologyType detectMorphology(const Skeleton& skeleton);
MorphologyType detectMorphology(const std::vector<std::string>& boneNames);

/// Defines the visual appearance of a character (colors + proportions).
/// Used by AnimatedVoxelCharacter to color bone regions and scale body parts.
///
/// The color/proportion system works for all morphology types:
/// - Humanoid: 5 regions (skin, torso, arm, leg, default)
/// - Quadruped: 5 regions (fur_primary, fur_secondary, face, paw, default)
/// - Arachnid: 5 regions (carapace, abdomen, leg, fang, default)
/// - Dragon: 5 regions (scales_primary, scales_secondary, wing, belly, default)
///
/// The same struct fields are reused with different semantic meaning per morphology.
/// getColorForBone() dispatches to the correct mapping based on the stored morphology.
struct CharacterAppearance {
    // ---- Morphology ----
    MorphologyType morphology = MorphologyType::Unknown;

    // ---- Variant identity ----
    // Optional morphology preset id (e.g. "giant", "dwarf", "child"). Set when
    // a preset was applied via the interaction pipeline's spawn_for_test flow;
    // looked up by sit/interact code to pick the per-character override on an
    // InteractionProfile. Empty string = no preset (use base profile).
    std::string presetId;

    // ---- Color regions ----
    // These 5 slots are semantically named per morphology type.
    // For Humanoid:  region1=skin,  region2=torso, region3=arm,  region4=leg,     default
    // For Quadruped: region1=face,  region2=fur_primary, region3=fur_secondary, region4=paw, default
    // For Arachnid:  region1=fang,  region2=carapace,  region3=abdomen, region4=leg, default
    // For Dragon:    region1=belly, region2=scales_primary, region3=scales_secondary, region4=wing, default
    glm::vec4 skinColor   {1.0f, 0.8f, 0.6f, 1.0f};   // region1
    glm::vec4 torsoColor  {0.8f, 0.2f, 0.2f, 1.0f};   // region2
    glm::vec4 armColor    {0.2f, 0.6f, 1.0f, 1.0f};   // region3
    glm::vec4 legColor    {0.2f, 0.2f, 0.8f, 1.0f};   // region4
    glm::vec4 defaultColor{0.7f, 0.7f, 0.7f, 1.0f};   // catch-all

    // ---- Character surface response ----
    // Defaults reproduce the historical medium-gloss character lighting.
    // Attachments and cluster parts may override these values independently.
    float roughness = 0.5f;
    float metallic = 0.0f;

    // ---- Proportion scales (1.0 = default) ----
    float heightScale = 1.0f;   // Overall height multiplier
    float bulkScale   = 1.0f;   // Width/thickness multiplier
    float headScale   = 1.0f;   // Head size multiplier

    // Per-limb proportion scales (humanoid-specific, stacks with overall scales)
    float armLengthScale   = 1.0f;   // Arm bone length
    float legLengthScale   = 1.0f;   // Leg bone length
    float torsoLengthScale = 1.0f;   // Spine/torso length
    float shoulderWidthScale = 1.0f; // Shoulder breadth

    // Creature-specific proportion scales
    float tailLengthScale = 1.0f;   // Tail length (quadruped, dragon)
    float wingSpanScale   = 1.0f;   // Wing span (dragon)
    float neckLengthScale = 1.0f;   // Neck length (dragon, quadruped)

    // ---- Silhouette shaping (beyond uniform bulk) ----
    // Belly: extra depth (+half as much width) on the lower-torso boxes only
    // (hips/spine/spine1, not the chest) — a gut, not uniform thickness.
    float bellyScale = 1.0f;
    // Posture: forward spine lean in degrees, distributed across the spine
    // chain after animation sampling — hunched brutes (ogre ~12) vs upright
    // (0). Applied at pose time, so it shows in every clip.
    float postureLeanDeg = 0.0f;

    // ---- Lightweight equipment / silhouette details ----
    // Parsed from appearance.attachments. The renderer resolves friendly bone
    // aliases ("Head", "Spine2") against namespaced rigs such as
    // "mixamorig:Head". Missing bones are skipped with a diagnostic.
    std::vector<AppearanceAttachment> attachments;

    /// Get the color for a bone based on its name, using morphology-aware mapping.
    glm::vec4 getColorForBone(const std::string& boneName) const;

    /// SET this appearance's proportion scalars (and presetId) from another —
    /// colors and morphology are untouched. Used when applying a named preset
    /// (dwarf, halfling, ...) on top of an existing appearance.
    void applyProportionsFrom(const CharacterAppearance& preset);

    /// Returns the default appearance (matches the original hardcoded colors).
    static CharacterAppearance defaultAppearance();

    /// Generate a deterministic appearance from NPC name and optional role.
    /// For creature morphologies, roles like "alpha", "juvenile", "elder",
    /// "albino", "runt" are supported.
    static CharacterAppearance generateFromSeed(const std::string& name,
                                                 const std::string& role = "",
                                                 MorphologyType morphology = MorphologyType::Humanoid);

    /// Parse appearance from JSON. Missing fields use defaults.
    static CharacterAppearance fromJson(const nlohmann::json& j);

    /// Parse appearance from JSON on top of an existing base — fields present
    /// in `j` override `base`, missing fields keep the base value. Used for
    /// partial updates (set_npc_appearance) and preset/override layering.
    static CharacterAppearance fromJson(const nlohmann::json& j, const CharacterAppearance& base);

    /// Serialize to JSON.
    nlohmann::json toJson() const;
};

} // namespace Scene
} // namespace Phyxel
