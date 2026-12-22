// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/S21-animation.md R1-R15, D3, D5-D12)
// - Purpose: the runtime of one Animator (AnimatorComponent::runtime): parameter values, the
//   state machine of every layer, montage slots, IK state, the bound rig and clips, and the
//   evaluation that turns them into a pose, events and root motion each update.
// - Lifecycle: AnimatorSystem fills and binds it on the main thread (setController, bind, the
//   clip and montage loads), then calls advance() + evaluate() from its parallel wave (one
//   instance per job, no shared mutable state), then reads `output` on the main thread. Scripts
//   and tools call the control functions (setFloat, play, playMontage ...) on the main thread
//   between updates.
// - State machine (D5): Any State transitions first, then the current state's, in order; at
//   most one transition starts per layer and update; conditions ANDed; triggers stay set until
//   a transition that tests them is taken (or resetTrigger, or the max age setTrigger gave them
//   runs out: 0 is the next update); exit time below 1 is tested every
//   loop at that fraction, from 1 once; an interrupted transition freezes the layer's last pose
//   as a snapshot it blends from; sub-state machines enter through their entries then their
//   default; Exit continues with the parent's transitions out of that machine, else the
//   parent's entry. A seek (play(state, time)) fires no event.
// - Allocation: after the first evaluation with a given controller, rig and montage set, an
//   update allocates nothing (scratch, poses and output lists are sized at bind and reused; Mesh
//   Space Rotation's scratch at bind or by its setters, and only while a layer uses it).
// - Mesh Space Rotation (docs/specs/mesh-space-rotation.md): an Override layer above 0 with the
//   option keeps its boundary bones' rig-space rotation in the combine, layer by layer, before IK.
// - Thread-safety: see Lifecycle.

#ifndef ANIMATOR_INSTANCE_H
#define ANIMATOR_INSTANCE_H

#include "Export.h"
#include "action/Ease.h"
#include "animation/AnimationClip.h"
#include "animation/AnimationEvent.h"
#include "animation/AnimatorAssetIO.h"
#include "animation/AnimatorPose.h"
#include "animation/AnimatorRetarget.h"
#include "animation/AnimatorRig.h"
#include "animation/BlendTree.h"
#include "animation/CompiledController.h"
#include "animation/RootMotion.h"
#include "component/AnimatorComponent.h"

#include <memory>
#include <string>
#include <vector>

namespace jasperengine::anim{

    // One clip the Animator plays (a controller clip slot after overrides, or a montage's clip)
    struct JASPERENGINE_API AnimatorClipSlot{
        AnimatorAssetRef ref;               // as referenced
        std::string path;                   // what is loaded (after clipOverrides)
        std::shared_ptr<const AnimationClip> clip;
        uint64_t generation = 0;
        bool failed = false;
        std::string error;
        float retry = 0.0f;
        bool reported = false;
        bool bound = false;                 // bound to the current rig
        RigClipBinding binding;             // the tracks that play by path (all of a clip that is not retargeted)
        RigClipCursors cursors;
        // the one retarget path (AnimatorRetarget.h): a humanoid clip, or a generic clip of another
        // humanoid model (Retarget Auto), or a clip whose state asks for humanoid playback
        RetargetBinding retarget;
        std::vector<KeyCursor> retargetCursors;     // per clip track
        bool retargeted = false;            // plays through the humanoid path
        bool humanoid = false;              // the controller asks for the humanoid path (a state's Retarget, Mirror, Foot IK)
        ClipRootMotion rootMotion;
        // root motion: the bone, its tracks, the fixed transform of its parent chain
        int rootBone = -1;
        int rootPositionTrack = -1;
        int rootRotationTrack = -1;
        Affine rootParent;
        Affine rootParentInverse;
        Quaternion rootParentRotation;
        // the basis at time 0 and the Based Upon start correction (RootMotion.h)
        RootMotionFrame rootFrame;
        // the clip's Based Upon reads the humanoid body (a usable humanoid under the root bone)
        bool rootBody = false;
        // one lap of the root (P and the heading change at 0 and at the clip's length, baked
        // components held): what every looping frame's delta adds, computed at bind
        Vector3 lapStart = Vector3(0, 0, 0);
        Vector3 lapEnd = Vector3(0, 0, 0);
        float lapStartHeading = 0.0f;
        float lapEndHeading = 0.0f;
        // additive reference pose (computed when an additive layer first plays it)
        bool hasReference = false;
        AdditiveReference referenceKind = AdditiveReference::FirstFrame;
        float referenceTime = 0.0f;
        uint8_t referenceFlags = 0;         // the Mirror (1) and Foot IK (2) it was sampled with
        Pose reference;

        float length() const { return clip ? clip->getLength() : 0.0f; }
        bool ready() const { return clip && bound; }
    };

    struct JASPERENGINE_API AnimatorStateRun{
        int state = -1;
        double time = 0.0;                  // normalised, unbounded (loops count up)
        double previous = 0.0;              // the time before this update's advance
        bool entered = false;               // entered during this update (events at its start fire)
        // entered through a transition (or as a default state) and its events from the start not
        // fired yet: they fire, from `start`, once it leads its layer (or every clip fires)
        bool startPending = false;
        double start = 0.0;
        float length = 0.0f;                // seconds of one cycle at speed 1 (the motion's weighted length)
        int variation = -1;                 // the state's Variations: the clip in play, -1 when none
        // an Each Loop pick in this update: the clip played before it, up to the loop at `tailTo`
        // (its tail plays out; the new clip starts there)
        int tailVariation = -1;
        double tailTo = 0.0;
    };

    struct JASPERENGINE_API AnimatorLayerRun{
        AnimatorStateRun current;
        AnimatorStateRun next;
        int transition = -1;                // the active transition, -1 when none
        float elapsed = 0.0f;
        float duration = 0.0f;
        bool snapshot = false;              // current is the frozen pose of an interrupted transition
        // the state a 0 s transition left in this update: its clip events of the step still fire
        // (the step's events first, then the state notes)
        AnimatorStateRun instantSource;
        float weight = 1.0f;
        float targetWeight = 1.0f;          // setLayerWeight with a fade: weight moves toward it
        float weightFadeSpeed = 0.0f;       // per second (0: no fade)
        Pose output;                        // this update's layer pose (a delta for additive layers)
        Pose snapshotPose;
        bool hasOutput = false;
        // weight 0 and nothing that needs the pose: `output` was not sampled (S77 R14). An
        // interruption before the next evaluation freezes what the layer would have shown, the
        // state as it was then: sampled into snapshotPose by the next evaluateLayer
        bool outputSkipped = false;
        bool snapshotPending = false;
        AnimatorStateRun skippedState;
        std::vector<float> mask;            // per bone (pose stride), null when the layer has no mask
        std::vector<float> channelMask;
        bool masked = false;
        float rootMask = 1.0f;              // the mask's Root body part
        // this update's root motion contribution (rig space) and the weight of the clips giving it
        Vector3 rootDelta = Vector3(0, 0, 0);
        float rootYaw = 0.0f;
        float rootWeight = 0.0f;
        // Mesh Space Rotation (docs/specs/mesh-space-rotation.md). The rig bones whose mask weight
        // differs from their parent's, parents first: from bind, for every masked layer above 0
        // whatever its blending or option (the editor's warning and coverage read them)
        std::vector<uint16_t> boundaryBones;
        int8_t meshSpaceOverride = -1;      // setLayerMeshSpaceRotation: -1 the controller's, else 0 / 1
        bool meshSpaceActive = false;       // the combine runs the pass (layerMeshSpaceApplies, scratch sized)
        // setMeshSpaceDebug: per boundary bone, its rig-space rotation after this layer's blend
        // and before the pass
        std::vector<Quaternion> meshSpaceUnpassed;
        uint64_t meshSpaceRecordedAt = 0;   // the evaluation that recorded it (0: none)
    };

    struct JASPERENGINE_API AnimatorMontageRun{
        enum class Phase : uint8_t { Waiting, BlendIn, Playing, BlendOut, Ended };
        std::string path;
        std::shared_ptr<const MontageDef> montage;
        int clip = -1;                      // index into AnimatorInstance::clips
        Phase phase = Phase::Waiting;
        float time = 0.0f;                  // seconds in the clip
        float previous = 0.0f;
        int section = 0;
        std::vector<std::string> nextOverride;      // per section: set-next-section (empty: the asset's)
        std::vector<bool> hasNextOverride;
        float rate = 1.0f;
        float weight = 0.0f;                // eased blend weight
        float blendElapsed = 0.0f;
        float blendDuration = 0.0f;
        float blendFrom = 0.0f;
        EaseType ease = EaseType::LINEAR;
        bool interrupted = false;
        bool startedThisUpdate = false;
        int layer = -1;
        Vector3 rootDelta = Vector3(0, 0, 0);
        float rootYaw = 0.0f;
    };

    // The resolved runtime of one IK constraint (parallel to AnimatorComponent::ik)
    struct JASPERENGINE_API AnimatorIKRun{
        int bones[16];
        int boneCount = 0;
        int pelvis = -1;
        float boneWeights[4] = {1, 1, 1, 1};
        // world-space inputs taken on the main thread before the wave
        bool hasTarget = false;
        Vector3 targetWorld = Vector3(0, 0, 0);
        bool hasTargetRotation = false;
        Quaternion targetRotationWorld;
        bool hasPole = false;
        Vector3 poleWorld = Vector3(0, 0, 0);
        // script overrides (setIKTarget / setIKWeight / setLookAt)
        bool scriptTarget = false;
        Vector3 scriptTargetWorld = Vector3(0, 0, 0);
        float scriptWeight = -1.0f;         // < 0: none
        // The outcome of the last solve, in world space, for scripts (isIKReached), get_animator
        // and debug overlays. Cleared while nothing solves (weight 0, disabled, culled).
        bool reached = false;
        float reachError = 0.0f;            // metres (anim::IKResult)
        float solvedWeight = 0.0f;          // the effective weight the solve ran with
        Vector3 solvedTargetWorld = Vector3(0, 0, 0); // what it aimed at: FootIK's spring target, FootLock's lock too
        // FootIK: last update's foot position (world, for the ray), the hit, the spring
        bool hasFoot = false;
        Vector3 footWorld = Vector3(0, 0, 0);
        bool hit = false;
        Vector3 hitPoint = Vector3(0, 0, 0);    // rig space
        Vector3 hitNormal = Vector3(0, 1, 0);   // rig space
        float offset = 0.0f;
        float offsetVelocity = 0.0f;
        // FootLock
        bool locked = false;
        Vector3 lockWorld = Vector3(0, 0, 0);
        float lockWeight = 0.0f;
        bool hadPrevious = false;
        Vector3 previousWorld = Vector3(0, 0, 0);   // FootLock: this update's animated foot (world)
        // FootIK and FootLock, for the debug readouts (S77 R36): whether the leg's own rule has the
        // foot in contact this update (Foot Lock's contact; Foot IK: on the ground with the
        // animated ankle at its planted height) and the animated foot's world velocity, m/s
        bool contact = false;
        Vector3 footVelocity = Vector3(0, 0, 0);
    };

    struct JASPERENGINE_API AnimatorStateNote{
        bool enter = true;
        int layer = 0;
        int state = -1;
    };

    struct JASPERENGINE_API AnimatorMontageNote{
        int montage = -1;                   // index into AnimatorInstance::montages
        bool interrupted = false;
    };

    // An event that fired (plain data, so the wave allocates nothing; AnimatorSystem builds the
    // AnimationEvent when it dispatches)
    struct JASPERENGINE_API AnimatorPendingEvent{
        int clip = -1;                      // clip slot (its clip's event `index`)
        int index = -1;
        int montage = -1;                   // a montage's own event: the montage and its `montageEvent`
        int montageEvent = -1;
        int state = -1;                     // the state that played it (-1: a montage)
        int layer = 0;
        double position = 0.0;              // where it was crossed (ordering within the layer)
    };

    // An audio cue that a clip crossed (S40 R4), fired by AnimatorSystem on the main thread
    struct JASPERENGINE_API AnimatorPendingCue{
        int clip = -1;                      // clip slot (its clip's cue `index`)
        int index = -1;
        int state = -1;                     // the state that played it (-1: a montage)
        int montage = -1;
        int layer = 0;
        double position = 0.0;              // where it was crossed on the clip's time line
        float fraction = 0.0f;              // where in the update's step (0..1): the start's place in the frame
        float speed = 1.0f;                 // the state's speed (or the montage's rate): follow_speed
    };

    // the voice of a state_exit cue (S40 R7): stopped when its state exits (or its montage ends)
    struct JASPERENGINE_API AnimatorCueVoice{
        int layer = 0;
        int state = -1;
        int montage = -1;
        uint32_t id = 0;
        uint32_t generation = 0;
        Entity source = NULL_ENTITY;
    };

    // What one update produced (read on the main thread after the wave)
    struct JASPERENGINE_API AnimatorOutput{
        std::vector<AnimatorPendingEvent> events;
        std::vector<AnimatorPendingCue> cues;
        std::vector<AnimatorStateNote> states;
        std::vector<AnimatorMontageNote> montages;
        bool hasRootMotion = false;
        Vector3 rootDeltaPosition = Vector3(0, 0, 0);   // rig space (the Animator entity's local space)
        float rootDeltaYaw = 0.0f;                      // radians about the rig's up (+y)
        float deltaTime = 0.0f;                         // the update's step, seconds (unscaled): rates
        bool sampled = false;                           // the pose was evaluated and written
    };

    // the main-thread inputs of one update
    struct JASPERENGINE_API AnimatorUpdateContext{
        float dt = 0.0f;
        bool sample = true;                 // false: culled (time, states, events, root motion only)
        Matrix4 rootWorld;                  // the Animator entity's world matrix (last frame)
        Matrix4 rootWorldInverse;
        Quaternion rootWorldRotation;
    };

    class JASPERENGINE_API AnimatorInstance{
    public:
        std::shared_ptr<const CompiledController> controller;
        std::string controllerPath;         // the component's controller path it was loaded for
        uint64_t controllerGeneration = 0;
        std::string controllerError;

        std::vector<float> parameters;
        std::vector<float> velocities;      // setFloat damping state
        // setFloatTarget: per parameter the value damped toward every update (dampTimes 0: none)
        std::vector<float> dampTargets;
        std::vector<float> dampTimes;
        // per parameter: a trigger a transition consumed this update (reset after every layer)
        std::vector<uint8_t> consumedTriggers;
        // per parameter: the seconds of Animator time a trigger set with a max age still waits
        // for a transition before it is reset (0: it waits until one takes it, Unity's latch;
        // TRIGGER_NEXT_UPDATE: only the next update's transitions may take it)
        std::vector<float> triggerAges;
        static constexpr float TRIGGER_NEXT_UPDATE = -1.0f;
        // setLayerWeight before a controller loaded: applied by the next setController, by layer
        // index (fade < 0: none was queued for that layer)
        struct PendingLayerWeight{
            float weight = 0.0f;
            float fade = -1.0f;
        };
        std::vector<PendingLayerWeight> pendingLayerWeights;
        std::vector<AnimatorLayerRun> layers;
        std::vector<AnimatorClipSlot> clips;            // controller slots, then montage clips
        size_t controllerClipCount = 0;
        std::vector<AnimatorMontageRun> montages;
        std::vector<AnimatorIKRun> ik;

        AnimatorRig rig;
        AnimatorRestMap rest;
        bool bound = false;
        uint64_t hierarchyRevision = 0;
        std::string modelPath;              // the Animator's model (retarget target sidecar)
        // the ModelComponents on or under the root at bind and the file each had loaded: a
        // pending load waits, another file rebinds
        std::vector<std::pair<Entity, std::string>> models;
        float rebindRetry = 0.0f;           // unresolved paths: retried at 4 Hz after hierarchy changes
        bool bindFailed = false;            // another Animator owns one of its entities
        uint64_t binds = 0;                 // bind() calls: a reader holding rig indices sees a rebind
        std::vector<uint64_t> maskGenerations;  // per layer: the mask's pool generation at bind
        RetargetTarget humanoid;            // the rig's humanoid (retargeting, slot names, root motion)
        std::vector<bool> writeMask;        // per bone: written to its entity (writeBones)
        std::string bindError;
        // names a call used that the controller lacks (warned once each)
        std::vector<std::string> warnedNames;
        std::vector<uint64_t> warnedKeys;   // warnOnce(key): the per-event warnings, no string built

        AnimatorOutput output;
        // the root motion of every update since the bind, in the rig frame the Animator had at
        // the bind (each delta turned by the yaw before it): debug readouts (S77 R36)
        Vector3 rootMotionTotal = Vector3(0, 0, 0);
        float rootMotionTotalYaw = 0.0f;                // radians
        // the root motion of the last update that advanced time, for the debug rates (m/s, deg/s):
        // an update with a zero step (a paused or held Play frame) keeps it, as it keeps the IK
        // runs' footVelocity, so a paused Animator reads the rates it had, not zero
        bool rateRootMotion = false;
        Vector3 rateRootDelta = Vector3(0, 0, 0);       // rig space
        float rateRootYaw = 0.0f;                       // radians
        float rateDeltaTime = 0.0f;                     // seconds (unscaled)
        // the values of the property rows that wait for the main thread (RigProperty::inWave
        // false), by rig channel: sized at bind, filled by the wave, applied by AnimatorSystem
        std::vector<float> deferredProperties;
        bool propertiesPending = false;
        // main thread (AnimatorSystem): the state_exit cues' voices
        std::vector<AnimatorCueVoice> cueVoices;
        float clock = 0.0f;                 // seconds the Animator ran (retry throttles)
        // a ragdoll gave the skins to the render system (AnimatorSystem::parkSkins)
        bool skinsParked = false;
        uint64_t evaluations = 0;
        // culled this frame (Cull Update Transforms or Cull Completely while unseen, Simulation
        // Culling): Spring Bones follow it
        bool culled = false;
        // Variations: the generator (splitmix64-seeded xorshift64*, as Sound Events'), its seed,
        // whether a script or tool set it (a rebind keeps it then), and each state's last pick
        // (sized only when the controller has variations)
        uint64_t randomSeed = 0;
        uint64_t randomState = 0;
        bool randomSeedSet = false;
        std::vector<int16_t> lastVariations;

        // restarts the Variations generator; user: set by a script or tool (kept over rebinds)
        void setRandomSeed(uint64_t seed, bool user = true);

        // ---- set up (main thread) ----

        // a new or changed controller: parameters to their defaults (values of parameters with the
        // same name and type are kept), layers from their default states (states whose path still
        // exists keep their time), clip slots rebuilt
        void setController(const std::shared_ptr<const CompiledController>& compiled, uint64_t generation,
                           const std::vector<AnimatorClipOverride>& overrides);
        // the clip slots' paths after `overrides` (a slot whose path changes drops its clip)
        void applyOverrides(const std::vector<AnimatorClipOverride>& overrides);
        // every path the rig must hold for the loaded clips, masks and IK of `component`
        void rigRequests(const AnimatorComponent& component, std::vector<std::string>& paths,
                         std::vector<std::pair<std::string, std::pair<ClipChannel, int>>>& channelPaths,
                         std::vector<RigPropertyRequest>* propertyPaths = nullptr) const;
        // builds the rig and binds every loaded clip, the masks and the IK constraints
        void bind(Scene* scene, Entity root, const AnimatorComponent& component,
                  const std::vector<std::shared_ptr<const AvatarMaskDef>>& masks);
        // a clip slot got (another) clip: bind it to the current rig (and its retargeting)
        void bindClip(size_t slot, const AnimatorComponent& component);
        // the bone of a path or humanoid slot name, -1 when none
        int resolveBone(const std::string& pathOrSlot) const;
        // the same, or the bone of a name no other bone of the rig has (the scripts' bone queries)
        int resolveBoneOrName(const std::string& bone) const;
        // up to `count` names resolveBoneOrName takes on this rig, nearest to `bone` first (its
        // spelling folded, a word of it, then the edit distance); the first names of the rig
        // (humanoid slots first) when none is near. For the unknown-bone warning: not per frame
        std::vector<std::string> nearestBoneNames(const std::string& bone, size_t count) const;

        // ---- control (main thread, between updates) ----

        int findParameter(const std::string& name) const;
        bool setFloat(const std::string& name, float value);
        bool setFloat(const std::string& name, float value, float dampTime, float deltaTime);
        // a Float parameter SmoothDamps toward `value` once per update until another set
        // (upstream's player setFloat(name, value, dampTime)); others are set at once
        bool setFloatTarget(const std::string& name, float value, float dampTime);
        bool setInteger(const std::string& name, int value);
        bool setBool(const std::string& name, bool value);
        bool setTrigger(const std::string& name);
        // a trigger no transition takes within `maxAge` seconds of Animator time is reset then;
        // maxAge 0: one the next update's transitions do not take is reset at its end (a one-frame
        // intent never fires later; owner decision 2026-12-08, #556: 0 was no limit); maxAge < 0
        // (or not finite): kept until one takes it, as setTrigger(name)
        bool setTrigger(const std::string& name, float maxAge);
        bool resetTrigger(const std::string& name);
        float getParameter(const std::string& name) const;     // 0 when unknown
        // the state at once (normalizedTime < 0: from its start, or kept when it is the current one)
        bool play(const std::string& state, int layer, float normalizedTime);
        // a transition to the state (duration in source-state lengths, or seconds when fixed)
        bool crossFade(const std::string& state, float duration, bool fixed, int layer, float offset);
        bool setLayerWeight(int layer, float weight);
        // weight reached linearly over `fade` seconds (<= 0: at once). Without a controller the
        // weight waits for the next setController (pendingLayerWeights); false for a layer the
        // loaded controller does not have
        bool setLayerWeight(int layer, float weight, float fade);
        // every layer back to its default state (transitions cancelled, montages stopped,
        // parameters kept): Unity's Animator enabled again (upstream's player stop() and enable)
        void restart();
        float getLayerWeight(int layer) const;
        int getLayerIndex(const std::string& name) const;

        // Mesh Space Rotation (docs/specs/mesh-space-rotation.md). The layer's option: the
        // runtime override, else the controller's (false for an unknown layer)
        bool layerMeshSpaceRotation(int layer) const;
        // a runtime override of this Animator only (the asset is not written); a new controller
        // (or the same one loaded again) clears it. Sizes the pass's scratch when it turns on.
        void setLayerMeshSpaceRotation(int layer, bool enabled);
        // the pass runs on the layer: an Override layer above 0 with the option and boundary bones
        bool layerMeshSpaceApplies(int layer) const;
        // the layer's boundary bones (rig bone indices, parents first); empty for layer 0, an
        // unmasked layer, an unknown layer or before the bind
        const std::vector<uint16_t>& layerBoundaryBones(int layer) const;
        // the editor's Compare: while set, no layer runs the pass (never saved)
        void setMeshSpaceBypass(bool bypass){ meshSpaceBypassed = bypass; }
        bool meshSpaceBypass() const { return meshSpaceBypassed; }
        // the Torso Direction gizmo: while set, every layer the pass runs on records its boundary
        // bones' rig-space rotations without the pass (layerMeshSpaceUnpassed); off costs one
        // branch per layer and update
        void setMeshSpaceDebug(bool debug);
        bool meshSpaceDebug() const { return meshSpaceDebugOn; }
        // per boundary bone of the layer, its rig-space rotation without the pass in the last
        // sampled update; null when that update did not record one
        const std::vector<Quaternion>* layerMeshSpaceUnpassed(int layer) const;
        // the bytes of the pass's scratch (0 until a layer the pass runs on is bound)
        size_t meshSpaceScratchBytes() const;

        // a montage (its asset loaded by the caller): blends in on its slot's layer; a montage
        // playing on that slot blends out (interrupted)
        bool playMontage(const std::string& path, const std::shared_ptr<const MontageDef>& montage, size_t clipSlot,
                         float rate, const std::string& section);
        // every playing montage (or those of `path`) blends out over `blendOut` (< 0: its own)
        void stopMontage(const std::string* path, float blendOut);
        bool isMontagePlaying() const;
        const AnimatorMontageRun* activeMontage() const;
        bool montageJumpToSection(const std::string& section);
        bool montageSetNextSection(const std::string& from, const std::string& to);
        // the clip slot of a montage clip path, added when new (the caller loads it)
        size_t montageClipSlot(const AnimatorAssetRef& ref);

        // ---- update (any thread: the system's wave) ----

        // advances the layers' state machines and the montages, collects events and root motion;
        // then, when context.sample, evaluates the pose (pose(), rigWorld()); the caller writes it
        void update(const AnimatorComponent& component, const AnimatorUpdateContext& context);
        // the final pose of the last evaluation (local) and its rig space
        const Pose& pose() const { return finalPose; }
        const std::vector<Affine>& rigWorld() const { return spaceWorld; }
        const std::vector<Vector3>& rigPositions() const { return spacePosition; }
        const std::vector<Quaternion>& rigRotations() const { return spaceRotation; }
        // a layer's own pose of the last evaluation (local, unmasked, before the combine; a delta
        // for an Additive layer): rig rest before its first evaluation
        const Pose& layerOutput(int layer) const;
        // the humanoid slot (pose::HumanBone) a rig bone is mapped to, -1 when none
        int humanoidSlotOf(int bone) const;

        // ---- queries ----

        struct StateInfo{
            int state = -1;
            std::string name;
            std::string fullPath;
            std::string tag;
            float normalizedTime = 0.0f;
            float length = 0.0f;
            bool loop = false;
            float speed = 1.0f;             // the state's speed times its speed parameter
            bool mirror = false;            // the state's humanoid playback flags (§12)
            bool footIK = false;
            int variation = -1;             // the Variations clip in play, -1 when none
            int variationCount = 0;
            std::string variationClip;      // its path
        };
        StateInfo currentState(int layer) const;
        StateInfo nextState(int layer) const;
        bool isInTransition(int layer) const;
        float transitionProgress(int layer) const;

        // nothing solves this frame (disabled, culled): no constraint reports a stale outcome;
        // velocities false keeps the feet's velocities (a zero step measures none)
        void clearIKResults(bool velocities = true);

        // true the first time a message is given (the caller logs it): one warning per name
        bool warnOnce(const std::string& message);
        // the same by a key (a hash the caller makes without allocating)
        bool warnOnce(uint64_t key);

        // The bytes of the Animator's runtime state (R20's 8 KB): the instance itself, its
        // parameters, layer, montage and IK runs and the outputs' buffers; not the rig, the poses,
        // the per-bone masks, the clip slots' bindings and cursors nor the humanoid (they grow
        // with the bones and the clips, and are what a pose costs, not the controller's state).
        size_t runtimeStateBytes() const;

    private:
        // scratch (sized at bind)
        Pose temp;
        Pose accumulate;
        Pose source;
        Pose destination;
        Pose montagePose;
        Pose finalPose;
        std::vector<MotionLeaf> leaves;
        std::vector<Affine> spaceWorld;
        std::vector<Vector3> spacePosition;
        std::vector<Quaternion> spaceRotation;
        std::vector<Vector3> spaceScale;
        // Mesh Space Rotation: the rig rotations under the layer and of its own pose, sized only
        // while some layer runs the pass
        std::vector<Quaternion> meshSpaceBelow;
        std::vector<Quaternion> meshSpaceLayer;
        bool meshSpaceBypassed = false;
        bool meshSpaceDebugOn = false;

        // every layer's meshSpaceActive and the scratch, after a bind or an override (main thread)
        void updateMeshSpace();
        void blendMeshSpace(AnimatorLayerRun& run, const float* mask, const float* channelMask);
        void resetLayer(size_t layer);
        void enterNode(size_t layer, TransitionTargetKind kind, int target, double offset, AnimatorStateRun& run, int depth);
        bool resolveExit(int machine, TransitionTargetKind& kind, int& target, int depth);
        bool conditionsHold(const CompiledTransition& transition) const;
        void consumeTriggers(const CompiledTransition& transition);
        bool exitTimeReached(const CompiledTransition& transition, const AnimatorStateRun& run) const;
        bool tryTransitions(size_t layer, uint32_t begin, uint32_t count, bool anyState, int stopAt, const AnimatorStateRun& from);
        void startTransition(size_t layer, int transition);
        void advanceLayer(size_t layer, float dt);
        float stateSpeed(int state) const;
        float motionLength(const CompiledMotion& motion);
        // the motion a run plays: its Variations clip, else the state's Motion
        CompiledMotion runMotion(const AnimatorStateRun& run) const;
        // its clip slot when it plays a clip, -1 otherwise (stateLoops' argument)
        int runClipSlot(const AnimatorStateRun& run) const;
        // a weighted pick of the run's state's Variations (none: -1), written to its parameter
        void pickVariation(AnimatorStateRun& run);
        double randomUniform();
        StateInfo stateInfo(const AnimatorStateRun& run) const;
        bool stateLoops(int state, int clipSlot) const;
        // a looping state plays the clip back and forth (forced ping_pong, or a ping-pong clip
        // under inherit / loop)
        bool statePingPong(int state, int clipSlot) const;
        void collectLayer(size_t layer, const AnimatorComponent& component);
        void collectLeaves(const AnimatorStateRun& run, bool next, float weight, bool leaderOnly, float& leaderWeight, int& leaderIndex);
        void advanceMontages(float dt, const AnimatorComponent& component);
        void evaluateLayer(size_t layer, const AnimatorComponent& component);
        void evaluateMotion(size_t layer, const AnimatorStateRun& run, Pose& out, const AnimatorComponent& component);
        void sampleSlot(size_t slot, float clipTime, Pose& out, bool additive, AdditiveReference reference, float referenceTime,
                        const AnimatorComponent& component, bool mirror = false, bool footIK = false);
        // the humanoid path of a retargeted slot at `clipTime` into `out` (holding the rest elsewhere)
        void sampleHumanoid(AnimatorClipSlot& slot, float clipTime, Pose& out, bool mirror, bool footIK, KeyCursor* cursors,
                            float stepFps = 0.0f) const;
        // the clip slot plays through the humanoid path: its source (null: a humanoid clip), false when it plays by path
        bool humanoidSource(const AnimatorClipSlot& slot, const AnimatorComponent& component,
                            std::shared_ptr<const RetargetSource>& source, std::string* error) const;
        void removeRootMotion(const AnimatorClipSlot& slot, Pose& out) const;
        // the slot's unbaked root motion leaves the pose: Apply Root Motion, or a clip with a
        // root_motion block (Unity discards it when Apply Root Motion is off, S94 F33) unless the
        // Animator keeps the drift it had before (legacyRootDrift)
        bool removesRootMotion(const AnimatorClipSlot& slot, const AnimatorComponent& component) const{
            return slot.rootBone >= 0 && (component.applyRootMotion || (slot.rootMotion.present && !component.legacyRootDrift));
        }
        // the root's basis (RootMotion.h) at `clipTime`, the body sampled when the slot reads it
        RootBasisSample rootBasisAt(const AnimatorClipSlot& slot, float clipTime) const;
        // rig-space positions of the humanoid slots in `pose`
        void bodyPoints(const Pose& pose, HumanBodyPoints& out) const;
        // P(t) with the baked components held at the start, h(t) the heading change since time 0
        void rootPoint(const AnimatorClipSlot& slot, float clipTime, Vector3& position, float& heading) const;
        bool rootSample(const AnimatorClipSlot& slot, float clipTime, Vector3& position, Quaternion& rotation) const;
        void rootDelta(const AnimatorClipSlot& slot, double from, double to, bool loops, bool pingPong, Vector3& delta, float& yaw) const;
        void applyMontages(size_t layer, Pose& out, const AnimatorComponent& component);
        bool layerNeedsPose(size_t layer) const;
        void freezeLayerOutput(AnimatorLayerRun& run);
        void runIK(const AnimatorComponent& component, const AnimatorUpdateContext& context);
        void fireEvents(int slot, ClipWrapMode wrap, double from, double to, bool includeStart, int state, int layer);
        struct LeafRun{
            int slot = -1;
            float weight = 0.0f;
            double from = 0.0, to = 0.0;    // unwrapped clip seconds
            bool loops = false, pingPong = false, includeStart = false;
            int state = -1;
            bool next = false;              // a leaf of the layer's next state (else its current)
            double pendingStart = -1.0;     // clip seconds of a start its events did not fire at yet (-1: none)
            // the new clip's part of a step that an Each Loop pick split: the index of the old
            // clip's leaf it continues (events with it, root motion added, not averaged)
            int continues = -1;
        };
        std::vector<LeafRun> leafRuns;
        std::vector<CrossedEvent> crossed;
        // Based Upon's body samples (rootBasisAt), on this instance's thread only
        mutable Pose basisPose;
        mutable RigClipCursors basisCursors;
    };

}

#endif //ANIMATOR_INSTANCE_H
