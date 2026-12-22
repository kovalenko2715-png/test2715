// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/skeleton-sharing-spring-bones-variations.md Part B, D4-D7)
// - Purpose: the Spring Bones kernel. A chain is its root bone and every bone under it; each
//   bone's head is a Verlet particle (the root's is pinned to the animation), and a leaf bone gets
//   a tip particle one parent-to-leaf length further. Each fixed step (SPRING_STEP) the particles
//   are carried with the root (1 - drag), damped, pulled by gravity and back toward the animated
//   pose (stiffness), held at their bone length, inside the Angle Limit cone and out of the
//   colliders. The bones then turn so each aims at its first child's particle; positions and
//   scale stay the animation's.
// - Pure: SpringChainSim works on plain arrays (no scene), so SpringBonesSystem and the MCP
//   simulation share it. The same frame times and animated poses give the same bones bit for bit.
// - Thread-safety: plain values; the system runs on the main thread.

#ifndef SPRING_BONES_H
#define SPRING_BONES_H

#include "Export.h"
#include "ecs/Entity.h"
#include "math/Matrix4.h"
#include "math/Quaternion.h"
#include "math/Vector3.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine{
    class Scene;
    struct SpringBoneChain;
    struct SpringBoneCollider;
    struct SpringBonesComponent;
}

namespace jasperengine::anim{

    constexpr float SPRING_STEP = 1.0f / 60.0f;     // seconds per sub-step
    constexpr int SPRING_MAX_STEPS = 4;             // per frame; the rest of a long frame is dropped
    constexpr float SPRING_MAX_FRAME = 0.25f;       // a longer frame resets the chains

    struct JASPERENGINE_API SpringSettings{
        float stiffness = 0.1f;
        float damping = 0.2f;
        Vector3 gravity = Vector3(0.0f, -9.81f, 0.0f);
        float drag = 0.4f;
        float angleLimit = 60.0f;   // degrees
        float radius = 0.02f;
    };
    // the chain's settings, clamped to their ranges (non-finite: the default)
    JASPERENGINE_API SpringSettings springSettingsOf(const SpringBoneChain& chain);

    // a collider in world space: a sphere when a == b
    struct JASPERENGINE_API SpringColliderWorld{
        Vector3 a;
        Vector3 b;
        float radius = 0.0f;
    };

    // a chain's bones this frame: local TRS as the drivers left them, and the world pose of the
    // root's parent
    struct JASPERENGINE_API SpringBonePose{
        std::vector<Vector3> localPosition;
        std::vector<Quaternion> localRotation;
        std::vector<Vector3> localScale;
        Vector3 parentPosition = Vector3(0.0f, 0.0f, 0.0f);
        Quaternion parentRotation;
        Vector3 parentScale = Vector3(1.0f, 1.0f, 1.0f);
    };

    struct JASPERENGINE_API SpringChainSim{
        // topology (build)
        std::vector<int> boneParent;        // per bone: its parent bone in the chain, -1 the root
        std::vector<int> particleParent;    // per particle: the particle it hangs from, -1 the root's
        std::vector<int> particleBone;      // per particle: the bone whose head it is, -1 a tip
        std::vector<int> tipOf;             // per particle: the leaf bone a tip continues, -1 a head
        std::vector<int> aimOf;             // per bone: the particle it turns toward, -1 none
        // state
        std::vector<Vector3> position;
        std::vector<Vector3> previous;
        std::vector<Vector3> stepStart;     // the positions before the last step (display blend)
        float accumulator = 0.0f;
        bool fresh = true;                  // resets from the animated pose at the next advance
        Vector3 lastRoot = Vector3(0.0f, 0.0f, 0.0f);
        // per frame
        std::vector<Vector3> animated;      // the particles' animated world positions
        std::vector<Vector3> display;       // blended between the last two steps
        std::vector<Vector3> boneWorldPosition;     // animated, per bone
        std::vector<Quaternion> boneWorldRotation;
        std::vector<Vector3> boneWorldScale;
        // solve's scratch (sized by build: no allocation per frame)
        mutable std::vector<Vector3> solvedPosition;
        mutable std::vector<Quaternion> solvedRotation;
        mutable std::vector<Vector3> solvedScale;

        // bones parents first (boneParent[i] < i); a leaf bone gets a tip when tipLength says so
        void build(const std::vector<int>& parents);
        size_t boneCount() const { return boneParent.size(); }
        size_t particleCount() const { return particleParent.size(); }

        // the animated world pose of every bone and particle from `pose`
        void setAnimated(const SpringBonePose& pose);
        // back to the animated pose, at rest
        void reset();
        // one frame: dt clamped, fixed sub-steps, the display blend; a teleport or a long frame
        // resets. `impulse` (m/s) is added to every free particle before the steps. Returns the
        // steps taken.
        int advance(float dt, const SpringSettings& settings, const std::vector<SpringColliderWorld>& colliders, float teleportDistance,
                    const Vector3& impulse);
        void step(const SpringSettings& settings, const std::vector<SpringColliderWorld>& colliders);
        // the bones turned toward the display particles: their local rotations and world matrices
        void solve(const SpringBonePose& pose, std::vector<Quaternion>& localRotation, std::vector<Matrix4>& world) const;
        // degrees between a particle's displayed and animated direction from its parent (0 for the root)
        float deflection(size_t particle) const;
    };

    // a chain bound to its bones (SpringBonesSystem)
    struct JASPERENGINE_API SpringChainRuntime{
        bool valid = false;                 // its root bone was found
        bool active = false;                // simulated last frame (its bones hold the spring's rotations)
        std::vector<Entity> bones;
        std::vector<int> parents;
        Entity rootParent = NULL_ENTITY;    // the root bone's parent at bind
        SpringChainSim sim;
        SpringBonePose pose;
        // what the spring wrote last and the rotation the drivers left before it (D6)
        std::vector<Quaternion> lastWritten;
        std::vector<Quaternion> lastAnimated;
        std::vector<uint8_t> wrote;
        std::vector<Quaternion> localOut;
        std::vector<Matrix4> worldOut;
    };

    // a skin joint an Animator writes the palette of, on a simulated bone
    struct JASPERENGINE_API SpringSkinPatch{
        Entity model = NULL_ENTITY;
        uint32_t binding = 0;
        uint32_t joint = 0;
        uint32_t chain = 0;
        uint32_t bone = 0;
    };

    struct JASPERENGINE_API SpringBonesRuntime{
        std::vector<SpringChainRuntime> chains;
        std::vector<std::string> boundRoots;    // the chains' root names bound
        uint64_t hierarchy = 0;
        uint64_t names = 0;                     // the scene's nameRevision at bind
        uint64_t wear = 0;                      // Scene::getRigInputsRevision at bind (outfits' joints)
        std::vector<SpringColliderWorld> colliders;
        std::vector<std::string> boundColliderBones;    // the colliders' bone names bound
        std::vector<Entity> colliderBones;              // and their GameObjects (NULL_ENTITY: not found)
        std::vector<SpringSkinPatch> patches;
        bool active = false;
        bool writes = true;                     // on (component and tier) when the Animators bound
    };

    // the result of an offline simulation of one chain (sample_animation_pose's simulate_seconds)
    struct JASPERENGINE_API SpringChainReport{
        std::string name;
        std::string root;
        int bones = 0;
        bool found = false;
        float maxDeflection = 0.0f;         // degrees, over the bones and the time
        float finalDeflection = 0.0f;
        bool atLimit = false;               // a bone reached its Angle Limit
        bool settled = false;               // within 0.5 degrees of its end for the last 0.25 s
        float settleSeconds = -1.0f;        // from when it stayed so (-1: not settled)
    };
    // simulates the component's chains from the scene's current bone Transforms (held still) for
    // `seconds` at SPRING_STEP after an impulse (m/s); changes nothing in the scene
    JASPERENGINE_API std::vector<SpringChainReport> simulateSpringBones(Scene* scene, Entity owner, const SpringBonesComponent& springs,
                                                                        float seconds, const Vector3& impulse);

    // the GameObject named `name` on or under `owner` (depth first, the nearest first); NULL_ENTITY
    JASPERENGINE_API Entity findSpringBone(Scene* scene, Entity owner, const std::string& name);
    // the chain's bones, parents first (its root and everything under it), and their parents
    JASPERENGINE_API bool springChainBones(Scene* scene, Entity owner, const SpringBoneChain& chain, std::vector<Entity>& bones,
                                           std::vector<int>& parents);
    // a collider in world space (its bone, else the owner)
    JASPERENGINE_API bool springColliderWorld(Scene* scene, Entity owner, const SpringBoneCollider& collider, SpringColliderWorld& out);
    // the same on its bone already found (no search, no allocation)
    JASPERENGINE_API bool springColliderWorldOn(Scene* scene, Entity bone, const SpringBoneCollider& collider, SpringColliderWorld& out);

    // the named presets (Hair, Tail, Cloth, Antenna): false when unknown (case-insensitive)
    JASPERENGINE_API bool applySpringPreset(const std::string& preset, SpringBoneChain& chain);
    JASPERENGINE_API const std::vector<std::string>& springPresetNames();
    // the preset a bone's name suggests: tail, antenna, cloth (skirt, cape, cloth), else hair
    JASPERENGINE_API std::string springPresetFor(const std::string& boneName);
    // a chain on that bone (named after it) with `preset` (empty: the one its name suggests)
    JASPERENGINE_API SpringBoneChain springChainFor(const std::string& boneName, const std::string& preset);
    // the chain roots found by name under `owner` (hair, ponytail, tail, ear, skirt, cape, cloth,
    // antenna, braid, tassel: the bone matches and its parent does not)
    JASPERENGINE_API std::vector<Entity> findSpringChainRoots(Scene* scene, Entity owner);

    // the entities every chain of a Spring Bones moves (an Animator writes them in Write Bones
    // Exposed), their ancestors up to `owner` included
    JASPERENGINE_API void springWrittenEntities(Scene* scene, Entity owner, const SpringBonesComponent& springs, std::vector<Entity>& out);

}

#endif // SPRING_BONES_H
