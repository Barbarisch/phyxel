#pragma once
// Render-only DECALS (feedback 2026-12-16: authored damage, scorch, dirt, signage on imported levels): one textured quad
// with its own continuous UVs, no collision, no voxels. Drawn as a one-face kinematic object (kinematic_voxel.vert +
// voxel.frag), so it is lit, shadowed and fogged like every other surface and can be moved like one.
//
// game.json "decals": [{
//   "id": "scorch_1",                       required, unique
//   "material": "Scorch",                   required: its +Z face texture is the image (any material, project ones too)
//   "position": {"x":..,"y":..,"z":..},     required: the quad's centre, on the surface it decorates
//   "normal": {"x":0,"y":1,"z":0},          the side it faces (default +Y, a floor decal)
//   "size": {"w":1,"h":1},                  metres (default 1 x 1)
//   "spin": 0,                              degrees about the normal
//   "uv": {"offset":[0,0], "scale":[1,1]},  the part of the image on the quad; scale > 1 repeats it
//   "tint": "#ffffff",                      multiplies the image
//   "depthBias": 0.004                      metres off the surface, toward the viewer side (z-fighting)
// }]
//
// Blending: an opaque material is alpha-MASKED -- texels with alpha below the shared cutout threshold are not drawn
// (voxel.frag PHX_CUTOUT_ALPHA). A see-through material (materials.json "alpha" < 1, e.g. 0.01) makes a SOFT decal:
// drawn in the see-through pass, lit like the surface, with the texture's alpha as coverage (floor = the material
// alpha, quantised to 1/16). "blend": "multiply" makes a MULTIPLY decal: it darkens/tints what is already drawn
// under it -- result = surface x mix(1, texture x tint, texture alpha x "opacity") -- so it takes the surface's own
// lighting, shadows and texture (wear, scorch, grime, stains). Drawn after all opaque geometry, before see-through
// surfaces. A decal is one-sided (seen from its normal side).

#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>
#include <functional>

namespace Phyxel::Core {

class KinematicVoxelManager;

struct DecalDef {
    std::string id;
    std::string material;
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec2 size{1.0f};
    float spinDegrees = 0.0f;
    glm::vec2 uvOffset{0.0f};
    glm::vec2 uvScale{1.0f};
    uint32_t tint = 0xFFFFFFu;
    float depthBias = 0.004f;
    bool multiply = false;   ///< "blend": "multiply" (default "normal")
    float opacity = 1.0f;    ///< "opacity" 0..1: multiply strength (quantised to 1/16); multiply only
};

/// Parse and validate one decal entry. False + error (naming the field) on anything malformed.
bool parseDecal(const nlohmann::json& j, DecalDef& out, std::string& error);

/// The quad's world transform: local +Z -> normal, local X/Y spun about it, origin at position + normal * depthBias.
glm::mat4 decalTransform(const DecalDef& d);

/// The kinematic object id prefix of a decal ("decal:<id>_N").
std::string decalObjectPrefix(const std::string& id);

/// The host's "is world point p inside solid static geometry" read (the 1/8 m store). Set once by each host; unset =
/// no placement check. addDecal refuses a decal whose quad would sit inside solid geometry (it can never be seen --
/// feedback 2026-12-17: a decal half a voxel below a template's top face reported success and never showed).
using DecalSolidQuery = std::function<bool(const glm::vec3& worldPoint)>;
void setDecalSolidQuery(DecalSolidQuery query);

/// Empty when the decal can be seen; otherwise why not: its quad's centre is inside solid geometry (the message
/// names the open point along the normal to move it to). Empty when no solid query is set.
std::string decalPlacementProblem(const DecalDef& d);

/// Add (replacing a decal with the same id). False + error when the material is unknown, or when the quad's centre
/// is inside solid geometry (the error names the surface point along the normal to move it to).
bool addDecal(KinematicVoxelManager& kvm, const DecalDef& d, std::string& error);
/// Remove one decal by id; false when there is none.
bool removeDecal(KinematicVoxelManager& kvm, const std::string& id);
/// Remove every decal; returns how many.
size_t clearDecals(KinematicVoxelManager& kvm);
/// Readback: [{id, object, position, normal, size, texture}].
nlohmann::json listDecals(const KinematicVoxelManager& kvm);

/// The API command both hosts register (list_decals / add_decal / remove_decal): op "list" | "add" | "remove".
/// add: params = one decal entry (the game.json shape); remove: {"id"}. Errors name the reason.
nlohmann::json decalCommand(KinematicVoxelManager* kvm, const std::string& op, const nlohmann::json& params);

}  // namespace Phyxel::Core
