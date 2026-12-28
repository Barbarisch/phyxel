#pragma once

#include <string>
#include <vector>
#include <map>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Phyxel {

    struct Bone {
        std::string name;
        int id = -1;
        int parentId = -1;
        
        // Bind pose (local to parent)
        glm::vec3 localPosition{0.0f};
        glm::quat localRotation{1.0f, 0.0f, 0.0f, 0.0f};
        glm::vec3 localScale{1.0f};
        
        // Current animated state (local to parent)
        glm::vec3 currentPosition{0.0f};
        glm::quat currentRotation{1.0f, 0.0f, 0.0f, 0.0f};
        glm::vec3 currentScale{1.0f};

        // Computed global transform (model space)
        glm::mat4 globalTransform{1.0f};
    };

    struct Skeleton {
        std::vector<Bone> bones;
        std::map<std::string, int> boneMap; // Name to index

        void addBone(const std::string& name, int parentId, const glm::vec3& pos, const glm::quat& rot, const glm::vec3& scale) {
            Bone bone;
            bone.name = name;
            bone.id = (int)bones.size();
            bone.parentId = parentId;
            bone.localPosition = pos;
            bone.localRotation = rot;
            bone.localScale = scale;
            
            // Initialize current state to bind pose
            bone.currentPosition = pos;
            bone.currentRotation = rot;
            bone.currentScale = scale;

            boneMap[name] = bone.id;
            bones.push_back(bone);
        }
    };

    struct PositionKeyframe {
        float time;
        glm::vec3 value;
    };

    struct RotationKeyframe {
        float time;
        glm::quat value;
    };

    struct ScaleKeyframe {
        float time;
        glm::vec3 value;
    };

    struct AnimationChannel {
        int boneId;
        std::vector<PositionKeyframe> positionKeys;
        std::vector<RotationKeyframe> rotationKeys;
        std::vector<ScaleKeyframe> scaleKeys;
    };

    struct AnimationClip {
        std::string name;
        float duration = 0.0f;
        float ticksPerSecond = 0.0f;
        float speed = 0.0f; // Extracted movement speed (units/sec)
        bool useRootMotion = false;
        glm::bvec3 rootMotionAxes = {false, false, false}; // which axes (x,y,z) to extract
        std::vector<AnimationChannel> channels;

        // Tuning metadata — stored as "# clip_meta:" comments in the .anim file.
        // Used by the Clip Parameter Tuner in the anim editor and by the motion
        // warp system at runtime to scale landing animations to the actual fall distance.
        bool  warpEnabled      = false; // apply spatial Y warp to root motion
        float authoredFallDist = 0.667f; // fall distance this clip was authored for (world units)
        float takeoffEnd       = 0.1f;   // normalized time when the takeoff phase ends (before free-fall)
        float contactFrame     = 0.85f;  // normalized time (0-1) when feet contact ground
        float warpScaleMin     = 0.4f;   // minimum allowed warp multiplier
        float warpScaleMax     = 2.5f;   // maximum allowed warp multiplier
        float hitFrameFraction = 0.4f;   // normalized time (0-1) for combat hit trigger
        bool  interruptible    = false;  // player can cancel this animation early
        float interruptAfter   = 0.5f;  // normalized time after which player input cancels it
        float stairStepHeight  = 0.0f;  // world-units to descend (or ascend) per clip play
        float stairStepDepth   = 0.0f;  // world-units of forward travel per clip play
        float contactFrame1    = 0.0f;  // normalized time (0-1) when first foot touches step 1
        float contactFrame2    = 0.0f;  // normalized time (0-1) when second foot touches step 2
        std::string clipType;           // "locomotion"|"jump"|"stair"|"combat"|"transition"
        // A3: composition coordinates from `# clip_meta:` (gait/state/grip/load/condition/mood/
        // role/mask/additive), normalized lower-case; bool factors as "0"/"1"; absent = any.
        // Schema: resources/anim/clip_meta_schema.json (graphics/ClipMetaSchema.h).
        std::map<std::string, std::string> factors;
        // A3: gait phase markers — normalized time (0-1) when the LEFT / RIGHT foot plants,
        // written by `anim_lint.py stance --write` from the stance band. -1 = unknown; a
        // phase-synced transition then falls back to plain cycle-fraction carry-over.
        float stanceL = -1.0f;
        float stanceR = -1.0f;

        // Foot planting IK knobs — stored as "# clip_meta:" comments in the .anim file.
        // surfaceReach: the foot must be within this many world units of a surface for the
        //   lock to engage. Must be SMALLER than the step height — if it equals the step
        //   height the foot would already be "in range" at the start of the animation.
        //   Default 0.111 (1 microcube = 1/9). Works for subcube (0.333) and full-cube steps.
        // bodyRange: max pelvis vertical shift to help legs reach the locked foot.
        //   Default 0.111 (1 microcube). Subtle — keeps the body compensation non-jarring.
        bool  footIKEnabled      = true;   // A5: a clip may opt out of terrain grounding (dodge, hop)
        float footIKSurfaceReach = 0.111f;
        float footIKBodyRange    = 0.111f;
    };

    struct BoneShape {
        int boneId;
        glm::vec3 size;
        glm::vec3 offset;
        /// Optional explicit color (alpha 0 = unset — use the appearance's
        /// per-bone region color). Authored via the optional trailing
        /// "r g b" on a MODEL Box line; lets variant rigs give feature boxes
        /// (tusks, claws, teeth) a color distinct from their bone's skin.
        glm::vec4 color{0.0f, 0.0f, 0.0f, 0.0f};
        /// Optional surface (x roughness, y metallic), authored as two more numbers after the "r g b" (an imported
        /// glTF material's pbrMetallicRoughness factors). x < 0 = unset: the appearance's surface applies.
        glm::vec2 surface{-1.0f, -1.0f};
    };

    struct VoxelModel {
        std::vector<BoneShape> shapes;
    };
}
