// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Spring Bones (docs/specs/skeleton-sharing-spring-bones-variations.md AC9-AC12): the kernel is
// deterministic, gives the same swing at any frame rate, sags under gravity and settles, holds its
// Angle Limit and stays out of its colliders, resets on a teleport; the system writes the bones
// after the drivers without drifting on bones no driver writes, gives the bones back while a
// Ragdoll simulates, while the Animator culls or when the Device Tier turns it off, patches the
// palette an Animator writes, and costs no allocation per frame once bound.

#include <gtest/gtest.h>

#include "AnimatorTestUtil.h"
#include "support/AllocationCounter.h"

#include "Scene.h"
#include "animation/SpringBones.h"
#include "component/AnimatorComponent.h"
#include "component/MeshComponent.h"
#include "component/ModelComponent.h"
#include "component/RagdollComponent.h"
#include "component/SpringBonesComponent.h"
#include "component/Transform.h"
#include "device/DeviceSettings.h"
#include "device/QualityResolver.h"
#include "object/SpringBones.h"
#include "subsystem/AnimatorSystem.h"
#include "subsystem/SpringBonesSystem.h"
#include "subsystem/TransformPropagation.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

namespace SpringBonesTest_cpp {

using namespace jasperengine;
using namespace jasperengine::anim;

namespace {

    constexpr float kSpringDegrees = 57.29577951f;

    // a straight chain of `bones` along +X, its root 1 m up
    SpringBonePose straightPose(size_t bones, float length = 0.2f){
        SpringBonePose pose;
        for (size_t b = 0; b < bones; b++){
            pose.localPosition.push_back(b == 0 ? Vector3(0.0f, 1.0f, 0.0f) : Vector3(length, 0.0f, 0.0f));
            pose.localRotation.push_back(Quaternion());
            pose.localScale.push_back(Vector3(1.0f, 1.0f, 1.0f));
        }
        return pose;
    }

    std::vector<int> straightParents(size_t bones){
        std::vector<int> parents;
        for (size_t b = 0; b < bones; b++) parents.push_back((int)b - 1);
        return parents;
    }

    SpringSettings loose(){
        SpringSettings settings;
        settings.stiffness = 0.05f;
        settings.damping = 0.2f;
        settings.drag = 0.4f;
        settings.angleLimit = 180.0f;
        settings.radius = 0.0f;
        return settings;
    }

    float maxDeflection(const SpringChainSim& sim){
        float most = 0.0f;
        for (size_t p = 1; p < sim.particleCount(); p++) most = std::max(most, sim.deflection(p));
        return most;
    }

    // a scene with Rig > Tail1 > Tail2 > Tail3 > Tail4 (Tail1 1 m up, the others 0.2 m along +X)
    struct SpringScene {
        Scene scene;
        Entity rig = NULL_ENTITY;
        std::vector<Entity> tail;

        SpringScene(){
            rig = node(NULL_ENTITY, "Rig", Vector3(0, 0, 0));
            Entity parent = rig;
            for (int i = 1; i <= 4; i++){
                parent = node(parent, "Tail" + std::to_string(i), i == 1 ? Vector3(0, 1, 0) : Vector3(0.2f, 0, 0));
                tail.push_back(parent);
            }
        }

        Entity node(Entity parent, const std::string& name, Vector3 position){
            Entity entity = scene.createEntity();
            scene.setEntityName(entity, name);
            Transform transform;
            transform.position = position;
            scene.addComponent<Transform>(entity, transform);
            if (parent != NULL_ENTITY) scene.addEntityChild(parent, entity, false);
            return entity;
        }

        SpringBonesComponent& springs(float stiffness = 0.05f, float damping = 0.2f){
            if (!scene.findComponent<SpringBonesComponent>(rig)) scene.addComponent<SpringBonesComponent>(rig, {});
            SpringBonesComponent& component = scene.getComponent<SpringBonesComponent>(rig);
            component.chains.clear();
            SpringBoneChain chain;
            chain.name = "Tail";
            chain.rootBone = "Tail1";
            chain.stiffness = stiffness;
            chain.damping = damping;
            chain.angleLimit = 180.0f;
            component.chains.push_back(chain);
            return component;
        }

        SpringBonesSystem& system(){ return *scene.getSystem<SpringBonesSystem>(); }
        void step(float dt, int count = 1){ for (int i = 0; i < count; i++) system().update(dt); }
        Quaternion rotation(size_t bone){ return scene.getComponent<Transform>(tail[bone]).rotation; }
        Vector3 tipWorld(){ return computeWorldPose(scene, tail[3]).position; }
    };

    float angleOf(const Quaternion& a, const Quaternion& b){
        const float dot = std::fabs(a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z);
        return 2.0f * std::acos(std::min(1.0f, dot)) * kSpringDegrees;
    }

}

TEST(SpringBones, KernelIsDeterministic){
    const float frames[] = {1.0f / 60.0f, 1.0f / 30.0f, 1.0f / 144.0f, 0.05f, 1.0f / 90.0f};
    auto run = [&](){
        SpringChainSim sim;
        sim.build(straightParents(5));
        SpringBonePose pose = straightPose(5);
        std::vector<SpringColliderWorld> colliders = {{Vector3(0.5f, 0.8f, 0.0f), Vector3(0.5f, 0.8f, 0.0f), 0.1f}};
        for (int i = 0; i < 300; i++){
            // the root sways, so the chain swings
            pose.localPosition[0] = Vector3(0.3f * std::sin((float)i * 0.1f), 1.0f, 0.0f);
            sim.setAnimated(pose);
            sim.advance(frames[i % 5], loose(), colliders, 1.0f, i == 50 ? Vector3(0, 0, 3) : Vector3(0, 0, 0));
        }
        return sim.display;
    };
    const std::vector<Vector3> a = run();
    const std::vector<Vector3> b = run();
    ASSERT_EQ(a.size(), b.size());
    for (size_t p = 0; p < a.size(); p++){
        EXPECT_EQ(a[p].x, b[p].x) << p;
        EXPECT_EQ(a[p].y, b[p].y) << p;
        EXPECT_EQ(a[p].z, b[p].z) << p;
    }
}

TEST(SpringBones, SubStepsMatchAcrossFrameRates){
    auto run = [](float fps){
        SpringChainSim sim;
        sim.build(straightParents(4));
        const SpringBonePose pose = straightPose(4);
        sim.setAnimated(pose);
        sim.advance(0.0f, loose(), {}, 1.0f, Vector3(0, 0, 0));
        const int frames = (int)std::lround(2.0 * fps);
        for (int i = 0; i < frames; i++){
            sim.setAnimated(pose);
            sim.advance(1.0f / fps, loose(), {}, 1.0f, i == 0 ? Vector3(0, 0, 2) : Vector3(0, 0, 0));
        }
        return sim.display;
    };
    const std::vector<Vector3> slow = run(30.0f);
    const std::vector<Vector3> fast = run(144.0f);
    for (size_t p = 1; p < slow.size(); p++){
        const float angle = std::acos(std::min(1.0f, std::max(-1.0f, (slow[p] - slow[0]).normalized().dotProduct((fast[p] - fast[0]).normalized())))) * kSpringDegrees;
        EXPECT_LT(angle, 1.0f) << "particle " << p << ": 30 and 144 fps end within a degree";
    }
}

TEST(SpringBones, GravitySagsAndSettles){
    SpringChainSim sim;
    sim.build(straightParents(4));
    const SpringBonePose pose = straightPose(4);
    float last = 0.0f;
    for (int i = 0; i < 60 * 10; i++){
        sim.setAnimated(pose);
        sim.advance(1.0f / 60.0f, loose(), {}, 1.0f, Vector3(0, 0, 0));
        if (i == 60 * 10 - 2) last = sim.display.back().y;
    }
    EXPECT_LT(sim.display.back().y, sim.animated.back().y - 0.01f) << "the tip hangs below the animated pose";
    EXPECT_NEAR(sim.display.back().y, last, 1e-4f) << "and stays there";
    // the bone lengths hold
    for (size_t p = 1; p < sim.particleCount(); p++){
        const size_t parent = (size_t)sim.particleParent[p];
        EXPECT_NEAR((sim.position[p] - sim.position[parent]).length(), (sim.animated[p] - sim.animated[parent]).length(), 1e-4f);
    }
}

TEST(SpringBones, AngleLimitHolds){
    SpringChainSim sim;
    sim.build(straightParents(4));
    const SpringBonePose pose = straightPose(4);
    SpringSettings settings = loose();
    settings.stiffness = 0.0f;
    settings.gravity = Vector3(0.0f, -30.0f, 0.0f);
    settings.angleLimit = 20.0f;
    float most = 0.0f;
    for (int i = 0; i < 240; i++){
        sim.setAnimated(pose);
        sim.advance(1.0f / 60.0f, settings, {}, 1.0f, Vector3(0, 0, 0));
        most = std::max(most, maxDeflection(sim));
    }
    EXPECT_LE(most, 20.01f);
    EXPECT_GT(most, 19.0f) << "the gravity takes the bones to the limit";
}

TEST(SpringBones, CollidersPushOut){
    SpringChainSim sim;
    sim.build(straightParents(4));
    const SpringBonePose pose = straightPose(4);
    SpringSettings settings = loose();
    settings.stiffness = 0.0f;
    settings.radius = 0.02f;
    // a sphere right under the chain's middle
    const std::vector<SpringColliderWorld> colliders = {{Vector3(0.4f, 0.85f, 0.0f), Vector3(0.4f, 0.85f, 0.0f), 0.1f}};
    for (int i = 0; i < 300; i++){
        sim.setAnimated(pose);
        sim.advance(1.0f / 60.0f, settings, colliders, 1.0f, Vector3(0, 0, 0));
        for (size_t p = 1; p < sim.particleCount(); p++){
            // the bone length wins over the push in the last round: within 3 mm of the surface
            EXPECT_GE((sim.position[p] - colliders[0].a).length(), 0.12f - 3e-3f) << "frame " << i << " particle " << p;
        }
    }
}

TEST(SpringBones, TeleportAndLongFramesReset){
    SpringChainSim sim;
    sim.build(straightParents(4));
    SpringBonePose pose = straightPose(4);
    for (int i = 0; i < 60; i++){
        sim.setAnimated(pose);
        sim.advance(1.0f / 60.0f, loose(), {}, 1.0f, Vector3(0, 0, 0));
    }
    ASSERT_GT(maxDeflection(sim), 1.0f);
    pose.localPosition[0] = Vector3(10.0f, 1.0f, 0.0f);
    sim.setAnimated(pose);
    EXPECT_EQ(sim.advance(1.0f / 60.0f, loose(), {}, 1.0f, Vector3(0, 0, 0)), 0) << "a teleport takes no step";
    EXPECT_LT(maxDeflection(sim), 1e-4f) << "the chain is back at the animated pose";
    for (int i = 0; i < 30; i++){
        sim.setAnimated(pose);
        sim.advance(1.0f / 60.0f, loose(), {}, 1.0f, Vector3(0, 0, 0));
    }
    ASSERT_GT(maxDeflection(sim), 0.1f);
    sim.setAnimated(pose);
    sim.advance(0.5f, loose(), {}, 1.0f, Vector3(0, 0, 0));
    EXPECT_LT(maxDeflection(sim), 1e-4f) << "a frame over 0.25 s resets";
}

TEST(SpringBones, PresetsAndChainRootsByName){
    SpringBoneChain chain;
    EXPECT_TRUE(applySpringPreset("Tail", chain));
    EXPECT_EQ(chain.stiffness, 0.2f);
    EXPECT_FALSE(applySpringPreset("noodle", chain));
    EXPECT_EQ(springPresetFor("Ponytail_01"), "hair");
    EXPECT_EQ(springPresetFor("TailBase"), "tail");
    EXPECT_EQ(springPresetFor("Skirt_F"), "cloth");
    EXPECT_EQ(springPresetFor("AntennaL"), "antenna");

    SpringScene s;
    const Entity hair = s.node(s.rig, "Hair_01", Vector3(0, 1.6f, 0));
    s.node(hair, "Hair_02", Vector3(0, -0.1f, 0));
    s.node(s.rig, "Rear", Vector3(0, 1, -0.1f));
    const std::vector<Entity> roots = findSpringChainRoots(&s.scene, s.rig);
    std::vector<std::string> names;
    for (Entity root : roots) names.push_back(s.scene.getEntityName(root));
    EXPECT_EQ(names, (std::vector<std::string>{"Tail1", "Hair_01"})) << "a chain's bones are not roots of their own; \"Rear\" is no ear";
}

TEST(SpringBonesSystem, WritesTheBonesAndKeepsTheirTarget){
    SpringScene s;
    s.springs();
    const Quaternion rest = s.rotation(0);
    s.step(1.0f / 60.0f, 300);
    const Quaternion at300 = s.rotation(0);
    EXPECT_GT(angleOf(at300, Quaternion()), 1.0f) << "the chain sags under gravity";
    EXPECT_LT(s.tipWorld().y, 1.0f - 0.01f);
    s.step(1.0f / 60.0f, 300);
    // no driver writes these bones: the spring's own output is never taken as the animated pose (D6)
    EXPECT_LT(angleOf(s.rotation(0), at300), 0.05f) << "no drift: the sag is the same 5 s later";
    EXPECT_EQ(s.scene.getComponent<Transform>(s.tail[0]).position, Vector3(0, 1, 0)) << "positions stay the animation's";

    // disabled: the bones show the animation again
    s.scene.getComponent<SpringBonesComponent>(s.rig).enabled = false;
    s.step(1.0f / 60.0f);
    for (size_t b = 0; b < 4; b++) EXPECT_LT(angleOf(s.rotation(b), rest), 1e-3f) << b;
}

TEST(SpringBonesSystem, PausesUnderRagdollCullingAndTheDeviceTier){
    SpringScene s;
    s.springs();
    s.step(1.0f / 60.0f, 60);
    ASSERT_GT(angleOf(s.rotation(0), Quaternion()), 1.0f);
    EXPECT_EQ(s.system().pausedReason(s.rig), "");

#ifdef JASPERENGINE_PHYSICS_3D
    RagdollComponent ragdoll;
    ragdoll.simulated = true;
    ragdoll.appliedState = 1;
    s.scene.addComponent<RagdollComponent>(s.rig, ragdoll);
    s.step(1.0f / 60.0f);
    EXPECT_NE(s.system().pausedReason(s.rig).find("Ragdoll"), std::string::npos);
    EXPECT_LT(angleOf(s.rotation(0), Quaternion()), 1e-3f) << "the ragdoll owns the bones";
    s.scene.removeComponent<RagdollComponent>(s.rig);
    s.step(1.0f / 60.0f);
    EXPECT_LT(angleOf(s.rotation(0), Quaternion()), 1e-3f) << "it starts again from the animated pose";
    s.step(1.0f / 60.0f, 60);
    ASSERT_GT(angleOf(s.rotation(0), Quaternion()), 1.0f);
#endif

    // an Animator above it that culls
    AnimatorComponent animator;
    animator.runtime = std::make_shared<AnimatorInstance>();
    animator.runtime->culled = true;
    s.scene.addComponent<AnimatorComponent>(s.rig, animator);
    s.step(1.0f / 60.0f);
    EXPECT_NE(s.system().pausedReason(s.rig).find("culls"), std::string::npos);
    EXPECT_LT(angleOf(s.rotation(0), Quaternion()), 1e-3f);
    s.scene.getComponent<AnimatorComponent>(s.rig).runtime->culled = false;
    s.step(1.0f / 60.0f, 60);
    ASSERT_GT(angleOf(s.rotation(0), Quaternion()), 1.0f);

    // a Device Tier that turns Spring Bones off
    QualityResolver::reset();
    DeviceSettings settings;
    for (auto& group : settings.tiers) group[(size_t)DeviceTier::Low].set(DeviceOverride::SpringBones, 0.0f);
    QualityResolver::setSettings(settings);
    QualityResolver::setTier(DeviceTier::Low);
    s.step(1.0f / 60.0f);
    EXPECT_NE(s.system().pausedReason(s.rig).find("Device Tier"), std::string::npos);
    EXPECT_LT(angleOf(s.rotation(0), Quaternion()), 1e-3f);
    QualityResolver::setTier(DeviceTier::High);
    s.step(1.0f / 60.0f, 60);
    EXPECT_GT(angleOf(s.rotation(0), Quaternion()), 1.0f) << "on again on another tier";
    QualityResolver::reset();
}

TEST(SpringBonesSystem, LuaHandleImpulseAndReset){
    SpringScene s;
    s.springs(0.3f, 0.3f);
    SpringBones handle(&s.scene, s.rig);
    EXPECT_EQ(handle.getChainCount(), 1);
    EXPECT_EQ(handle.findChain("Tail"), 0);
    SpringBoneChain chain = handle.getChain(0);
    chain.gravity = Vector3(0, 0, 0);
    chain.stiffness = 7.0f;
    handle.setChain(0, chain);
    EXPECT_EQ(handle.getChain(0).stiffness, 1.0f) << "clamped";
    chain.stiffness = 0.3f;
    handle.setChain(0, chain);
    s.step(1.0f / 60.0f, 10);
    EXPECT_LT(angleOf(s.rotation(1), Quaternion()), 1e-3f) << "no gravity, no motion: at rest";
    handle.addImpulse(Vector3(0, 0, 3));
    s.step(1.0f / 60.0f, 6);
    EXPECT_GT(std::fabs(s.tipWorld().z), 0.01f) << "the impulse swings it";
    handle.reset();
    s.step(1.0f / 60.0f);
    EXPECT_LT(std::fabs(s.tipWorld().z), 1e-4f) << "reset: back at the animated pose";
}

TEST(SpringBonesSystem, OfflineSimulationReportsDeflectionAndSettling){
    SpringScene s;
    SpringBonesComponent& springs = s.springs(0.2f, 0.4f);
    springs.chains[0].gravity = Vector3(0, 0, 0);
    std::vector<SpringChainReport> reports = simulateSpringBones(&s.scene, s.rig, springs, 3.0f, Vector3(0, 0, 2));
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_TRUE(reports[0].found);
    EXPECT_EQ(reports[0].bones, 4);
    EXPECT_GT(reports[0].maxDeflection, 1.0f);
    EXPECT_TRUE(reports[0].settled);
    EXPECT_GE(reports[0].settleSeconds, 0.0f);
    EXPECT_LT(reports[0].settleSeconds, 3.0f);
    EXPECT_LT(angleOf(s.rotation(1), Quaternion()), 1e-6f) << "the scene is unchanged";

    // no damping, no stiffness: it swings on
    springs.chains[0].stiffness = 0.0f;
    springs.chains[0].damping = 0.0f;
    springs.chains[0].gravity = Vector3(0, -9.81f, 0);
    reports = simulateSpringBones(&s.scene, s.rig, springs, 3.0f, Vector3(0, 0, 0));
    EXPECT_FALSE(reports[0].settled);
    EXPECT_LT(reports[0].settleSeconds, 0.0f);

    springs.chains[0].rootBone = "Nope";
    reports = simulateSpringBones(&s.scene, s.rig, springs, 1.0f, Vector3(0, 0, 0));
    EXPECT_FALSE(reports[0].found);
}

// R38 (review F8): in Play the bones hold the spring's own turn; the offline simulation starts from
// what the drivers left (lastAnimated), so its end matches the live chain's sag
TEST(SpringBonesSystem, OfflineSimulationInPlayStartsFromTheAnimatedPose){
    SpringScene s;
    SpringBonesComponent& springs = s.springs(0.02f, 0.3f);
    springs.chains[0].gravity = Vector3(0, -30.0f, 0);
    s.step(1.0f / 60.0f, 600);
    const SpringChainSim& live = springs.runtime->chains[0].sim;
    float sag = 0.0f;
    for (size_t p = 1; p < live.particleCount(); p++) sag = std::max(sag, live.deflection(p));
    ASSERT_GT(sag, 20.0f) << "a deep sag";
    const std::vector<SpringChainReport> reports = simulateSpringBones(&s.scene, s.rig, springs, 10.0f, Vector3(0, 0, 0));
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_NEAR(reports[0].finalDeflection, sag, 1.0f) << "measured from the animated pose, not from the sagged one";
}

// R22, D5: a skin whose palette an Animator writes shows the spring on its simulated joints
TEST(SpringBonesSystem, PatchesThePaletteAnAnimatorWrites){
    SpringScene s;
    s.springs();
    const Entity meshEntity = s.node(s.rig, "Body", Vector3(0, 0, 0));
    MeshComponent mesh;
    mesh.bonesMatrix.resize(4);
    s.scene.addComponent<MeshComponent>(meshEntity, mesh);
    ModelComponent model;
    model.needUpdateModel = false;
    ModelSkinBinding binding;
    binding.mesh = meshEntity;
    for (size_t b = 0; b < 4; b++){
        binding.joints.push_back(s.tail[b]);
        binding.inverseBindMatrices.push_back(computeWorldPose(s.scene, s.tail[b]).modelMatrix.inverse());
    }
    binding.animatorDriven = true;
    model.skinBindings.push_back(binding);
    s.scene.addComponent<ModelComponent>(s.rig, model);
    s.step(1.0f / 60.0f, 120);
    const MeshComponent& after = s.scene.getComponent<MeshComponent>(meshEntity);
    const Matrix4 expected = computeWorldPose(s.scene, meshEntity).modelMatrix.inverse() * computeWorldPose(s.scene, s.tail[3]).modelMatrix *
                             binding.inverseBindMatrices[3];
    for (int c = 0; c < 4; c++){
        for (int r = 0; r < 4; r++) EXPECT_NEAR(after.bonesMatrix[3][c][r], expected[c][r], 1e-4f) << c << "," << r;
    }
    EXPECT_GT(std::fabs(after.bonesMatrix[3][3][1]), 0.0f) << "the tip's joint moved with the sag";
}

TEST(SpringBonesBench, ThirtyBonesNoAllocation){
    SpringScene s;
    SpringBonesComponent& springs = s.springs();
    // 30 bones: the tail and five more chains of five
    for (int c = 0; c < 5; c++){
        Entity parent = s.node(s.rig, "Hair" + std::to_string(c) + "_0", Vector3(0.1f * (float)c, 1.7f, 0));
        for (int b = 1; b < 5; b++) parent = s.node(parent, "Hair" + std::to_string(c) + "_" + std::to_string(b), Vector3(0, -0.08f, 0));
        SpringBoneChain chain;
        chain.name = "Hair" + std::to_string(c);
        chain.rootBone = "Hair" + std::to_string(c) + "_0";
        springs.chains.push_back(chain);
    }
    for (int k = 0; k < 4; k++){
        SpringBoneCollider collider;
        collider.shape = k % 2 ? SpringColliderShape::CAPSULE : SpringColliderShape::SPHERE;
        collider.offset = Vector3(0.1f * (float)k, 1.5f, 0.05f);
        springs.colliders.push_back(collider);
    }
    s.step(1.0f / 60.0f, 5);
    int bones = 0;
    for (const SpringChainRuntime& chain : springs.runtime->chains) bones += (int)chain.bones.size();
    EXPECT_GE(bones, 24);
    const int frames = 600;
    uint64_t allocations = 0;
    const auto start = std::chrono::steady_clock::now();
    {
        testsupport::ThreadAllocationCount scope;
        s.step(1.0f / 60.0f, frames);
        allocations = scope.count();
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    EXPECT_EQ(allocations, 0u) << "no allocation per frame once bound";
    const double perBoneStep = seconds / (double)frames / (double)bones * 1e6;
    std::printf("[bench] SpringBones: %d bones, 4 colliders, %.3f us per bone per step, %.3f ms per frame\n", bones, perBoneStep,
                seconds / frames * 1e3);
    if (testsupport::perfSlack() > 0.0) {
        EXPECT_LT(perBoneStep, 2.0 * testsupport::perfSlack());
    }
}

} // namespace SpringBonesTest_cpp
