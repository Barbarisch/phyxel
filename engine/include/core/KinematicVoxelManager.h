#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <climits>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include "core/Types.h"   // FoliageInstanceData (kinematic foliage, F3)

namespace Phyxel {
namespace Physics { class PhysicsWorld; }

namespace Core {

/// Per-face instance data uploaded to the GPU for kinematic voxel rendering.
/// Layout must match kinematic_voxel.vert attribute bindings (locations 0-5) exactly.
/// 48 bytes, tightly packed.
///
/// Texture mapping: uvOffset is pre-computed per face on the CPU so that subcubes
/// and microcubes show only their portion of the parent cube's texture — matching
/// the same visual result as static chunk voxels. For full cubes, uvOffset=(0,0)
/// and scale=1.0, so the entire texture is used (no-op).
struct KinematicFaceData {
    glm::vec3 localPosition;   ///< Voxel center in object-local (hinge) space
    glm::vec3 scale;            ///< Per-axis scale: (1,1,1) = full cube, (1,1,0.125) = thin slab
    glm::vec2 uvOffset;         ///< UV min within the texture for this face's sub-rectangle
    glm::vec2 uvScale;          ///< Per-axis UV span for this face. For sub-tile material tiling
                                ///< this equals (scale.x, scale.x). For a planar projected surface
                                ///< it is the face's fraction of the whole-object extent, so one
                                ///< image spans the object (see docs/VoxelAppearanceModel.md §3 Phase 3).
    uint32_t  textureIndex;    ///< Material/surface texture atlas index
    uint32_t  faceId;           ///< bits 0-2: face (0=+Z 1=-Z 2=+X 3=-X 4=+Y 5=-Y);
                                ///< bits 3-26: packed 0xRRGGBB tint; bit 27: emissive material;
                                ///< bits 28-31: transparent coverage n/16 (0 = opaque, drawn in the opaque
                                ///< pass; 1..15 = see-through, drawn ONLY by the OIT pass).
};
static_assert(sizeof(KinematicFaceData) == 48, "KinematicFaceData must be 48 bytes");

inline constexpr uint32_t KINEMATIC_FACE_INDEX_MASK = 0x7u;
inline constexpr uint32_t KINEMATIC_FACE_TINT_MASK = 0xFFFFFFu;
inline constexpr uint32_t KINEMATIC_FACE_EMISSIVE_BIT = 1u << 27;
inline constexpr uint32_t KINEMATIC_FACE_ALPHA_SHIFT = 28;
/// A transparent material's alpha as the face word's 4-bit coverage (1..15 sixteenths; 0 = opaque).
inline uint32_t kinematicFaceAlpha4(float alpha) {
    if (!(alpha < 0.99f)) return 0u;
    const int q = static_cast<int>(alpha * 16.0f + 0.5f);
    return static_cast<uint32_t>(q < 1 ? 1 : (q > 15 ? 15 : q));
}

/// Planar projected-surface descriptor for a kinematic object (Tier 2 decorated
/// prop). When active, faces whose normal lies along `axis` are textured so a
/// single image (`textureIndex`) spans the whole object's footprint along the
/// other two axes — a rug pattern, painting, banner, mosaic, etc. Faces not on
/// the projection axis keep their per-voxel material tiling.
/// See docs/VoxelAppearanceModel.md §7 Phase 3.
struct KinematicSurface {
    bool     active = false;
    uint16_t textureIndex = 0;   ///< Atlas layer of the projected image.
    uint8_t  axis = 1;           ///< Projection axis: 0=X, 1=Y (floor rug), 2=Z (wall).
};

/// A single voxel within a KinematicVoxelObject, stored in object-local space.
/// Supports all three voxel sizes: cube (1.0), subcube (1/3), microcube (1/9).
struct KinematicVoxel {
    glm::vec3   localPos;                        ///< Voxel center in hinge-local space
    glm::vec3   scale = glm::vec3(1.0f);        ///< Per-axis scale: (1,1,1)=cube, (1/3)=subcube, (1/9)=microcube
    glm::vec3   parentFrac = glm::vec3(0.0f);   ///< Position within parent cube [0,1), for sub-tile UV mapping.
                                                 ///< Set from subcubePos/microcubePos before COM shift.
                                                 ///< Full cubes: (0,0,0). Microcube at grid (1,2,0): (1/9,2/9,0).
    std::string materialName = "Default";       ///< Material name for per-face texture lookup
    uint32_t    tint = 0xFFFFFFu;                ///< Packed 0xRRGGBB tint multiplier; 0xFFFFFF = none.
                                                 ///< Decouples color from material (docs/VoxelAppearanceModel.md).

    /// Foliage grid identity (F3): world CELL + subcube SLOT of a billboarded-leaf voxel,
    /// carried from gather time because localPos is float-recentered and cannot be
    /// re-quantized. Micro leaves map to their parent subcube slot (cards are per-subcube
    /// sprigs). gridCell.x == INT_MIN means "not foliage / unknown" (solid render path).
    glm::ivec3  gridCell = glm::ivec3(INT_MIN);
    glm::ivec3  gridSlot = glm::ivec3(1);        ///< subcube slot 0..2 per axis
};

/// A group of voxels rendered together with a shared world transform.
/// The transform is driven externally each frame by the owning system.
/// Voxel composition is fixed at creation; only the transform animates.
///
/// Used for any dynamic voxel object that moves as a rigid group:
/// doors, dynamic furniture, drawbridges, elevators, breakable fragments, etc.
///
/// Rendering: KinematicVoxelPipeline uploads pre-built face data to the GPU
/// and draws via kinematic_voxel.vert + voxel.frag. Supports cubes, subcubes,
/// and microcubes with correct sub-tile texture mapping.
struct KinematicVoxelObject {
    std::string id;
    std::string placedObjectId;            ///< Linked PlacedObject (empty if standalone)
    std::vector<KinematicVoxel>    voxels; ///< Voxels in hinge-local space
    std::vector<KinematicFaceData> faces;  ///< Pre-built face buffer (6 per voxel)
    glm::mat4   currentTransform{1.0f};   ///< World transform — set each frame by owner
    bool        visible = true;
    KinematicSurface surface;              ///< Optional planar projected texture (Tier 2).

    /// Cached local bounding sphere (computed once at add()) for per-pass
    /// frustum/distance culling — kinematic objects were the only geometry
    /// class the renderer drew unconditionally (2026-08-07 perf plan).
    glm::vec3   localCenter{0.0f};
    float       boundingRadius = 1.0f;

    /// KINEMATIC FOLIAGE (F3): billboarded-leaf voxels are excluded from `faces` (no
    /// solid quads) and packed here as foliage-card instances in FRAGMENT-LOCAL cell
    /// coords relative to `foliageOrigin` (hinge-local). Drawn by FoliageRenderPipeline's
    /// kinematic pass with model = currentTransform * translate(foliageOrigin), so a
    /// felled tree keeps its card-rendered canopy while falling.
    std::vector<FoliageInstanceData> foliage;
    glm::vec3   foliageOrigin{0.0f};

    /// DebrisInteractionPlan 3b: this object pushes GPU debris and CPU bodies (doors, animated
    /// template parts, held items). OFF for visuals that mirror a CPU body (furniture, item props,
    /// fragments): 3c already feeds the body, feeding the visual too would double the push.
    bool        pushesDebris = false;
    /// Opt-in character collision for world fixtures such as doors. Kept separate
    /// from pushesDebris so held weapons and animated decorative parts never
    /// become invisible walls merely because they can shove physics bodies.
    bool        blocksCharacters = false;
    /// The character this object is carried by (a held item), or null. The renderer hides it with its holder when
    /// the camera hides the holder (RenderCoordinator camera-owner fade), so a held blade never floats alone.
    const void* attachedTo = nullptr;
    /// Drawn by MULTIPLYING the colour already in the frame (multiply decals, core/Decals.h): skipped by the opaque,
    /// reflection and see-through passes; KinematicVoxelPipeline::renderMultiply draws it after all opaque geometry.
    bool        multiplyBlend = false;
    glm::vec3   localMin{0.0f}, localMax{0.0f};   ///< voxel AABB in hinge-local space (at add())
    glm::mat4   moverPrevTransform{1.0f};         ///< transform at the previous syncCollidersToPhysics
    bool        moverHasPrev = false;
};

/// Owns all KinematicVoxelObjects in the scene.
///
/// Callers update transforms each frame via setTransform(). The KinematicVoxelPipeline
/// reads getObjects() for rendering.
class KinematicVoxelManager {
public:
    explicit KinematicVoxelManager(Physics::PhysicsWorld* physicsWorld = nullptr);
    ~KinematicVoxelManager();

    void setPhysicsWorld(Physics::PhysicsWorld* pw) { m_physicsWorld = pw; }

    /// Register a new object for rendering. Builds the face buffer.
    /// skipCollider is accepted for API compatibility but has no effect.
    /// `worldToLocalShift` (F3): the COM subtracted from world positions to get the
    /// object's local frame (local = world - shift). When provided (x != FLT_MAX),
    /// billboarded-leaf voxels with a grid identity are rendered as FOLIAGE CARDS
    /// (obj.foliage) instead of solid faces — a felled tree keeps its canopy look.
    /// Callers that don't pass it keep today's behavior (leaves render solid).
    std::string add(const std::string& idHint,
                    std::vector<KinematicVoxel> voxels,
                    const glm::mat4& initialTransform = glm::mat4(1.0f),
                    const std::string& placedObjectId = "",
                    bool skipCollider = false,
                    const KinematicSurface& surface = {},
                    const glm::vec3& worldToLocalShift = glm::vec3(3.4e38f));

    /// Register an object drawn from these FACES as given (no voxels; nothing collides): render-only geometry such as
    /// decals (core/Decals.h). localMin / localMax bound the faces in object space (culling).
    std::string addFaces(const std::string& idHint, std::vector<KinematicFaceData> faces,
                         const glm::mat4& initialTransform, const glm::vec3& localMin, const glm::vec3& localMax,
                         bool multiplyBlend = false);

    /// Remove an object and free all resources.
    void remove(const std::string& id);

    /// Update the world transform. Call each frame for animated objects.
    void setTransform(const std::string& id, const glm::mat4& transform);

    glm::mat4 getTransform(const std::string& id) const;

    /// World-space AABB of the object's current transformed voxel bounds.
    /// Returns false for an unknown or empty object. This is the shared geometry
    /// oracle for systems such as navigation that must agree with the moving
    /// fixture characters actually collide with.
    bool worldAabb(const std::string& id, glm::vec3& outMin, glm::vec3& outMax) const;

    /// DebrisInteractionPlan 3b: the movers of every pushesDebris object, rebuilt once per frame by
    /// syncCollidersToPhysics. Each object is split into oriented sub-boxes no longer than
    /// kMoverCell per axis (at most kMoverMaxSplit per axis), each with the velocity of ITS centre
    /// from this frame's transform delta - a swinging door's free edge outruns its hinge edge.
    struct MoverBox {
        glm::vec3 center{0.0f};
        glm::vec3 halfExtents{0.0f};
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
        glm::vec3 velocity{0.0f};
    };
    static constexpr float kMoverCell     = 0.6f;
    static constexpr int   kMoverMaxSplit = 4;
    static constexpr float kMoverMaxSpeed = 20.0f;   // a teleport must not fling debris

    void setPushesDebris(const std::string& id, bool on);
    /// Marks the object as carried by `holder` (compared by address with the renderer's camera owner).
    void setAttachedTo(const std::string& id, const void* holder);
    void setBlocksCharacters(const std::string& id, bool on);

    /// Once per frame, after every owner set its transform and before the CPU physics step:
    /// rebuilds lastMoverBoxes() and registers the same boxes (as AABBs) as CPU kinematic
    /// obstacles, so doors also block furniture. dt = the frame's time step (for velocity).
    void syncCollidersToPhysics(float dt);
    const std::vector<MoverBox>& lastMoverBoxes() const { return m_lastMovers; }
    size_t moverBoxCountFor(const std::string& id) const;

    const std::unordered_map<std::string, KinematicVoxelObject>& getObjects() const {
        return m_objects;
    }

    /// Returns true (and clears the flag) if the object set changed since the last call.
    /// Use this to decide whether to call KinematicVoxelPipeline::rebuildBuffer().
    bool consumeBufferDirty() {
        bool d = m_bufferDirty; m_bufferDirty = false; return d;
    }

    void   clear();
    size_t count() const { return m_objects.size(); }

private:
    /// Build face entries per voxel (with adjacency culling). When `surface`
    /// is active, faces on its projection axis are planar-projected across the
    /// whole object instead of per-voxel material tiling.
    static std::vector<KinematicFaceData> buildFaces(const std::vector<KinematicVoxel>& voxels,
                                                     const KinematicSurface& surface = {});

    /// Compute AABB half-extents from a voxel list for collider sizing.
    static glm::vec3 computeHalfExtents(const std::vector<KinematicVoxel>& voxels);

    /// F3: pack billboarded-leaf voxels into foliage-card instances (one sprig per
    /// occupied cell+subcube-slot, fragment-local vs obj.foliageOrigin).
    static void buildFoliage(KinematicVoxelObject& obj,
                             const std::vector<const KinematicVoxel*>& leaves,
                             const glm::vec3& worldToLocalShift);

    std::string generateId(const std::string& hint);

    std::unordered_map<std::string, KinematicVoxelObject> m_objects;
    std::unordered_map<std::string, int> m_idCounters;
    bool m_bufferDirty = false;
    Physics::PhysicsWorld* m_physicsWorld = nullptr;
    std::vector<MoverBox>  m_lastMovers;
    bool                   m_obstaclesRegistered = false;
};

} // namespace Core
} // namespace Phyxel
