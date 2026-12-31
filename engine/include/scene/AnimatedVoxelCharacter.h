#pragma once
#include "scene/RagdollCharacter.h"
#include "scene/CharacterAppearance.h"
#include "scene/BodyPlan.h"
#include "scene/CharacterSkeleton.h"
#include "scene/motion/MotionSource.h"
#include "scene/motion/HumanoidRetargeter.h"
#include "scene/motion/MotionOracle.h"
#include <array>
#include <deque>
#include "scene/VoxelContactProbe.h"
#include "graphics/AnimationSystem.h"
#include "physics/PhysicsWorld.h"
#include <map>
#include <string>
#include <functional>
#include <vector>
#include <glm/gtc/quaternion.hpp>
#include <optional>
#include <memory>
#include <unordered_set>
#include <set>
#include "graphics/ClipMetaSchema.h"
#include <cmath>
#include <functional>

namespace Phyxel {
    class ChunkManager;       // Forward declaration for voxel collision queries
    class RaycastVisualizer;  // Forward declaration for F5 debug visualization
    class GpuParticlePhysics; // Forward declaration for derez GPU particle spawning
}
namespace Phyxel::Physics { class VoxelRigidBody; }

namespace Phyxel {
namespace Scene {

    struct VoxelBoneMapping {
        std::string boneName;
        glm::vec3 size; // Size of the voxel box for this bone
        glm::vec3 offset; // Offset from bone pivot
        glm::vec4 color;
    };

    enum class DerezPattern {
        Wave,       // voxels fall from feet upward
        Periphery,  // extremities crumble inward toward center
        Random,     // random staggered scatter
    };

    enum class AnimatedCharacterState {
        Idle,
        StartWalk,
        Walk,
        Run,
        Jump,
        Fall,
        Land,
        Crouch,
        CrouchIdle,
        CrouchWalk,
        StandUp,
        Attack,
        TurnLeft,
        TurnRight,
        StrafeLeft,
        StrafeRight,
        WalkStrafeLeft,
        WalkStrafeRight,
        BackwardWalk,
        StopWalk,
        StopRun,
        ClimbStairs,
        DescendStairs,
        SitDown,      // playing sit-down transition animation
        SittingIdle,  // looping seated idle
        SitStandUp,   // playing stand-up-from-seat animation
        Cast,         // playing a spell-cast one-shot (single clip or windup/loop/release)
        Block,        // holding a guard pose (frozen partway into the block clip)
        Dodge,        // souls-style directional roll: scripted lunge + i-frame window
        HitReact,     // recoil/stagger from taking a hit (flinch = brief, heavy = full clip)
        Death,        // dead: play the death clip once, then freeze on the ground (terminal)
        KnockedOut,   // unconscious: lie on the ground for a duration
        GetUp,        // rising from knocked-out back to Idle
        Celebrate,    // victory emote loop (e.g. taunt) — held until reviveToIdle()
        Preview
    };

    class AnimatedVoxelCharacter : public RagdollCharacter {
    public:
        AnimatedVoxelCharacter(Physics::PhysicsWorld* physicsWorld, const glm::vec3& position);
        virtual ~AnimatedVoxelCharacter();

        // Load skeleton and animations from .anim file
        bool loadModel(const std::string& animFile);

        /// Load from in-memory skeleton data (for procedural/template-based characters).
        /// Avoids re-reading .anim files when spawning from a cached template.
        bool loadFromSkeleton(const Phyxel::Skeleton& skel, const Phyxel::VoxelModel& model,
                              const std::vector<Phyxel::AnimationClip>& animations);
        
        // Set character appearance (colors + proportions). Call before loadModel().
        void setAppearance(const CharacterAppearance& appearance);
        const CharacterAppearance& getAppearance() const { return appearance_; }

        // Re-apply appearance colors to all existing parts (use after setAppearance on already-loaded character).
        void recolorFromAppearance();

        /// Rebuild character with new appearance proportions (destroys and recreates physics bodies).
        /// Call setAppearance() first, then this.
        void rebuildWithAppearance(const CharacterAppearance& appearance);
        
        // Attach a voxel shape (represented as a box for now) to a bone
        void addVoxelBone(const std::string& boneName, const glm::vec3& size, const glm::vec3& offset, const glm::vec4& color);
        
        void update(float deltaTime) override;
        void render(Graphics::RenderCoordinator* renderer) override;

        // --- Update LOD --------------------------------------------------------
        // Characters far from the viewer tick their full update (movement + pose
        // evaluation) at a reduced rate. Skipped frames accumulate their delta
        // time and are folded into the next real update, so movement and root
        // motion advance the same distance — only temporal granularity drops,
        // which is imperceptible at distance. The host sets the viewer position
        // once per frame before updating characters; near characters (incl. the
        // controlled player, which sits at the camera) always run every frame.
        static void setViewerPosition(const glm::vec3& p) { s_viewerPos = p; s_viewerValid = true; }
        /// Forget the viewer (update-LOD then never defers) - the boot state; tests restore it.
        static void clearViewerPosition() { s_viewerValid = false; }
        static void setLODEnabled(bool e) { s_lodEnabled = e; }

        /// How many characters passed the update-LOD gate (ran a FULL update) since the
        /// last reset. Lets the host tell "LOD is working but full ticks are expensive"
        /// apart from "LOD is not deferring anything".
        static uint32_t consumeFullUpdateCount() { uint32_t v = s_fullUpdates; s_fullUpdates = 0; return v; }

        /// Bound the number of FULL character updates allowed this frame. Distance tiers
        /// alone cannot bound cost: their periods are wall-clock, so when a crowd makes
        /// the frame slow, fewer frames get skipped and the LOD stops helping exactly when
        /// it is needed (measured n=1024: 613/1024 full ticks at a 46 ms frame). A budget
        /// makes the cost a ceiling instead. Characters already due but over budget defer
        /// again UNLESS they exceed k_lodMaxStaleness, so nothing starves.
        static void beginFrame(uint32_t fullTickBudget) { s_tickBudget = fullTickBudget; }
        static void setUpdateTickBudget(uint32_t b) { s_configuredBudget = b; }
        static uint32_t getUpdateTickBudget() { return s_configuredBudget; }

        void playAnimation(const std::string& animName);
        /// Play a Preview clip with explicit one-shot/loop semantics. Unlike
        /// editor Preview, a one-shot clamps at its final frame and publishes a
        /// completion edge that cinematic timelines can wait on.
        bool playPreviewAnimation(const std::string& animName, bool loop = false);
        bool isPreviewAnimationComplete() const {
            return m_previewPlaybackManaged && m_previewPlaybackComplete;
        }
        bool previewAnimationLoops() const { return m_previewPlaybackManaged && m_previewPlaybackLoop; }
        /// A one-shot Preview clip that hands the character back to its gameplay state machine when it finishes.
        void setPreviewReturnsToGameplay(bool on) { m_previewReturnToGameplay = on; }
        /// Leave a direct clip Preview and go back to gameplay (Idle, the FSM takes over from there). Returns false
        /// when the character was not in Preview. Moving a previewing actor by API, or releasing injected input, did
        /// not do this: it stayed in Preview until a gameplay input arrived (feedback 2026-12-21).
        bool stopPreview();
        std::vector<std::string> getAnimationNames() const;
        void cycleAnimation(bool next);
        void setPosition(const glm::vec3& pos);

        glm::vec3 getPosition() const;
        float getControllerHalfHeight() const;
        float getControllerHalfWidth() const;

        // Voxel collision: set the chunk manager for per-limb voxel collision queries
        void setChunkManager(Phyxel::ChunkManager* cm) { m_chunkManager = cm; }
        bool hasChunkManager() const { return m_chunkManager != nullptr; }

        // Debug visualization: wire up the F5 RaycastVisualizer to see segment boxes
        void setRaycastVisualizer(Phyxel::RaycastVisualizer* viz) { m_raycastVisualizer = viz; }

        // Debug query: returns per-segment box info (count, sizes, positions, collision state)
        struct SegmentBoxInfo {
            std::string boneName;
            glm::vec3 halfExtents;       // bind-pose local half-extents
            glm::vec3 worldHalfExtents;  // per-frame AABB-refit world half-extents (rotation-aware)
            glm::vec3 position;
            bool isArm;
            bool colliding;
        };
        std::vector<SegmentBoxInfo> getSegmentBoxInfo() const;

        /// One limb as a GPU-debris mover (DebrisInteractionPlan Phase 3a): an ORIENTED box
        /// (bind-pose half extents + world rotation, not the inflated AABB refit) with its own
        /// velocity from this tick's pose delta.
        struct MoverBox {
            glm::vec3 center{0.0f};
            glm::vec3 halfExtents{0.0f};
            glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
            glm::vec3 velocity{0.0f};
        };
        /// Appends this character's limbs (once per frame, by the mover feed). A tick deferred by
        /// update-LOD is extrapolated along each limb's velocity by the banked time (the character
        /// really advances that far when the banked time folds in); a derezzing character, or one
        /// whose limbs were never posed, appends nothing. Returns whether anything was appended.
        bool collectMoverBoxes(std::vector<MoverBox>& out);

        // ---- Phase 6a: debris pushes back --------------------------------------------------------
        /// The impulse (N*s) debris contacts put on this character's limbs (read back two frames
        /// late). Horizontal only: a grounded character is not lifted or driven into the floor.
        /// Becomes a push velocity dv = J / DEBRIS_PUSH_MASS (per call |dv| <= DEBRIS_PUSH_MAX_DV,
        /// total <= DEBRIS_PUSH_MAX_SPEED) that rides on the character's own movement - through the
        /// same collision-checked resolve - and decays like ground friction (DEBRIS_PUSH_DECAY).
        /// Walking into a pile: the contacts oppose the walk, so the net speed drops (resistance);
        /// a fast piece: a short shove (knockback).
        void applyDebrisPush(const glm::vec3& impulse);
        glm::vec2 debrisPushVelocity() const { return m_pushVel; }
        static constexpr float DEBRIS_PUSH_MASS      = 75.0f;   // kg - an average adult
        static constexpr float DEBRIS_PUSH_MAX_DV    = 3.0f;    // m/s per frame (a debris spike must not launch you)
        static constexpr float DEBRIS_PUSH_MAX_SPEED = 4.0f;    // m/s
        static constexpr float DEBRIS_PUSH_DECAY     = 6.0f;    // 1/s (feet on the ground)

        // Test-only introspection: force foot-IK bone resolution and expose the
        // resolved ids. The golden regression (CharacterGoldenPoseTest) pins these
        // to the legacy mixamorig:* lookups so the body-plan refactor cannot
        // silently re-wire which bones drive foot IK.
        struct FootIKResolutionInfo {
            int leftUpLeg = -1, leftLeg = -1, leftFoot = -1;
            int rightUpLeg = -1, rightLeg = -1, rightFoot = -1;
            int hipBoneId = -1;
            bool cacheReady = false;
        };
        FootIKResolutionInfo resolveFootIKForTest();

        /// Resolve which clip a state should play, layered:
        ///   1. per-character animationMapping[stateKey] (user/race/NPC-def)
        ///   2. body-plan clipDefaults[stateKey] (creature vocabulary;
        ///      EMPTY on the humanoid plan by design)
        ///   3. the legacy humanoid switch, verbatim (sprint variants,
        ///      member-driven Attack/Block/Cast/... states)
        /// Humanoid resolution is pinned state-by-state to the pre-refactor
        /// switch in ClipSelectionTest.
        std::string clipForState(AnimatedCharacterState state, bool isSprinting) const;
        /// A3 item 2: how many clipForState() calls fell through to the legacy humanoid switch
        /// (layer 3). Zero on a plan-complete rig — the plan carries the table; the switch is
        /// only the guard for a plan that resolves nothing. Pinned by ClipSelectionTest.
        int legacyClipFallbackHits() const { return m_legacyClipFallbackHits; }

        // Animation state queries
        AnimatedCharacterState getAnimationState() const { return currentState; }
        std::string getCurrentClipName() const;
        float getAnimationProgress() const;
        float getAnimationDuration() const;
        // A3 transition-graph readbacks (tests + /api/animation/state).
        int   getCurrentClipIndex() const { return currentClipIndex; }
        float getAnimTime() const { return animTime; }
        float getPhaseJitter() const { return m_phaseJitter; }
        float getPlaybackRateForTest() const { return m_playbackSpeed * m_externalRateScale; }
        /// Crossfade seconds of the transition in flight (the plan edge's, else the default).
        float activeBlendDuration() const { return m_activeBlendDuration; }
        bool  isCrossfading() const { return isBlending; }
        /// FSM state that selected the current clip (the `from` of the next edge lookup).
        AnimatedCharacterState clipOwnerState() const { return m_clipOwnerState; }
        float getYaw() const { return currentYaw; }
        /// Drawn yaw = logical facing + the run-strafe lean (G-118).
        float getDrawYaw() const { return currentYaw + m_strafeLean; }
        float getStrafeLean() const { return m_strafeLean; }
        static constexpr float kStrafeLeanMax = 0.785398f;   // 45 deg
        /// Body lean (radians, +right) for a control input: only while RUNNING forward
        /// and strafing; a pure strafe or a walk has its own clips and gets none.
        static float strafeLeanFor(float forward, float strafe) {
            if (forward >= -0.6f || std::abs(strafe) <= 0.1f) return 0.0f;
            // The locomotion integrator moves strafe +1 toward the body's right-hand side,
            // which for a +Z-facing model is -x: a NEGATIVE yaw offset (manual review
            // 2026-09-16: the first version leaned the body away from the movement).
            const float a = -std::atan2(strafe, -forward);
            return a < -kStrafeLeanMax ? -kStrafeLeanMax : (a > kStrafeLeanMax ? kStrafeLeanMax : a);
        }
        /// Model-space Y the controller treats as the sole: the draw origin is
        /// worldPosition - this. Public so tests can measure drawn feet against a floor.
        float getSkeletonFootOffset() const { return skeletonFootOffset_; }
        // Set absolute facing (radians). Used by first-person/over-the-shoulder
        // hosts to lock the body's heading to the camera yaw so movement follows
        // the view. Turn input still rotates currentYaw when this isn't driven.
        void setFacingYaw(float yawRadians) { currentYaw = yawRadians; }

        /// Desynchronise this character's LOOPING locomotion from every other
        /// character's. Without it, a crowd that changes state on the same frame
        /// starts every walk cycle at phase 0 and advances by the same dt
        /// forever: an army marching in perfect lockstep, which reads as one
        /// puppet driving every body. There is no shared controller involved -
        /// there was simply no phase variance.
        void setPhaseJitterSeed(float seed01) { m_phaseJitter = wrapPhase(seed01); }
        float phaseJitter() const { return m_phaseJitter; }
        /// Start time for a clip entered by ANY path: cyclic clips (what the FSM's looping
        /// states resolve to on THIS rig) start at `phase01 * duration`, one-shots at 0
        /// (A0 #4 — one definition, three callers; A2 — no clip-name literals).
        float loopStartTime(const Phyxel::AnimationClip& clip, float phase01) const;
        /// Case-insensitive clip lookup by exact name; -1 when absent.
        int findClipIndexCI(const std::string& name) const;

        // ---- A3 composition: factors → masked / additive pose layers over the base ----
        /// One composed layer in flight. `mask` is per-bone (index = bone id), the root is
        /// never masked; additive layers apply the delta from the layer clip's own frame 0.
        struct PoseLayer {
            int clipIndex = -1;
            float time = 0.0f;              // layer clip time, clamps at duration (a pose holds)
            float weight = 0.0f;            // eased toward targetWeight (0.2 s)
            float targetWeight = 1.0f;      // 0 = fading out, dropped at 0
            bool additive = true;
            std::string maskName;
            std::vector<uint8_t> mask;
        };
        /// The character's factor coordinates (grip / load / condition / mood; `state` is
        /// filled from the FSM). Changing them re-selects the matching `role=layer` clips.
        void setCompositionFactors(const Phyxel::ClipMeta::Factors& f);
        const Phyxel::ClipMeta::Factors& compositionFactors() const { return m_factors; }
        const std::vector<PoseLayer>& activeLayers() const { return m_layers; }
        /// Bone ids in a named mask ("upper" | "arms" | "head" | "legs"), sorted; empty if unknown.
        std::vector<int> maskBones(const std::string& name) const;
        /// Resolved plan spine chain (root side first) the posture lean is distributed across.
        const std::vector<int>& spineChain() const { return m_spineChain; }
        /// Resolved plan headBone (-1 when the plan declares none).
        int headBoneId() const { return m_headBoneId; }

        // ---- Head-only look (feedback 2026-12-18): turn the head + neck toward a direction or point while the
        // body keeps whatever clip it plays. Procedural, applied after sampling like the posture lean; eased at
        // a fixed angular speed so it never snaps; clamped to a human range (yaw +-75 deg, pitch +-40 deg).
        /// Look `yawDeg` (positive = the character's RIGHT) and `pitchDeg` (positive = UP) relative to the body.
        /// holdSeconds < 0 = until cleared. turnSeconds = time to turn 90 degrees.
        void setHeadLook(float yawDeg, float pitchDeg, float holdSeconds = -1.0f, float turnSeconds = 0.35f);
        /// Keep looking at a world point (re-aimed every frame as the body moves or turns).
        void setHeadLookAt(const glm::vec3& worldPoint, float holdSeconds = -1.0f, float turnSeconds = 0.35f);
        /// Ease the head back to the clip's own pose.
        void clearHeadLook(float turnSeconds = 0.35f);
        /// The head-look offset applied this frame, degrees (x = yaw right, y = pitch up).
        glm::vec2 headLookApplied() const { return {m_hlCurYaw, m_hlCurPitch}; }
        bool headLookActive() const { return m_hlActive || m_hlCurYaw != 0.0f || m_hlCurPitch != 0.0f; }
        static constexpr float kHeadLookMaxYawDeg = 75.0f;
        static constexpr float kHeadLookMaxPitchDeg = 40.0f;
        /// A3 procedural modifiers (parameter TABLE, not clips — docs/AnimationSystemV3Plan.md §3b):
        /// extra forward lean in degrees from load + condition, and the cadence factor that scales
        /// locomotion playback AND the input-path move speed together (feet stay planted).
        float factorLeanDeg() const;
        float cadenceFactor() const;
        /// Cadence is a GAIT property: it scales the locomotion states only (idle breathing,
        /// attacks, casts and sits play at their authored rate whatever the load).
        bool  cadenceApplies() const;

        // ---- A3 off-hand pin (two-handed carry, L3) -------------------------------------
        /// Pin the OFF-hand (the arm chain that does not end in the grip bone) to a world point
        /// — the held item's second grip — with the plan's 2-bone arm chain. Eases in/out over
        /// 0.15 s; the target is refreshed every frame by the item's follow code.
        /// `tolerance` (m): how far the hand may miss and still count as holding (readback only).
        void setOffHandTarget(const glm::vec3& worldPoint, float tolerance = 0.05f);
        float offHandTolerance() const { return m_offHandTolerance; }
        /// "ok" (the hand is within tolerance), "off" (pinned but missing), "inactive" (no pin).
        const char* offHandContact() const {
            return !m_offHandActive ? "inactive" : (m_offHandError <= m_offHandTolerance ? "ok" : "off");
        }
        void clearOffHandTarget();
        bool  offHandPinActive() const { return m_offHandActive; }
        glm::vec3 offHandTarget() const { return m_offHandTarget; }
        /// World distance hand → target after the solve (readback / grip-distance check).
        float offHandError() const { return m_offHandError; }
        /// Resolved off-hand chain ids {upper, mid, hand}; -1 when the plan has no second arm.
        std::array<int, 3> offHandChain() const { return m_offHandChain; }
        /// H2: the rig's off-hand bone name (the hand of offHandChain), "" when the rig has none.
        std::string offHandBoneName() const {
            const int h = m_offHandChain[2];
            return (h >= 0 && h < (int)skeleton.bones.size()) ? skeleton.bones[h].name : std::string();
        }

        // ---- A4 seated solve (docs/AnimationSystemV3Plan.md §4 A4) -------------------------
        /// Seat affordances in WORLD space for the seat the character sits on: backrest lean and
        /// the armrest hand-rest points. Set by the sit command after sitAt(); cleared on stand.
        void setSeatAffordances(float backrestAngleDeg, const std::vector<glm::vec3>& armrestWorldPoints);
        struct SeatSolveState {
            float weight = 0.0f;              // 0..1 ramp: SitDown in, SittingIdle 1, SitStandUp out
            float pelvisError = 0.0f;         // world u, hips joint vs seat target after the solve
            float feetFloorError[2] = {0.0f, 0.0f};   // world u per leg (ankle target vs achieved)
            float leanDeg = 0.0f;             // torso lean applied this frame
            int   armrestContacts = 0;        // hands pinned to armrests this frame
            float thighAngleDeg = 0.0f;       // first leg, hip->knee vs horizontal (+ = knee above hip)
        };
        const SeatSolveState& seatSolve() const { return m_seatSolve; }
        /// Hips joint sits this far above the seat surface when seated (pelvis thickness).
        static constexpr float kHipsAboveSeat = 0.05f;
        static constexpr float kMaxBackrestLeanDeg = 35.0f;
        /// A3: ONE clip-switch entry for playAnimation() and the FSM/NPC switch. Looks up the
        /// plan edge (state owning the current clip -> `toState`) for blend seconds and phase
        /// sync, seeds the start time (gait-phase-synced via stanceL markers, else the
        /// character's own phase), and primes root-motion tracking so the delta keeps
        /// flowing through the crossfade.
        void beginClipTransition(int newClipIndex, AnimatedCharacterState toState);
        /// Start time in `to` that matches the gait phase of `from` at `fromTime`: both clips
        /// carrying stanceL → phase measured from the left plant; else plain cycle fraction.
        float phaseSyncedStartTime(const Phyxel::AnimationClip& from, float fromTime,
                                   const Phyxel::AnimationClip& to) const;
        /// Skeleton root (parentId == -1): owns root motion / warp / anchored playback.
        int skeletonRootIndex() const { return m_skeletonRoot; }
        /// The body plan this rig adopted at load (A2 L4 readback: `get_animation_state.plan`).
        const Scene::BodyPlan& bodyPlan() const { return m_bodyPlan; }
        const Scene::BodyPlan::Resolved& bodyPlanResolved() const { return m_bodyPlanResolved; }
        /// Trunk bones (plan root + non-arm, non-leg plan segments): thicker default boxes,
        /// the "spine" child preference in the box builder.
        bool isTrunkBone(int boneId) const { return m_trunkBones.count(boneId) != 0; }

        // --- A1 live MotionOracle capture (docs/AnimationSystemV3Plan.md §4 A1) ---
        // A per-character ring buffer of full-skeleton frames filled on the MAIN
        // thread at the end of update() while armed; drained by /api/animation/validate.
        // Arming never waits across frames (queued API commands run on the game loop).
        static constexpr std::size_t kOracleMaxFrames = 1800;  // 30 s @ 60 Hz / 6.7 s @ 270 Hz per character
        /// Arm the capture. Recording stops once BOTH `frames` frames and `minSeconds` of frame
        /// time have been captured (hard cap kOracleMaxFrames). The time floor exists because a
        /// frame count is not a duration: 90 frames at 270 fps is a third of a second — shorter
        /// than one stride — and the stance band then reads swing feet as planted (live
        /// 2026-09-29: 80 % "skate" that a 3 s window measured at 4.6 %). Returns the armed count.
        std::size_t startOracleRecording(std::size_t frames, float minSeconds = 0.0f);
        float       oracleWindowSeconds() const { return m_oracleElapsed; }
        void        stopOracleRecording() { m_oracleRecording = false; }
        bool        isOracleRecording() const { return m_oracleRecording; }
        std::size_t oracleFrameCount() const { return m_oracleFrames.size(); }
        float       oracleSecondsPerFrame() const { return m_oracleDt; }
        std::vector<Motion::OracleFrame> takeOracleFrames();    // moves the buffer out, disarms
        std::vector<std::size_t> oracleFootJoints() const;      // feet by name (shared rule with anim_lint)
        std::vector<std::array<std::size_t, 3>> oracleLegChains() const;   // (hip, knee, foot)
        /// Segment-box index pairs (into getBoneAABBs() order) whose bones are within two
        /// parent hops — allowed to overlap at the joint.
        std::vector<std::pair<std::size_t, std::size_t>> oracleBoxAdjacency() const;
        /// Ground height under (x, z) from the character's own voxel-world query, searched
        /// from one unit above the capsule; -FLT_MAX when no world / no ground.
        float groundYUnder(float x, float z) const;
        /// Same query with a FOOT-sized column (kFootProbeHalfWidth) instead of the capsule's:
        /// the capsule column reads the neighbouring higher cell up to a quarter unit early
        /// (A4 chair rail, A5 gate item 1). Use this for anything judged per foot.
        float groundYUnderPoint(float x, float z) const;
        static constexpr float kFootProbeHalfWidth = 0.05f;
        /// Half the sole's length along the facing: the ground under a foot is the MEDIAN surface
        /// under heel, ankle and toe (two of three on a level = the foot rests on that level).
        static constexpr float kFootHalfLength = 0.10f;
        /// Height of the plan's foot joint above the sole in the BIND pose (model units = world
        /// units): what "the foot is on the ground" means for this rig's ankle joint.
        float standingAnkleHeight() const;

        /// Wrap any float into [0,1). Static and free of character state so the
        /// contract is testable without a physics world and a loaded rig.
        static float wrapPhase(float s) {
            const float w = s - std::floor(s);
            return (w < 0.0f || w >= 1.0f) ? 0.0f : w;   // guards NaN/inf
        }

        /// The phase a given entity id maps to. Lives beside the thing that
        /// consumes it so the spawner and the tests cannot drift apart on the
        /// formula. Hashed (not random) so a character keeps the SAME phase each
        /// time it re-enters Walk - a re-rolled phase would visibly twitch.
        static float phaseSeedForId(const std::string& entityId) {
            const size_t h = std::hash<std::string>{}(entityId);
            return static_cast<float>(h % 10007u) / 10007.0f;
        }
        glm::vec3 getForwardDirection() const;
        glm::vec3 getFacing() const override { return getForwardDirection(); }

        // Animation playback control (for editor scrubbing / pause)
        void setAnimationPaused(bool paused) {
            m_animPaused = paused;
            if (paused) m_stairDriveActive = false;
        }
        bool isAnimationPaused() const { return m_animPaused; }

        /// Arm the stair Y-drive for exactly one clip pass (called by "Test Step Down").
        /// Without this, the drive is inactive in Preview so normal playback is unaffected.
        void activateStairDrive() { m_stairDriveActive = true; m_stairDriveNeedsInit = true; }
        void seekAnimation(float normalizedTime); // 0-1, snaps pose immediately
        // Seek to a specific clip by index AND evaluate bones immediately (for editor scrubbing)
        void seekToClip(int clipIndex, float normalizedTime);
        float getAnimationTime() const { return animTime; }
        void forceState(AnimatedCharacterState state) { currentState = state; }
        void resetStateTimer() { stateTimer = 0.0f; }

        // Warp preview: combine spatial + temporal warp for editor preview.
        // extraOffsetY   = testHeight - authoredFallDist (spatial: root bone Y at t=0).
        // warpScale      = testHeight / authoredFallDist (temporal: air phase stretch).
        // takeoffEnd     = normalized time when takeoff ends (air phase begins).
        // contactFrameNorm = normalized time when feet touch ground (air phase ends).
        void setWarpPreview(bool active,
                            float extraOffsetY     = 0.0f,
                            float warpScale        = 1.0f,
                            float takeoffEnd       = 0.1f,
                            float contactFrameNorm = 0.85f) {
            m_warpPreviewActive   = active;
            m_warpPreviewExtraY   = extraOffsetY;
            m_warpPreviewScale    = warpScale;
            m_warpPreviewTakeoffN = takeoffEnd;
            m_warpPreviewContactN = contactFrameNorm;
        }
        bool  isWarpPreviewActive() const { return m_warpPreviewActive; }
        float getWarpPreviewExtraY() const { return m_warpPreviewExtraY; }

        // Configurable blend duration
        void setBlendDuration(float duration) { blendDuration = duration; }
        float getBlendDuration() const { return blendDuration; }

        // Optional learned/procedural locomotion source. The existing clip
        // evaluation remains the base and exact fallback; authored actions are
        // never routed through this source. An explicit retarget map keeps the
        // source skeleton out of the character runtime.
        bool setMotionSource(
            std::shared_ptr<Motion::IMotionSource> source,
            const std::vector<Motion::RetargetJoint>& retargetJoints);
        void clearMotionSource();
        Motion::MotionSourceStatus getMotionSourceStatus() const;
        bool usedMotionSourceLastFrame() const { return m_usedMotionSourceLastFrame; }
        void setMotionSeed(std::uint64_t seed) { m_motionSeed = seed; }

        // Force a specific state machine state
        void setAnimationState(AnimatedCharacterState state);

        // Hot-reload animation clips from file (skeleton/model unchanged)
        bool reloadAnimations(const std::string& animFile);

        // Voxel model access (for anim editor)
        const Phyxel::VoxelModel& getVoxelModel() const { return voxelModel; }
        void setVoxelModel(const Phyxel::VoxelModel& model);

        // Sitting
        /// Begin the sit-down sequence.
        /// seatAnchorPos  – world-space seat anchor; per-state foot offsets are relative to this.
        /// facingYaw      – facing direction (radians) for the whole sitting sequence.
        void sitAt(const glm::vec3& seatAnchorPos, float facingYaw,
                   const glm::vec3& sitDownOffset = glm::vec3(0.0f),
                   const glm::vec3& sittingIdleOffset = glm::vec3(0.0f),
                   const glm::vec3& sitStandUpOffset = glm::vec3(0.0f),
                   float sitBlendDuration = 0.0f,
                   float seatHeightOffset = 0.0f);
        /// Begin standing up from seated state.
        void standUp();
        bool isSitting() const { return m_isSitting; }

        /// Refresh the cached sit offsets while the character is already sitting.
        /// Used by the interaction editor when a per-character profile override
        /// is written mid-session: without this the next physics tick snaps
        /// the character back to the stale anchor position.
        void refreshSitOffsets(const glm::vec3& sitDownOffset,
                               const glm::vec3& sittingIdleOffset,
                               const glm::vec3& sitStandUpOffset,
                               float sitBlendDuration,
                               float seatHeightOffset);

        /// Teleport to destinationPos, suppress kinematic movement, play clipName to completion,
        /// then resume normal movement. The clip's t=0 pose visually hides the teleport.
        void playAnchoredAnimation(const glm::vec3& destinationPos, float facingYaw,
                                   const std::string& clipName);
        bool isPlayingAnchoredAnimation() const { return m_isAnchoredAnim; }

        /// Teleport to startPos and play clipName from t=0 with normal physics (gravity, no position freeze).
        /// Used by the anim editor to test fall/jump clips with an elevated start position.
        void playClipFromPosition(const glm::vec3& startPos, float facingYaw,
                                  const std::string& clipName);

        /// Freeze kinematic physics (gravity + ground snap) so the character stays
        /// exactly where setPosition() puts it. Used by the anim editor.
        void setKinematicFrozen(bool frozen) { m_kinFrozen = frozen; if (frozen) m_kinVelocity = glm::vec3(0.0f); }
        bool isKinematicFrozen() const { return m_kinFrozen; }

        /// Hold in place (no gravity) until there is collidable ground under the feet, or `timeoutSec` passes.
        /// For a character staged into a world whose content is still arriving (deferred structures are written
        /// over several frames): without it the character fell ~0.5 s before the floor existed and landed on
        /// whatever was below (feedback 2026-12-16: an authored NPC 1.35 m under its floor). Gravity is not
        /// changed; it only starts once there is ground to stand on.
        /// A pinned body (a cinematic actor, NPC "pinned": true / set_npc_pinned) has no gravity and no ground snap
        /// until unpinned. Its own flag: the spawn ground hold also freezes the body, and its release cleared a pin set
        /// while it ran, so a teleported pinned actor fell (EndarSpire2 2026-12-28). Pinning ends any hold.
        void setPinned(bool pinned) {
            m_pinned = pinned;
            m_groundHoldLeft = 0.0f;
            m_kinFrozen = pinned;
            m_kinVelocity = glm::vec3(0.0f);
        }
        bool isPinned() const { return m_pinned; }
        void holdUntilGround(float timeoutSec = 15.0f) {   // counted only while no load runs
            if (m_pinned) return;   // a pinned actor stays where it is put
            m_groundHoldLeft = timeoutSec;
            m_kinFrozen = true;
            m_kinVelocity = glm::vec3(0.0f);
        }
        bool isHoldingForGround() const { return m_groundHoldLeft > 0.0f; }
        /// True when the physics occupancy (what movement stands on) has ground within 0.25 m under the feet.
        bool groundUnderFeet() const;
        /// The top of the collision floor (physics occupancy, what movement stands on) under `feet`, searched from
        /// `above` metres over it down to `below` metres under it, for this body's width. False when there is none in
        /// that band (or no physics world). Used to put a teleported body ON a floor it was placed a little inside.
        bool floorTopNear(const glm::vec3& feet, float above, float below, float* topY) const;
        void setPlaybackSpeed(float s) { m_playbackSpeed = std::max(0.01f, s); }
        float getPlaybackSpeed() const { return m_playbackSpeed; }
        glm::vec3 getSeatSurfacePos() const { return m_seatSurfacePos; }

        /// Sample a bone's local position from a clip at a given time. Returns
        /// glm::vec3(0) if the clip or bone has no position keyframes. Used
        /// internally to compute per-clip Hips anchor offsets for sit/stand.
        glm::vec3 sampleClipBonePos(int clipIndex, int boneIndex, float time) const;

        /// Position to use for camera follow / interaction queries. Equals
        /// worldPosition normally, but while sitting it returns the visible
        /// Hips XZ (worldPosition + rotated currentHipsLocal) so the camera
        /// doesn't jump when worldPosition snaps at sit/idle/stand clip
        /// boundaries. Y is kept as worldPosition.y (feet height).
        glm::vec3 getCameraTrackPosition() const;

        /// Interaction archetype (e.g. "humanoid_normal"). Parsed from .anim "# archetype:" header.
        const std::string& getArchetype() const { return m_archetype; }
        void setArchetype(const std::string& archetype) { m_archetype = archetype; }

        // ---- Bone Attachments (weapons, equipment visuals) ----

        /// Attach an extravoxel shape to a named bone (e.g. right_hand).
        /// Returns an attachment ID for later removal.
        int attachToBone(const std::string& boneName, const glm::vec3& size,
                         const glm::vec3& offset, const glm::vec4& color,
                         const std::string& label = "",
                         const glm::vec3& rotationDegrees = glm::vec3(0.0f),
                         const std::string& shape = "box",
                         const glm::vec3& tipScale = glm::vec3(1.0f),
                         const std::vector<AppearanceAttachmentPart>& clusterParts = {},
                         float roughness = 0.5f,
                         float metallic = 0.0f);

        /// Remove a bone attachment by ID.
        void detachFromBone(int attachmentId);

        /// World transform of an attachment (updated every frame after animation).
        /// Returns false if the attachment id is unknown.
        bool getAttachmentTransform(int attachmentId, glm::vec3& outPos, glm::quat& outRot) const;

        /// World transform of a named bone in the exact final render frame
        /// (visual spring, teeter, draw yaw, animation rotation, IK and pose
        /// layers included). Held items and validators use this instead of
        /// reconstructing a second, subtly different model transform.
        bool getBoneWorldTransform(const std::string& boneName,
                                   glm::vec3& outPos, glm::quat& outRot) const;

        /// Resolve a bone name to its skeleton id with aliasing: exact match first,
        /// then case/separator-insensitive with the "mixamorig:" prefix stripped
        /// ("right_hand" finds "mixamorig:RightHand"). Returns -1 if not found.
        int resolveBoneId(const std::string& boneName) const;

        /// Remove all bone attachments.
        void detachAll();

        /// Check if any attachments exist.
        bool hasAttachments() const { return !m_attachments.empty(); }
        size_t getAttachmentCount() const { return m_attachments.size(); }

        // State string conversion (public)
        static AnimatedCharacterState stringToState(const std::string& str);
        std::string stateToString(AnimatedCharacterState state) const;

        // Configurable step-up height
        void setMaxStepHeight(float height) { m_maxStepHeight = height; }
        float getMaxStepHeight() const { return m_maxStepHeight; }

        /// Set horizontal movement velocity (XZ), preserving vertical velocity (gravity).
        void setMoveVelocity(const glm::vec3& velocity);
        /// Combat knockback: rides the decaying push channel (walls block it, decays at DEBRIS_PUSH_DECAY,
        /// capped at DEBRIS_PUSH_MAX_SPEED); never touches move input or facing.
        void applyKnockback(const glm::vec3& velocity) override;
        glm::vec2 pushVelocity() const { return m_pushVel; }

        // ---- Water hooks (small-scale water plan Phase 4.3) ----
        // Injected so the scene class never links Core's water/VfxSystem. All optional;
        // null = dry world, zero cost. depthAt returns the water depth ABOVE a world point;
        // splash spawns the entry burst (pos, intensity 0..1.5). (52 W4.3b: addRipple went with the old
        // water's ripple field - a water-core pond rings from the legs as moving solids, 48.5.)
        struct WaterHooks {
            std::function<float(const glm::vec3&)> depthAt;
            std::function<void(const glm::vec3&, float)> splash;
            // Horizontal current velocity (m/s) at a world point (tangible-water Phase E) —
            // Null = still water everywhere.
            std::function<glm::vec3(const glm::vec3&)> flowAt;
        };
        void setWaterHooks(WaterHooks hooks) { m_water = std::move(hooks); }
        /// WaterCore 48 (A4): the wading state the last kinematic sub-step left - in water, the depth at the feet (m), the body's
        /// horizontal velocity (m/s) and the water's drag on it (m/s^2). Echoed by water_coupling / get_player_state.
        bool isWading() const { return m_wadeWet; }
        float wadeDepth() const { return m_wadeDepth; }
        glm::vec2 wadeVelocity() const { return m_wadeVel; }
        float wadeDragAcc() const { return m_wadeDragAcc; }
        float controllerHalfWidth() const { return m_originalHalfWidth; }
        /// 48.5 item 1: this character's limb boxes as collectMoverBoxes appends them, without consuming the mover feed's state
        bool peekMoverBoxes(std::vector<MoverBox>& out) const;

        // Control inputs
        void setControlInput(float forward, float turn, float strafe = 0.0f);
        void setSprint(bool sprint);
        void jump() override;
        void attack();
        void setCrouch(bool crouch);

        // ---- Spell casting (one-shot clip sequence, see SpellAnimMapper) ----

        /// One leg of a cast: a clip played `loops` times at `speed` (playback
        /// rate multiplier). A simple cast is one segment; a ritual is
        /// windup + loop*N + release.
        struct CastSegment {
            std::string clip;
            float speed = 1.0f;
            int   loops = 1;
        };

        /// Begin a spell-cast one-shot. Movement stops for the duration; the
        /// release callback fires once when the FINAL segment's clip reaches
        /// its authored releaseFrame (= hitFrameFraction clip_meta, default
        /// 0.5). Returns false if the character can't cast right now (sitting,
        /// airborne, derezzing, already casting, or unknown first clip).
        bool castSpell(const std::vector<CastSegment>& segments);
        bool isCasting() const { return currentState == AnimatedCharacterState::Cast; }

        /// Fired once per cast at the release frame (spawn VFX/projectile here).
        using OnCastReleaseCallback = std::function<void()>;
        void setOnCastRelease(OnCastReleaseCallback cb) { m_onCastRelease = std::move(cb); }

        // ---- Melee moveset (souls-style: light chains, heavy, held block) ----

        /// Moveset for the held weapon, set by the host on equip change.
        struct MeleeMoveset {
            std::vector<std::string> lightChain;  ///< ordered light-attack chain (loops)
            std::string heavy;                    ///< committed heavy attack ("" = none)
            std::string block;                    ///< guard clip held while blocking ("" = none)
            float attackRate      = 1.0f;         ///< playback-rate multiplier for attacks
            float chainWindowFrac = 0.35f;        ///< tail fraction of a swing accepting the next link
            float blockHoldFrac   = 0.5f;         ///< freeze the guard clip at this fraction while held
            bool itemClip = false;                ///< the held item named its attack clip: it beats the Attack mapping
        };
        void setMoveset(MeleeMoveset ms) { m_moveset = std::move(ms); m_chainIdx = 0; }
        const MeleeMoveset& getMoveset() const { return m_moveset; }

        /// Light attack: starts the chain from idle, or buffers the next link
        /// while a swing is in flight (executes at the chain window).
        void lightAttack();
        /// Heavy attack: one-shot commitment; ignored mid-swing (no chaining v1).
        void heavyAttack();
        /// Hold/release the guard stance (enters/leaves the Block state).
        void setBlocking(bool held) { m_blockHeld = held; }
        bool isBlocking() const { return currentState == AnimatedCharacterState::Block; }

        /// True while the current Attack state plays the heavy clip
        /// (hosts use this for damage multipliers at the hit frame).
        bool isCurrentAttackHeavy() const {
            return currentState == AnimatedCharacterState::Attack && m_attackIsHeavy;
        }

        /// Back-compat: the light chain as a flat list.
        const std::vector<std::string>& getAttackCombo() const { return m_moveset.lightChain; }

        // ---- Dodge (souls-style directional roll with i-frames) ----

        /// Begin a movement-relative dodge. `dirXZ` is a world-space XZ direction
        /// (the way to roll); a near-zero vector dodges straight back (backstep).
        /// Drives a fixed-duration kinematic lunge through the normal collision/
        /// gravity integrator, with an invulnerability sub-window. Rejected while
        /// airborne / sitting / casting / already dodging.
        void dodge(const glm::vec2& dirXZ);

        /// Convenience for the gameplay controller: dodge in the direction of the
        /// current movement input (W/A/S/D), resolved against the body facing the
        /// same way locomotion is. Neutral input backsteps.
        void dodgeFromInput();

        bool isDodging() const { return currentState == AnimatedCharacterState::Dodge; }

        /// True during the dodge's i-frame sub-window. CombatSystem skips hits on
        /// any target that reports this (see CombatSystem::setInvulnerabilityQuery).
        bool isDodgeInvulnerable() const;

        /// Tuning for the dodge (distance/duration in world units/seconds, i-frame
        /// window as fractions of the duration). Defaults give a snappy souls roll.
        void setDodgeParams(float distance, float duration,
                            float iframeStartFrac, float iframeEndFrac) {
            m_dodgeDistance = distance;
            m_dodgeDuration = duration;
            m_dodgeIFrameStartFrac = iframeStartFrac;
            m_dodgeIFrameEndFrac   = iframeEndFrac;
        }

        // ---- Hit reaction (flinch / stagger on taking damage) ----

        /// Play a hit reaction. `heavy` = full stagger (longer, committed); else a
        /// brief flinch. Interrupts locomotion/attacks (NOT a dodge — i-frames mean
        /// you weren't hit). Ignored during a short re-stun immunity window so rapid
        /// hits don't stun-lock. The host calls this when the character takes damage.
        void hitReact(bool heavy);
        bool isHitReacting() const { return currentState == AnimatedCharacterState::HitReact; }

        // ---- Death / knock-out ----

        /// Die: play the death clip once then freeze on the ground. Terminal until
        /// reviveToIdle(). `backward` picks the fall direction (front/back clip).
        void die(bool backward = false);
        bool isDead() const { return currentState == AnimatedCharacterState::Death; }

        // Physics ragdoll (feedback 2026-12-28, skytest). OPT-IN per character: `enabled` makes die() hand the body
        // to physics instead of playing the death clip; activateRagdoll() knocks a living character down on demand.
        struct RagdollConfig {
            bool enabled = false;
            float bodyDensity = 550.0f;       // kg/m^3; total mass is volume based
            float jointLimitScale = 1.0f;
            float linearDamping = 0.12f;
            float angularDamping = 0.2f;
        };
        void setRagdollConfig(const RagdollConfig& config) { m_ragdollConfig = config; }
        const RagdollConfig& ragdollConfig() const { return m_ragdollConfig; }
        bool activateRagdoll(const glm::vec3& impactImpulse = glm::vec3(0.0f),
                             const glm::vec3& impactPoint = glm::vec3(0.0f));
        void deactivateRagdoll();
        bool isRagdollActive() const { return m_ragdollActive; }
        bool isRagdollSettled() const;
        bool isRagdollRecoverable() const { return m_ragdollActive && isRagdollSettled() && !isDead(); }
        /// Stand a knocked-down (living) character back up where its body lies: ragdoll off, Idle. False if dead or
        /// not ragdolled.
        bool recoverFromRagdoll();
        /// {active, settled, recoverable, bodies, root{x,y,z}, max_speed} for readback.
        nlohmann::json ragdollState() const;

        /// Knock unconscious: drop to the ground for `layDurationSec`, then get up.
        void knockOut(float layDurationSec = 3.0f);

        /// True while down/incapacitated (dead, knocked out, or getting up) — hosts
        /// and behaviors should stop driving the character.
        bool isIncapacitated() const {
            return currentState == AnimatedCharacterState::Death ||
                   currentState == AnimatedCharacterState::KnockedOut ||
                   currentState == AnimatedCharacterState::GetUp;
        }

        /// Reset out of Death/KnockedOut/GetUp/Celebrate back to Idle (e.g. on respawn/revive).
        void reviveToIdle();

        /// Play a looping victory/emote clip (e.g. "taunt") until reviveToIdle().
        /// Movement is frozen. Ignored while dead/down.
        void celebrate(const std::string& clip = "taunt");
        bool isCelebrating() const { return currentState == AnimatedCharacterState::Celebrate; }

        // ---- Derez (falling-apart disintegration) ----

        /// Begin staggered voxel detachment. The character remains in the scene during the
        /// effect; voxels fall off one by one until the character is fully derezed.
        /// @param gpu       GPU particle system to spawn falling voxels into
        /// @param duration  Total time (seconds) from first voxel to last
        /// @param pattern   Detachment order (Wave=feet-up, Periphery=tips-in, Random)
        void beginDerez(Phyxel::GpuParticlePhysics* gpu, float duration = 2.0f,
                        DerezPattern pattern = DerezPattern::Wave);

        bool isDerezzing()    const;
        bool isFullyDerezed() const;

        // ---- Hit Frame Callback (for combat integration) ----

        /// Set the fraction (0.0-1.0) of the attack animation at which the hit triggers.
        void setHitFrameFraction(float fraction) { m_hitFrameFraction = fraction; }
        float getHitFrameFraction() const { return m_hitFrameFraction; }

        /// Set callback fired once per attack when the hit frame is reached.
        using OnHitFrameCallback = std::function<void()>;
        void setOnHitFrame(OnHitFrameCallback cb) { m_onHitFrame = std::move(cb); }

        // Animation Mapping
        void setAnimationMapping(const std::string& stateName, const std::string& animName);
        std::string getAnimationMapping(const std::string& stateName) const;
        const std::map<std::string, std::string>& getAnimationMappings() const { return animationMapping; }
        void removeAnimationMapping(const std::string& stateName);
        void setAnimationRotationOffset(const std::string& animName, float rotationDegrees);
        void setAnimationPositionOffset(const std::string& animName, const glm::vec3& offset);

        // Build a CharacterSkeleton from the currently loaded model.
        // Includes skeleton hierarchy, voxel model, appearance, bone sizes, and auto-generated joint defs.
        CharacterSkeleton buildCharacterSkeleton() const;

        /// World-space origin of the current strike: the most-forward forearm/hand
        /// segment (the limb actually swinging), so melee hit detection registers
        /// at the fist/weapon rather than from the chest. Falls back to chest height.
        glm::vec3 getAttackOrigin() const;

        // Get world-space AABBs for each visible bone (for voxel-accurate hit detection).
        struct BoneAABB {
            int boneId;
            std::string boneName;
            glm::vec3 center;
            glm::vec3 halfExtents;
        };
        std::vector<BoneAABB> getBoneAABBs() const;

        /// Evaluate a named animation clip at a specific normalized time [0,1] and return
        /// world-space bone AABBs — without disturbing the character's live playback state.
        /// overrideWorldPos is the foot-anchor position to use during evaluation (matches the
        /// per-state sitDownOffset / sittingIdleOffset / sitStandUpOffset conventions).
        /// Returns empty vector if the clip is not found.
        std::vector<BoneAABB> sampleBoneAABBsAtTime(const std::string& clipName,
                                                     float normalizedTime,
                                                     const glm::vec3& overrideWorldPos);

        // Access the loaded animation clips (for use as motor targets in physics mode)
        const std::vector<Phyxel::AnimationClip>& getAnimationClips() const { return clips; }
        std::vector<Phyxel::AnimationClip>& getAnimationClipsMut() { return clips; }
        const Phyxel::Skeleton& getSkeleton() const { return skeleton; }

        // ---- Motion trace (per-frame ring buffer for slide/teleport detection) ----
        // Recorded at the END of every update() call. Used by the interaction pipeline
        // to verify that worldPosition does not jump unexpectedly during sit/stand
        // transitions. Includes enough state to attribute any jump to a specific gate
        // (m_isSitting, isBlending, currentClipIndex).
        struct MotionTraceEntry {
            float     totalTime;       // m_totalTime when this entry was recorded
            float     deltaTime;       // deltaTime passed to update()
            glm::vec3 worldPos;        // worldPosition AFTER update()
            glm::vec3 hipsLocal;       // Hips bone localPosition (model space)
            int       state;           // currentState (AnimatedCharacterState as int)
            bool      isSitting;       // m_isSitting flag
            bool      isBlending;      // isBlending flag
            int       clipIndex;       // currentClipIndex
            float     animTime;        // animTime at record
        };

        const std::vector<MotionTraceEntry>& getMotionTrace() const { return m_motionTrace; }
        void clearMotionTrace() { m_motionTrace.clear(); }
        void setMotionTraceCapacity(size_t cap) { m_motionTraceCapacity = cap; }
        size_t motionTraceCapacity() const { return m_motionTraceCapacity; }

        // Get the physics controller body's linear velocity (for GPU particle collision)
        glm::vec3 getControllerVelocity() const;

    public:
        void setFootIKEnabled(bool enabled) { m_footIKEnabled = enabled; m_footIKBlend = 0.0f; }
        bool isFootIKEnabled() const { return m_footIKEnabled; }

        // ---- A5 grounding (docs/AnimationSystemV3Plan.md §4 A5) ----
        /// Per-frame readback of the terrain foot solve (world units / degrees). All zero when the
        /// solve did not run (IK off, airborne, sitting, no world).
        struct GroundingState {
            bool  enabled = false;
            float blend = 0.0f;
            float lCorr = 0.0f, rCorr = 0.0f;       // applied foot corrections (+ up), world u
            float pelvisShift = 0.0f;                // applied hip shift, world u (+ up)
            bool  lLock = false, rLock = false;
            bool  probeOk[2] = {false, false};       // a failed probe = a skipped correction
            float anklePitchDeg[2] = {0.0f, 0.0f};
            // diagnostics: what the probes saw and whether each foot was judged swinging
            float lSurf = 0.0f, rSurf = 0.0f, bodySurf = 0.0f;
            bool  lSwing = false, rSwing = false;
            bool  terrainBranch = false;             // false = the step-up (spring-lag) branch ran
            glm::vec3 lProbe{0.0f};                  // where the left foot was probed (world)
            bool  lContact = false, rContact = false, lHeld = false, rHeld = false;
            float hipsBeforeY = 0.0f, hipsAfterY = 0.0f;    // hips joint world Y around the pelvis shift
            float lAchieved = 0.0f, rAchieved = 0.0f;        // foot world dY actually produced by the IK
            float lToePre = 0.0f, rToePre = 0.0f, lHoldY = 0.0f, rHoldY = 0.0f, lAnkleY = 0.0f, rAnkleY = 0.0f;
            float lSurfAnkle = 0.0f, lSurfToe = 0.0f, lSurfHeel = 0.0f;
        };
        const GroundingState& grounding() const { return m_grounding; }
        /// Knobs (see POST /api/debug/foot_ik). Negative = unchanged. Clamped at the site:
        /// maxCorr <= step height (a longer reach plants a foot on a surface the capsule would
        /// not have climbed); probe half-width in [0.02, 0.15] (wider reads the neighbour cell);
        /// bodyRange <= 0.4 * leg length (deeper folds the knee through the thigh).
        void setGroundingKnobs(float maxCorrU, float probeHalfWidthU, float bodyRangeU);
        float groundingMaxCorr() const { return m_ikMaxFootCorr; }
        float groundingProbeHalfWidth() const { return m_ikProbeHalfWidth; }
        float groundingBodyRange() const { return m_ikBodyRange; }
        void resetFootLocks(); // clear all foot lock state — call before starting a new stair test

    protected:
        /// Called after keyframe sampling + updateGlobalTransforms, before bone body sync.
        /// Base implementation runs foot IK; override in subclass to add extra corrections.
        virtual void applyIKCorrections(float deltaTime);

        /// Additive posture: lean the spine chain forward by
        /// appearance_.postureLeanDeg (distributed across the spine bones so
        /// the hunch curves instead of hinging), applied after animation
        /// sampling and before global-transform composition. No-op at 0.
        void applyPostureLean();

    private:
        // ---- Foot IK ----
        struct FootIKBones {
            int upLegId = -1;
            int legId   = -1;
            int footId  = -1;   // the ankle joint
            int toeId   = -1;   // first child of the foot (ToeBase): the sole's front contact point
        };
        FootIKBones m_leftFoot;
        FootIKBones m_rightFoot;
        int   m_ikHipBoneId      = -1;    // pelvis/hip bone for body adjustment during IK
        // Foot IK (per-frame terrain foot-planting) is ON by default since A5 (2026-09-30): the
        // "~360 us/char/frame" of the old comment was never measured; measured on Release with 100
        // walking NPCs the ON-OFF delta is +0.035 ms/frame for all of them (0.4 us/char, inside
        // the A-B-A noise) because the flat-ground noise floor skips the solve. Clips opt out with
        // clip_meta footIKEnabled=0; POST /api/debug/foot_ik toggles it per character.
        bool  m_footIKEnabled    = true;
        bool  m_footIKCacheReady = false;
        float m_footIKBlend      = 0.0f;  // 0=off, 1=fully applied (ramped each frame)

        // Foot lock state — used during stair clips to pin feet to step surfaces.
        // When a foot contacts a surface, its world Y is recorded here and held by IK
        // while the body continues descending. lockBlend ramps 0→1 to ease in the lock.
        struct FootLockState {
            bool  active    = false;
            float lockedY   = 0.0f;
            float lockBlend = 0.0f;  // 0→1 ease-in after lock engages
        };
        FootLockState m_leftFootLock;
        FootLockState m_rightFootLock;
        // A5 terrain-follow knobs + readback
        float m_ikMaxFootCorr    = 4.0f / 9.0f + 0.05f;   // legacy k_maxFootCorr
        float m_ikProbeHalfWidth = kFootProbeHalfWidth;
        float m_ikBodyRange      = 0.25f;                 // derived from the plan legs in resolveFootBoneIds
        float m_ikLegLength      = 0.9f;
        float m_ikAnkleFlat      = 0.11f;                 // ankle height above the sole, flat foot (bind pose)
        glm::vec3 m_prevLeftToeWorld{0.0f}, m_prevRightToeWorld{0.0f};   // pre-IK toe positions, last frame
        GroundingState m_grounding;
        int   m_ikClipIndex    = -1;    // tracks clip changes to reset foot locks
        float m_ikPrevAnimTime = 0.0f;  // tracks animation time for loop-wrap detection

        /// Populate m_leftFoot / m_rightFoot bone IDs from skeleton.boneMap.
        void resolveFootBoneIds();

        /// Adopt the BodyPlan for the detected morphology and resolve it
        /// against the loaded skeleton. Called by every load path right after
        /// morphology detection (loadModel / loadFromSkeleton).
        void adoptBodyPlan();

        /// Analytical 2-bone IK (law of cosines). Modifies upLeg and leg currentRotation.
        /// targetWorld is the desired foot world-space position; invModel converts it to model space.
        /// blend ∈ [0,1] lerps between the animated foot pos and the IK target.
        void applyTwoBoneIK(int upLegId, int legId, int footId,
                            const glm::mat4& invModel, const glm::vec3& targetWorld,
                            float blend);

        // Protected accessors for subclasses (e.g. HybridCharacter IK)
        Phyxel::Skeleton& getSkeletonMut() { return skeleton; }
        Phyxel::AnimationSystem& getAnimSystemMut() { return animSystem; }

        const glm::vec3& getWorldPositionRef() const { return worldPosition; }
        float getCurrentYaw() const { return currentYaw; }
        Phyxel::ChunkManager* getChunkManagerPtr() const { return m_chunkManager; }

    private:
        // Body-plan descriptor for the loaded rig (docs/BodyPlan.md): names
        // the root/legs/segments/clip vocabulary so runtime code consumes plan
        // data instead of humanoid hardcodes. Populated by adoptBodyPlan().
        Scene::BodyPlan m_bodyPlan;
        Scene::BodyPlan::Resolved m_bodyPlanResolved;

        Phyxel::Skeleton skeleton;
        std::vector<Phyxel::AnimationClip> clips;

        std::shared_ptr<Motion::IMotionSource> m_motionSource;
        std::unique_ptr<Motion::HumanoidRetargeter> m_motionRetargeter;
        double m_motionClockSeconds = 0.0;
        bool m_usedMotionSourceLastFrame = false;
        std::uint64_t m_motionSeed = 0;
        float m_motionBlendWeight = 0.0f;
        std::vector<glm::quat> m_lastMotionPose;
        Phyxel::VoxelModel voxelModel;
        Phyxel::AnimationSystem animSystem;
        
        // Map from Bone ID to the visual offset from the bone pivot
        std::map<int, glm::vec3> boneOffsets;
        
        // Per-animation rotation offsets (to fix bad imports)
        std::map<std::string, float> animationRotationOffsets;
        // Per-animation position offsets (to fix alignment issues)
        std::map<std::string, glm::vec3> animationPositionOffsets;
        // User-defined mapping from State Name to Animation Name
        std::map<std::string, std::string> animationMapping;

        int currentClipIndex = -1;
        float animTime = 0.0f;

        // Per-character phase offset for LOOPING locomotion, in [0,1) of the
        // clip. Seeded once at spawn (NPCManager) via phaseSeedForId, so it is
        // stable for the life of the character. Zero by default: an unseeded
        // character behaves exactly as before, starting loops at 0.
        float m_phaseJitter = 0.0f;

        // One-shot dedup of "clip missing Speed" warnings emitted from the
        // movement step. Keyed by clip name.
        std::unordered_set<std::string> m_warnedSpeedFallback;
        
        // Blending support
        int previousClipIndex = -1;
        float previousAnimTime = 0.0f;
        float blendFactor = 0.0f;
        float blendDuration = 0.2f;
        bool isBlending = false;

        glm::vec3 worldPosition;
        
        // State Machine
        AnimatedCharacterState currentState = AnimatedCharacterState::Idle;
        bool isSprinting = false;
        bool isCrouching = false;

        bool jumpRequested = false;
        bool attackRequested = false;
        float stateTimer = 0.0f;
        bool m_hitFrameFired = false;       // Has the hit frame triggered for current attack?
        float m_hitFrameFraction = 0.4f;    // Default: 40% through attack animation
        OnHitFrameCallback m_onHitFrame;

        // Weapon-family moveset state (see setMoveset / lightAttack)
        MeleeMoveset m_moveset;
        size_t m_chainIdx = 0;            // next light-chain link to play
        bool   m_attackQueued = false;    // light input buffered during a swing
        bool   m_attackIsHeavy = false;   // current Attack state is the heavy clip
        bool   m_heavyRequested = false;
        bool   m_blockHeld = false;
        std::string m_currentAttackClip = "attack";
        /// Playback-rate multiplier for the active melee attack (1 outside Attack).
        float currentAttackRate() const {
            if (currentState != AnimatedCharacterState::Attack) return 1.0f;
            return m_moveset.attackRate > 0.01f ? m_moveset.attackRate : 1.0f;
        }

        // ---- Cast state (see castSpell) ----
        std::vector<CastSegment> m_castSegments;
        size_t m_castSegIdx       = 0;
        int    m_castLoopsLeft    = 0;     // remaining plays of the current segment
        bool   m_castReleaseFired = false;
        float  m_castReleaseFrac  = 0.5f;  // sampled from final clip's hitFrameFraction
        OnCastReleaseCallback m_onCastRelease;
        /// Playback-rate multiplier of the active cast segment (1.0 outside Cast).
        float currentCastSpeed() const {
            if (currentState != AnimatedCharacterState::Cast ||
                m_castSegIdx >= m_castSegments.size()) return 1.0f;
            float s = m_castSegments[m_castSegIdx].speed;
            return s > 0.01f ? s : 1.0f;
        }

        // ---- Dodge state (see dodge()) ----
        bool      m_dodgeRequested = false;
        glm::vec2 m_dodgeReqDirXZ{0.0f};       // requested world XZ dir (0 = backstep)
        glm::vec2 m_dodgeDirXZ{0.0f};          // active unit dir during the dodge
        float     m_dodgeDuration  = 0.8f;     // wall-clock seconds of the roll
        float     m_dodgeDistance  = 3.2f;     // world units travelled over the roll
        float     m_dodgeIFrameStartFrac = 0.12f;  // i-frames begin at this fraction
        float     m_dodgeIFrameEndFrac   = 0.55f;  // ...and end at this fraction
        std::string m_currentDodgeClip;        // selected directional roll clip

        // ---- Hit-reaction state (see hitReact()) ----
        bool        m_hitReactRequested = false;
        bool        m_hitReactHeavy     = false;
        std::string m_currentHitClip;          // selected reaction clip
        float       m_hitReactCdTimer   = 0.0f; // re-stun immunity countdown
        size_t      m_hitClipRotate     = 0;    // cycles the reaction clip for variety

        // ---- Death / knock-out / celebrate state ----
        std::string m_celebrateClip;            // victory emote clip (default "taunt")
        std::string m_deathClip;                // "death_front" / "death_back"
        float       m_koLayDuration     = 3.0f; // seconds to stay down when knocked out
        float       currentGetUpRate() const;   // speeds the long get-up clip to ~3s
        /// Pick a reaction clip (cycles hit_head/hit_stomach/hit_rib; falls back).
        std::string selectHitClip();

        /// Playback-rate multiplier so the full roll clip plays within the dodge
        /// window (its authored duration / m_dodgeDuration). 1.0 outside Dodge.
        float currentDodgeRate() const {
            if (currentState != AnimatedCharacterState::Dodge) return 1.0f;
            if (currentClipIndex < 0 || currentClipIndex >= (int)clips.size()) return 1.0f;
            float d = clips[currentClipIndex].duration;
            float T = m_dodgeDuration > 0.05f ? m_dodgeDuration : 0.05f;
            return d > 0.01f ? d / T : 1.0f;
        }
        /// Resolve + enter the Dodge state from a pending request (consumes it).
        void enterDodge();
        /// Pick the directional roll clip for a world dir relative to facing,
        /// falling back to an existing clip when the roll set isn't authored yet.
        std::string selectDodgeClip(const glm::vec2& worldDirXZ) const;
        /// True if a clip with this name is loaded.
        bool hasClip(const std::string& name) const;

        // Kinematic controller state (replaces Bullet controllerBody)
        glm::vec3 m_kinVelocity{0.0f};
        // Phase 3a mover feed: the last full tick's dt and whether it is yet to be collected.
        float m_moverTickDt = 0.0f;
        bool  m_moverFresh  = false;
        bool  m_moverHasPrev = false;   // the snapshot holds real centres (not the first tick)
        bool  m_segCentersValid = false; // updateSegmentBoxes has run at least once
        bool      m_kinGrounded = false;
        // Water/wading state (Phase 4.3)
        WaterHooks m_water;
        bool  m_wasInWater     = false;  // previous-frame wetness (entry-splash edge detect)
        float m_splashCooldown = 0.0f;   // per-entity splash rate limit (seconds)
        // WaterCore 48 (A4): the wading law's state (core/water/WadeDrag.h)
        glm::vec2 m_wadeWant{0.0f};      // this frame's input velocity (xz), before any push
        glm::vec2 m_wadeVel{0.0f};       // the body's horizontal velocity while in water (persists across sub-steps and frames)
        bool  m_wadeWet = false;         // in water (depth >= WadeParams::minDepth) at the last sub-step
        float m_wadeDepth = 0.0f;        // m, the last depth read at the feet
        float m_wadeDragAcc = 0.0f;      // m/s^2, the water's drag at m_wadeVel
        float currentForwardInput = 0.0f;
        float currentTurnInput = 0.0f;
        float currentStrafeInput = 0.0f;
        float currentYaw = 0.0f;
        // G-118 (2026-09-16): running while strafing (W+Q/E) played the plain forward run
        // while the body slid diagonally. The rig has no diagonal-run clip, so - as WoW
        // does - the DRAWN body is angled toward the movement direction (up to 45 deg)
        // while the logical facing (currentYaw: movement, aiming, root motion) is
        // untouched. Applied at the model-matrix rotate sites only.
        float m_strafeLean = 0.0f;         ///< radians, drawn yaw = currentYaw + m_strafeLean
        float m_strafeLeanTarget = 0.0f;

        // Frame-coherent voxel-contact snapshot. Refreshed once per update().
        // Read by edge-teeter / climb-up / climb-down FSM consumers, and by
        // the MCP /api/character/contact debug route.
        CharacterContact m_lastContact;

        // Phase M5 — Ledge mantle. When active, resolveKinematicMovement
        // overrides gravity and drives the capsule along a fixed timeline
        // from (startXZ, startY) to (endXZ, endY) over m_mantleDuration.
        bool      m_mantleActive   = false;
        float     m_mantleTime     = 0.0f;
        float     m_mantleDuration = 0.7f;
        glm::vec3 m_mantleStart{0.0f};
        glm::vec3 m_mantleEnd{0.0f};
        // True when an active Preview state was entered by an override
        // (auto-mantle / ladder), so the FSM knows to auto-return to Idle
        // when the override clears. False for asset-editor Preview.
        bool      m_previewOwnedByOverride = false;
        bool      m_previewPlaybackManaged = false;
        bool      m_previewPlaybackLoop = true;
        bool      m_previewPlaybackComplete = false;
        bool      m_previewReturnToGameplay = false;
    public:
        // Returns true if a mantle was successfully started.
        bool beginMantle(const glm::vec3& start, const glm::vec3& end,
                         float durationSec = 0.7f);
        bool isMantleActive() const { return m_mantleActive; }

        // Phase M7 — Ladder climb. Continuous (not timeline-based): the
        // character locks XZ to the rail centreline, gravity is suspended,
        // and m_ladderInput.y drives vertical velocity. Caller drives the
        // climb each tick with setLadderInput(); detach via endLadderClimb().
        bool beginLadderClimb(const glm::vec3& railXZ_topY,
                              float bottomY,
                              float climbSpeed = 1.5f);
        void setLadderInput(float vertical);   // +1 = up, -1 = down, 0 = hold
        void endLadderClimb();
        bool isOnLadder() const { return m_ladderActive; }
        glm::vec2 getLadderRailXZ() const { return glm::vec2(m_ladderRailX, m_ladderRailZ); }

        // Public hook so the API server can simulate a player-style jump for
        // FSM-wire tests (Phase M5/M6 integration smokes).
        void requestJump() { jumpRequested = true; }

        // --- Gameplay-event edge flags --------------------------------------
        // Set centrally at the end of update(): entering the Jump state ->
        // justJumped; the kinematic grounded flag going false->true ->
        // justLanded. The host (editor app / game runtime) consumes these each
        // frame and fans them out (GameEventLog "player_jumped"/"player_landed",
        // trigger system) without duplicating FSM transition logic.
        bool consumeJustJumped() { bool v = m_justJumped; m_justJumped = false; return v; }
        bool consumeJustLanded() { bool v = m_justLanded; m_justLanded = false; return v; }
        bool isGrounded() const { return m_kinGrounded; }
        // Kinematic velocity: use getControllerVelocity().
    private:
        bool m_justJumped = false;
        bool m_justLanded = false;
        bool m_prevGroundedForEvents = false;
        AnimatedCharacterState m_prevStateForEvents = AnimatedCharacterState::Idle;
    private:
        // M7 ladder state
        bool  m_ladderActive   = false;
        float m_ladderRailX    = 0.0f;
        float m_ladderRailZ    = 0.0f;
        float m_ladderTopY     = 0.0f;
        float m_ladderBottomY  = 0.0f;
        float m_ladderSpeed    = 1.5f;
        float m_ladderInput    = 0.0f;
    private:

        // Phase M2 — Edge teeter: when enabled and the character is idle near
        // a voxel-column edge, apply a small visual pelvis offset away from the
        // edge so the pose visibly "shrinks back" from the drop. Default off
        // (opt-in via MCP set_teeter_blend) to keep existing visuals unchanged.
        bool  m_enableTeeterBlend  = false;
        float m_teeterAmount       = 0.0f;   // 0..1, lerped each frame
        glm::vec2 m_teeterDirXZ    = {0.0f, 0.0f};  // unit XZ direction away from edge
    public:
        const CharacterContact& getLastContact() const { return m_lastContact; }
        void  setTeeterBlendEnabled(bool on) { m_enableTeeterBlend = on; if (!on) { m_teeterAmount = 0.0f; } }
        bool  isTeeterBlendEnabled() const { return m_enableTeeterBlend; }
        float getTeeterAmount() const { return m_teeterAmount; }
        glm::vec2 getTeeterDirXZ() const { return m_teeterDirXZ; }
    private:

        // External velocity override (used by NPC patrol behavior)
        glm::vec3 externalVelocity{0.0f};
        bool hasExternalVelocity = false;

        // Terrain step-glide (smooth step-up / step-down over small voxel obstacles)
        float m_maxStepHeight    = 4.0f / 9.0f;  // Max obstacle height to glide over (4/9 voxel unit ≈ 2 subcubes)
        float m_stepGlideSpeed   = 4.0f;          // Y units/s for smooth ascent or descent
        float m_stepGlideTargetY = -1.0e30f;      // Active glide target Y (-1e30 = inactive)

        // Visual body spring — the skeleton renders from m_visualBodyY rather than
        // worldPosition.y directly. This smooths out instant capsule snaps (step-up,
        // ground snap) so the legs have time to react via per-foot IK.
        float m_visualBodyY    = 0.0f;
        float m_visualBodyVel  = 0.0f;
        bool  m_visualBodyInit = false;

        // Legacy step-up fields (kept to avoid breaking debug log / slider code)
        float     m_stepCooldown      = 0.0f;
        glm::vec3 m_prevStepCheckPos{0.0f};
        int       m_blockedFrames     = 0;

        // Foot position cache for swing-phase detection in terrain IK
        glm::vec3 m_prevLeftFootWorld{0.0f};
        glm::vec3 m_prevRightFootWorld{0.0f};
        bool      m_footPosValid = false;

        // Per-foot obstacle stepping — independent per leg, activates only when the
        // surface beneath a foot is 1/9 to 4/9 above the current foot Y.
        // Flat terrain correction is ~0, which is below the 1/9 minimum → never fires.
        struct FootStepState {
            bool  active  = false;  // step target is latched
            float targetY = 0.0f;   // world Y of detected step surface
            float blend   = 0.0f;   // 0→1 ease-in, ramps down on swing/deactivation
        };
        FootStepState m_leftStep;
        FootStepState m_rightStep;
        // When a step-up glide fires, this records the obstacle top Y and a
        // countdown timer so IK persists for a full natural-looking window even
        // though the capsule glide itself completes in ~1-2 frames.
        float m_stepIKObstacleY   = -1.0e30f;
        float m_stepIKTimer       = 0.0f;
        float m_stepIKOriginalH   = 0.0f;  // >0 = step-up height; <0 = step-down height
        bool  m_stepIKInitialized = false; // true once stay-foot has been determined
        bool  m_stepIKLeftIsStay  = false; // which foot gets the per-step correction

        // Root motion state
        float m_prevAnimTime = 0.0f;          // animTime from previous frame (loop-wrap detection)
        glm::vec3 m_prevRootPos{0.0f};        // root bone animated position from previous frame (delta base)
        bool m_yRootMotionActive = false;     // true when current clip extracts Y root motion (suppresses gravity)
        int m_prevClipIndex = -1;             // clip index from last frame (detects clip transitions)
        bool  m_stairDriveActive    = false;   // armed by activateStairDrive(); auto-clears after one pass
        bool  m_stairDriveNeedsInit = false;   // true on first frame after arm: captures world start
        glm::vec3 m_stairDriveWorldStart{0.0f}; // worldPosition when drive was armed

        // Anchored one-shot animation
        bool m_isAnchoredAnim = false;        // true while playing an anchored clip
        glm::vec3 m_anchorPos{0.0f};          // worldPosition frozen here during anchored playback
        float m_anchorYaw = 0.0f;             // yaw frozen during anchored playback
        int m_anchorClipIndex = -1;           // clip index of the anchored animation

        bool m_kinFrozen = false;             // suppresses gravity + ground snap (anim editor use)
        float m_groundHoldLeft = 0.0f;        // holdUntilGround: seconds left; > 0 = frozen until ground
        bool  m_pinned = false;               // setPinned: frozen until unpinned (never released by the ground hold)
        float m_playbackSpeed      = 1.0f;   // animation time multiplier (editor slow-mo)
        // A0 #5: external-velocity (behaviour-driven) movement scales playback to
        // bodySpeed / clip.Speed so stance feet stay planted; 1.0 on every other path.
        float m_externalRateScale  = 1.0f;

        // A3 item 2: legacy-switch fall-through counter (see legacyClipFallbackHits).
        mutable int m_legacyClipFallbackHits = 0;
        // A3 transition graph: the blend seconds of the switch in flight, and the FSM state
        // that owns the current clip (the `from` of the next edge lookup).
        float m_activeBlendDuration = 0.2f;
        AnimatedCharacterState m_clipOwnerState = AnimatedCharacterState::Idle;
        // A3 composition (see setCompositionFactors / applyPoseLayers).
        Phyxel::ClipMeta::Factors m_factors;
        std::vector<PoseLayer> m_layers;
        std::map<std::string, std::vector<uint8_t>> m_masks;   // name -> per-bone membership
        std::vector<int> m_spineChain;                          // plan spineChain resolved to ids
        int m_headBoneId = -1;
        // head look state (degrees; see setHeadLook)
        bool      m_hlActive = false, m_hlAtPoint = false;
        glm::vec3 m_hlPoint{0.0f};
        float     m_hlTargetYaw = 0.0f, m_hlTargetPitch = 0.0f, m_hlCurYaw = 0.0f, m_hlCurPitch = 0.0f;
        float     m_hlHold = -1.0f, m_hlDegPerSec = 90.0f / 0.35f;
        void      updateHeadLook(float dt);
        void      applyHeadLook();                                  // plan headBone resolved
        // A3 off-hand pin state (see setOffHandTarget / applyOffHandPin).
        std::array<int, 3> m_offHandChain{-1, -1, -1};
        // A4 seated solve state (see applySeatSolve).
        SeatSolveState m_seatSolve;
        float m_seatBackrestLeanDeg = 0.0f;
        std::vector<glm::vec3> m_seatArmrestPoints;   // world
        float m_seatFloorY = 0.0f;                    // floor under the feet when the sit began
        float m_seatAnkleHeight = 0.08f;              // ankle joint height above the sole (standing)
        void applySeatSolve(float deltaTime);          // after global transforms, before render
        glm::vec3 m_offHandTarget{0.0f};
        bool  m_offHandActive = false;
        float m_offHandBlend  = 0.0f;
        float m_offHandError  = 0.0f;
        float m_offHandTolerance = 0.05f;
        void resolveOffHandChain();                             // in adoptBodyPlan
        void applyOffHandPin(float deltaTime);                  // after global transforms
        void resolvePoseMasks();                                // from the plan, in adoptBodyPlan
        void refreshPoseLayers();                               // re-select layers for state+factors
        void applyPoseLayers(float deltaTime);                  // compose over the evaluated base
        // A2: the two roots, named (see adoptBodyPlan).
        int m_skeletonRoot = 0;
        std::set<int> m_trunkBones;

        // A1 oracle ring buffer (see startOracleRecording).
        void captureOracleFrame(const glm::mat4& modelMatrix, float dt);
        bool        m_oracleRecording    = false;
        bool        m_oracleHavePrev     = false;
        std::size_t m_oracleFramesWanted = 0;
        float       m_oracleMinSeconds   = 0.0f;   // time floor for the window (see startOracleRecording)
        float       m_oracleElapsed      = 0.0f;   // Σ dt of the captured frames
        float       m_oracleDt           = 1.0f / 60.0f;
        glm::vec3   m_oraclePrevWorldPos{0.0f};
        std::deque<Motion::OracleFrame> m_oracleFrames;
        bool  m_animPaused         = false;   // freeze animTime tick (editor scrubbing)
        bool  m_warpPreviewActive  = false;
        float m_warpPreviewExtraY  = 0.0f;   // spatial: root bone Y offset at t=0
        float m_warpPreviewScale   = 1.0f;   // temporal: air phase stretch (actual/authored dist)
        float m_warpPreviewTakeoffN= 0.1f;   // normalized time where takeoff ends
        float m_warpPreviewContactN= 0.85f;  // normalized time where landing begins

        // Step-up debug ring buffer
        struct StepDebugEntry {
            float timestamp = 0.0f;
            float charX = 0.0f, charY = 0.0f, charZ = 0.0f;
            float obstacleHeight = 0.0f;
            float stepHeight = 0.0f;
            std::string result;  // "stepped", "blocked", "cooldown", "no_obstacle"
            int blockedFrames = 0;
        };
        static constexpr size_t STEP_LOG_MAX = 50;
        std::vector<StepDebugEntry> m_stepDebugLog;
        float m_totalTime = 0.0f;  // running clock for timestamps

        // Update LOD state. m_lodAccum banks the delta time of skipped frames;
        // m_lodJitter (per-instance, [0,1)) perturbs the effective tick period so
        // many characters sharing the same distance/phase don't all tick on the
        // same frame (which would produce a periodic spike instead of smooth
        // amortization).
        float m_lodAccum = 0.0f;
        float m_lodJitter = 0.0f;
        static glm::vec3 s_viewerPos;
        static bool      s_viewerValid;
        static bool      s_lodEnabled;
        static uint32_t  s_fullUpdates;   ///< see consumeFullUpdateCount()
        static uint32_t  s_tickBudget;    ///< remaining full ticks this frame
        static uint32_t  s_configuredBudget;
        /// A deferred character never goes longer than this without a full tick, even
        /// when the budget is exhausted — bounds pose staleness for distant crowds.
        static constexpr float k_lodMaxStaleness = 0.5f;
        // Distance² thresholds and tick periods. Within k_lodMidDistSq: full rate.
        //
        // The far tiers exist because 15 Hz is NOT enough deferral once a crowd makes the
        // frame slow — a feedback trap. Measured at n=1024: frame ~46 ms vs a 66 ms far
        // period meant characters still ticked every second frame, so 613 of 1024 ran a
        // FULL update per frame and the LOD saved almost nothing exactly when it was
        // needed most. The extra tiers keep deferring as distance grows so the tick count
        // stays bounded instead of tracking frame time.
        static constexpr float k_lodMidDistSq     =  30.0f *  30.0f;  // >30u  -> 30 Hz
        static constexpr float k_lodFarDistSq     =  60.0f *  60.0f;  // >60u  -> 15 Hz
        static constexpr float k_lodVeryFarDistSq = 120.0f * 120.0f;  // >120u ->  6 Hz
        static constexpr float k_lodDistantDistSq = 220.0f * 220.0f;  // >220u ->  2 Hz
        static constexpr float k_lodMidPeriod     = 1.0f / 30.0f;
        static constexpr float k_lodFarPeriod     = 1.0f / 15.0f;
        static constexpr float k_lodVeryFarPeriod = 1.0f /  6.0f;
        static constexpr float k_lodDistantPeriod = 1.0f /  2.0f;

    public:
        const std::vector<StepDebugEntry>& getStepDebugLog() const { return m_stepDebugLog; }
        void clearStepDebugLog() { m_stepDebugLog.clear(); }
    private:
        
        void createController(const glm::vec3& position);
        void resizeController();
        float computeSkeletonHeight() const;
        void updateCompoundTransforms();   // no-op
        void resolveKinematicMovement(float dt);
        void resolveKinematicMovementImpl(float dt);
        glm::vec2 m_pushVel{0.0f};   // Phase 6a debris push velocity (x, z)
        bool kinematicResidencyHold() const;  // streaming world + unstreamed ground below
                                              // -> hold in place instead of free-falling
        void updateStateMachine(float deltaTime);
        void detectAndApplyStepUp(const glm::vec3& desiredVelocity, float deltaTime);
        void configureAnimationFixes();
        void applySkeletonProportions();  // Scale skeleton joints + anim keyframes per appearance
        void buildBodiesFromModel();  // Builds physics + visual bodies from skeleton/voxelModel
        void clearBodies();  // Remove all physics bodies for rebuild
        void syncRagdollPose();
        void resolveBodyPartCollisions();  // Per-limb voxel collision push-out

        // Appearance (colors + proportions)
        CharacterAppearance appearance_;

        struct RagdollBoneBody {
            int boneId = -1;
            Physics::VoxelRigidBody* body = nullptr;
            glm::vec3 bodyToBoneLocal{0.0f};
            std::vector<int> partIndices;
        };
        RagdollConfig m_ragdollConfig;
        std::vector<RagdollBoneBody> m_ragdollBodies;
        std::vector<uint32_t> m_ragdollConstraintIds;
        bool m_ragdollActive = false;
        size_t m_ragdollRoot = 0;          // the body of the root-most bone (pelvis) -- position readback, get-up spot
        float m_ragdollStandOffset = 0.0f; // worldPosition.y minus the body's lowest point when it went down

        // Vertical offset from model-space origin to the lowest bone (feet).
        // Used to align visual feet with the bottom of the controller box.
        float skeletonFootOffset_ = 0.0f;

        // Original unscaled template data (for rebuilding with different proportions)
        Phyxel::Skeleton originalSkeleton_;
        Phyxel::VoxelModel originalVoxelModel_;
        std::vector<Phyxel::AnimationClip> originalClips_;
        bool hasOriginalTemplate_ = false;

        // ---- Bone Attachments ----
        struct BoneAttachment {
            int id;
            int boneId;
            glm::vec3 size;
            glm::vec3 offset;
            glm::vec4 color;
            std::string label;
            glm::vec3 rotationDegrees{0.0f};
            std::string shape{"box"};
            glm::vec3 tipScale{1.0f};
            glm::vec3 worldPos{0.0f};
            glm::quat worldRot{1, 0, 0, 0};
            std::vector<AppearanceAttachmentPart> clusterParts;
        };
        std::vector<BoneAttachment> m_attachments;
        int m_nextAttachmentId = 1;
        glm::mat4 m_modelWorldTransform{1.0f};

        float m_originalHalfHeight = 0.95f;  // controller half-height (kinematic)
        float m_originalHalfWidth  = 0.25f;  // controller half-width  (kinematic)

        // Interaction archetype (parsed from .anim "# archetype:" header, default "humanoid_normal")
        std::string m_archetype = "humanoid_normal";

        // Sitting state
        bool m_isSitting = false;
        glm::vec3 m_seatSurfacePos{0.0f};  // seat anchor position (with height offset applied)
        float m_seatFacingYaw = 0.0f;
        int m_hipBoneIndex = -1;            // cached index of the hip bone
        float m_bindPoseHipHeight = 0.8f;   // bind-pose hip height (fallback)

        // Per-sit-state foot snap offsets (world-space, from InteractionPoint)
        glm::vec3 m_sitDownOffset{0.0f};
        glm::vec3 m_sittingIdleOffset{0.0f};
        glm::vec3 m_sitStandUpOffset{0.0f};
        float m_sitBlendDuration = 0.0f;    // crossfade duration for sit transitions
        float m_lastSeatHeightOffset = 0.0f; // last seatHeightOffset baked into m_seatSurfacePos.y

        // ---- Per-clip Hips reference offsets (Mixamo sit chain compensation) ----
        // The three sit clips were authored with different model-space origins:
        //   stand_to_sit ends with Hips at z=-0.471 (leaned back in chair)
        //   sitting_idle starts with Hips at z=+0.035 (upright on seat)
        //   sit_to_stand starts with Hips at z=+0.033, ends at z=+0.510 (forward)
        // To make the visible Hips world position continuous across clip boundaries,
        // each sit state shifts worldPosition by its reference Hips so that
        //   worldPosition + rotateByYaw(hipsRef) == seat anchor
        // at the clip's reference frame. Sampled once in sitAt() from the clip data.
        glm::vec3 m_hipsRef_sitDown{0.0f};     // hips XZ at END of stand_to_sit
        glm::vec3 m_hipsRef_sittingIdle{0.0f}; // hips XZ at START of sitting_idle
        glm::vec3 m_hipsRef_sitStandUp{0.0f};  // hips XZ at START of sit_to_stand

        // When true, the next clip-change should be a hard cut (blendDuration=0).
        // Defense-in-depth in case the sit-cycle exit triggers a clip switch from
        // the normal-path animation selection rather than the sit-block path.
        bool m_pendingClipSnap = false;

        // Motion trace ring buffer — see public MotionTraceEntry
        std::vector<MotionTraceEntry> m_motionTrace;
        size_t m_motionTraceCapacity = 1024;

        // Per-limb voxel collision
        Phyxel::ChunkManager* m_chunkManager = nullptr;

        // 8-segment collision boxes — one per major body segment, follow animation pose
        struct SegmentBox {
            std::string boneName;
            int boneId = -1;
            glm::vec3 center{0.0f};           // world-space center, updated each frame
            glm::vec3 halfExtents{0.0f};      // bind-pose local half-extents (source of truth)
            glm::vec3 worldHalfExtents{0.0f}; // AABB refit each frame from rotated corners
            bool isArm = false;
            bool colliding = false;
            // Phase 3a movers (kept LAST: segment boxes are built by positional aggregate init).
            glm::quat worldRotation{1.0f, 0.0f, 0.0f, 0.0f};   // bone rotation
            glm::vec3 prevCenter{0.0f};       // centre at the start of the current full tick
            glm::vec3 velocity{0.0f};         // per-limb velocity from the pose delta
        };
        std::vector<SegmentBox> m_segmentBoxes;
        bool m_limbBlocked = false;  // true this frame if any arm segment overlaps a voxel

        // F5 debug visualization
        Phyxel::RaycastVisualizer* m_raycastVisualizer = nullptr;

        // ---- Derez state ----
        struct DerezEntry {
            glm::vec3 worldPos;
            glm::vec3 scale;
            glm::vec4 color;
            float     detachTime;
            size_t    partIndex;  // index into parts[] at snapshot time (used for active=false)
        };
        struct DerezState {
            std::vector<DerezEntry> queue;   // sorted ascending by detachTime
            size_t  nextIdx  = 0;
            float   elapsed  = 0.0f;
            float   duration = 2.0f;
            bool    active   = false;
        };
        std::optional<DerezState>    m_derezState;
        Phyxel::GpuParticlePhysics*  m_gpuPhysics = nullptr;

        void buildSegmentBoxes();          // called once after buildBodiesFromModel()
        void clearSegmentBoxes();          // called in clearBodies() and destructor
        void updateSegmentBoxes();         // sync segment box transforms to animated pose each frame
        void checkSegmentVoxelOverlap();   // detect arm/limb overlapping world voxels
        void drawSegmentBoxDebug();        // draw wireframe boxes via RaycastVisualizer when F5 on
    };
}
}
