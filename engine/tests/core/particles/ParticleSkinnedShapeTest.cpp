// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Skinned Mesh Renderer shape and Follow Bone (docs/specs/particle-limits-paths-skinned-shape.md
// R12-R17, AC8-AC12): births on the posed surface with at most 3 vertices skinned each, the bone
// each particle is born on, the particles moving with it, Simulated only, deterministic; and a
// scene's skinned Mesh as the target.

#include "ParticleTestUtil.h"

#include "Scene.h"
#include "component/MeshComponent.h"
#include "component/Transform.h"
#include "object/ParticleSystem.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/ParticleSubsystem.h"
#include "util/Angle.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace ParticleSkinnedShapeTest_cpp {

using namespace particletest;

namespace {

    // a unit quad in z = 0 (x, y in [0, 1]): its x = 0 edge on joint 0, its x = 1 edge on joint 1
    SkinnedEmitSource quad(){
        SkinnedEmitSource s;
        const float corners[4][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
        for (const auto& c : corners){
            s.positions.insert(s.positions.end(), {c[0], c[1], 0.0f});
            s.normals.insert(s.normals.end(), {0.0f, 0.0f, 1.0f});
            const int32_t joint = c[0] > 0.5f ? 1 : 0;
            s.boneIds.insert(s.boneIds.end(), {joint, 0, 0, 0});
            s.boneWeights.insert(s.boneWeights.end(), {1.0f, 0.0f, 0.0f, 0.0f});
        }
        s.triangles = {0, 1, 2, 1, 3, 2};
        s.computeAreas();
        return s;
    }

    void translation(float out[12], float x, float y, float z){
        const float m[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, x, y, z};
        std::memcpy(out, m, sizeof(m));
    }

    // births on the skinned shape, standing still and long lived, in world space
    ParticleEffectDocument skinned(ShapeEmitFrom from = ShapeEmitFrom::Triangle, bool followBone = false, float strength = 1.0f){
        ParticleEffectDocument d;
        d.tickRate = 30;
        d.looping = true;
        d.simulationSpace = SimulationSpace::World;
        d.maxParticles = 1000;
        d.main.startLifetime = MinMaxCurve(100.0f);
        d.main.startSpeed = MinMaxCurve(0.0f);
        d.emission.rateOverTime = MinMaxCurve(0.0f);
        Burst burst;
        burst.count = MinMaxCurve(200.0f);
        d.emission.bursts = {burst};
        d.shape.shape = ShapeType::SkinnedMeshRenderer;
        d.shape.emitFrom = from;
        d.shape.followBone = followBone;
        d.shape.followBoneStrength = strength;
        return d;
    }

    // the input a host hands in: the quad with joint 1 moved by (0, 0, lift)
    struct Pose {
        SkinnedEmitSource source = quad();
        float joints[2][12];
        SkinnedEmitInput input;
        explicit Pose(float lift){
            translation(joints[0], 0, 0, 0);
            set(lift);
            input.source = &source;
            input.joints = joints;
            input.jointCount = 2;
        }
        void set(float lift){ translation(joints[1], 0, 0, lift); }
    };

}

TEST(ParticleSkinnedShapeTest, BirthsLandOnThePosedSurface){
    Pose pose(2.0f);
    Sim sim(skinned(), 11);
    sim.input.gravity[1] = 0.0f;
    sim.input.skin = &pose.input;
    sim.ticks(1);
    ASSERT_EQ(sim.count(), 200u);
    bool farSide = false;
    for (uint32_t i = 0; i < sim.count(); i++){
        const float x = sim.ch(ChPosX, i), y = sim.ch(ChPosY, i), z = sim.ch(ChPosZ, i);
        // joint 1 lifts the x = 1 edge by 2: the posed quad is the plane z = 2x
        EXPECT_NEAR(z, 2.0f * x, 1.0e-4f) << "particle " << i;
        EXPECT_GE(x, -1.0e-5f);
        EXPECT_LE(x, 1.0f + 1.0e-5f);
        EXPECT_GE(y, -1.0e-5f);
        EXPECT_LE(y, 1.0f + 1.0e-5f);
        farSide = farSide || z > 1.5f;
        // leaving along the skinned normal: startSpeed 0, so the direction is what SpawnShape left
    }
    EXPECT_TRUE(farSide) << "births cover the lifted half";
    // R20: a birth skins its triangle's 3 vertices, whatever the mesh
    EXPECT_EQ(sim.runtime.skinnedVertexCount(), 3u * 200u);
}

TEST(ParticleSkinnedShapeTest, VertexModeLandsOnPosedVertices){
    Pose pose(2.0f);
    Sim sim(skinned(ShapeEmitFrom::Vertex), 11);
    sim.input.gravity[1] = 0.0f;
    sim.input.skin = &pose.input;
    sim.ticks(1);
    ASSERT_EQ(sim.count(), 200u);
    for (uint32_t i = 0; i < sim.count(); i++){
        const float x = sim.ch(ChPosX, i), y = sim.ch(ChPosY, i), z = sim.ch(ChPosZ, i);
        const bool corner = (std::fabs(x) < 1.0e-5f || std::fabs(x - 1.0f) < 1.0e-5f) && (std::fabs(y) < 1.0e-5f || std::fabs(y - 1.0f) < 1.0e-5f);
        EXPECT_TRUE(corner) << "particle " << i << " at " << x << ", " << y;
        EXPECT_NEAR(z, 2.0f * x, 1.0e-5f);
    }
    EXPECT_EQ(sim.runtime.skinnedVertexCount(), 200u);
}

TEST(ParticleSkinnedShapeTest, FollowBoneMovesWithTheBirthBone){
    for (float strength : {1.0f, 0.5f}){
        Pose pose(0.0f);
        Sim sim(skinned(ShapeEmitFrom::Triangle, true, strength), 13);
        sim.input.gravity[1] = 0.0f;
        sim.input.skin = &pose.input;
        sim.ticks(2);
        ASSERT_EQ(sim.count(), 200u);
        std::vector<float> before(sim.count());
        for (uint32_t i = 0; i < sim.count(); i++) before[i] = sim.ch(ChPosZ, i);
        // joint 1 rises by 1: the particles born on it rise by Strength, the others stay
        pose.set(1.0f);
        sim.ticks(1);
        uint32_t onJoint1 = 0;
        for (uint32_t i = 0; i < sim.count(); i++){
            const uint32_t bone = sim.chu(ChBone, i);
            ASSERT_LT(bone, 2u);
            // the dominant joint is the one the point is nearest in weight: x past the middle
            const float x = sim.ch(ChPosX, i);
            if (std::fabs(x - 0.5f) > 1.0e-3f){
                EXPECT_EQ(bone, x > 0.5f ? 1u : 0u) << "particle " << i << " at x " << x;
            }
            EXPECT_NEAR(sim.ch(ChPosZ, i) - before[i], bone == 1 ? strength : 0.0f, 1.0e-4f) << "particle " << i;
            onJoint1 += bone == 1 ? 1u : 0u;
        }
        EXPECT_GT(onJoint1, 50u);
        EXPECT_LT(onJoint1, 150u);
    }
}

TEST(ParticleSkinnedShapeTest, FollowBoneSurvivesATargetChangeOrLoss){
    Pose pose(0.0f);
    Sim sim(skinned(ShapeEmitFrom::Triangle, true), 13);
    sim.input.gravity[1] = 0.0f;
    sim.input.skin = &pose.input;
    sim.ticks(2);
    ASSERT_EQ(sim.count(), 200u);
    std::vector<float> before(sim.count());
    for (uint32_t i = 0; i < sim.count(); i++) before[i] = sim.ch(ChPosZ, i);
    // another character with as many joints, its joint 1 elsewhere: nothing jumps (R15)
    Pose other(5.0f);
    sim.input.skin = &other.input;
    sim.ticks(1);
    for (uint32_t i = 0; i < sim.count(); i++) EXPECT_NEAR(sim.ch(ChPosZ, i), before[i], 1.0e-5f) << "particle " << i;
    // the target gone (destroyed, unbound): the particles stay where they are
    sim.input.skin = nullptr;
    sim.ticks(2);
    for (uint32_t i = 0; i < sim.count(); i++) EXPECT_NEAR(sim.ch(ChPosZ, i), before[i], 1.0e-5f) << "particle " << i;
}

TEST(ParticleSkinnedShapeTest, AWeightlessPointFollowsNoBone){
    // a quad without weights moves with the mesh only: its births follow no joint (never joint 0)
    Pose pose(0.0f);
    std::fill(pose.source.boneWeights.begin(), pose.source.boneWeights.end(), 0.0f);
    Sim sim(skinned(ShapeEmitFrom::Triangle, true), 13);
    sim.input.gravity[1] = 0.0f;
    sim.input.skin = &pose.input;
    sim.ticks(1);
    ASSERT_EQ(sim.count(), 200u);
    for (uint32_t i = 0; i < sim.count(); i++) EXPECT_EQ(sim.chu(ChBone, i), 0xffffffffu) << "particle " << i;
}

TEST(ParticleSkinnedShapeTest, FollowBoneOverLifetime){
    // Over Lifetime 0 at birth to 1 at death of a 1 s life: at half its life a particle takes half the motion
    ParticleEffectDocument d = skinned(ShapeEmitFrom::Triangle, true, 1.0f);
    d.main.startLifetime = MinMaxCurve(1.0f);
    d.shape.followBoneOverLifetime = MinMaxCurve::fromCurve(Curve::linear(0.0f, 1.0f));
    Pose pose(0.0f);
    Sim sim(d, 13);
    sim.input.gravity[1] = 0.0f;
    sim.input.skin = &pose.input;
    sim.ticks(15);
    ASSERT_EQ(sim.count(), 200u);
    std::vector<float> before(sim.count());
    for (uint32_t i = 0; i < sim.count(); i++) before[i] = sim.ch(ChPosZ, i);
    pose.set(1.0f);
    sim.ticks(1);
    for (uint32_t i = 0; i < sim.count(); i++){
        if (sim.chu(ChBone, i) != 1u) continue;
        const float normalizedAge = sim.ch(ChAge, i) * sim.ch(ChInvLife, i);
        EXPECT_NEAR(sim.ch(ChPosZ, i) - before[i], normalizedAge, 1.0e-3f) << "particle " << i;
    }
}

TEST(ParticleSkinnedShapeTest, NoFollowBoneNoChannel){
    // a skinned shape without Follow Bone keeps no bone per particle and moves none (R19)
    std::shared_ptr<const CompiledEffect> effect = compileOrFail(skinned());
    EXPECT_TRUE(effect->program.skinnedShape);
    EXPECT_FALSE(effect->program.followBone);
    EXPECT_FALSE(effect->program.has(ChBone));
    std::shared_ptr<const CompiledEffect> follow = compileOrFail(skinned(ShapeEmitFrom::Triangle, true));
    EXPECT_TRUE(follow->program.has(ChBone));
    // another shape pays for neither
    ParticleEffectDocument cone = skinned();
    cone.shape.shape = ShapeType::Cone;
    cone.shape.followBone = true;
    EXPECT_FALSE(compileOrFail(cone)->program.has(ChBone));
}

TEST(ParticleSkinnedShapeTest, AnalyticRefuses){
    ParticleEffectDocument d = skinned();
    d.simulationMode = SimulationMode::Analytic;
    d.emission.bursts.clear();
    d.emission.rateOverTime = MinMaxCurve(10.0f);
    std::shared_ptr<CompiledEffect> effect = ParticleCompiler::compile(d);
    EXPECT_FALSE(effect->valid);
    bool refused = false;
    for (const Diagnostic& diagnostic : effect->diagnostics){
        if (diagnostic.code == "analytic_unsupported" && diagnostic.path == "modules.shape.shape"){
            refused = true;
            EXPECT_NE(diagnostic.message.find("Skinned Mesh Renderer"), std::string::npos) << diagnostic.message;
        }
    }
    EXPECT_TRUE(refused) << ParticleEffectCodec::format(effect->diagnostics);
}

TEST(ParticleSkinnedShapeTest, EmitFromIsVertexOrTriangle){
    // the Cone's Base left from before the switch emits from triangles, as Triangle does
    Pose pose(2.0f);
    Sim sim(skinned(ShapeEmitFrom::Base), 11);
    sim.input.gravity[1] = 0.0f;
    sim.input.skin = &pose.input;
    sim.ticks(1);
    ASSERT_EQ(sim.count(), 200u);
    EXPECT_EQ(sim.runtime.skinnedVertexCount(), 600u);
    std::vector<Diagnostic> diagnostics;
    // Edge is asked for and not done: said, not refused
    EXPECT_TRUE(ParticleEffectCodec::validate(skinned(ShapeEmitFrom::Edge), diagnostics));
    bool said = false;
    for (const Diagnostic& d : diagnostics) said = said || (d.path == "shape.emitFrom" && d.severity == Diagnostic::Severity::Warning);
    EXPECT_TRUE(said) << ParticleEffectCodec::format(diagnostics);
    diagnostics.clear();
    // the fields round-trip, defaults left out
    ParticleEffectDocument follow = skinned(ShapeEmitFrom::Vertex, true, 0.25f);
    const std::string text = ParticleEffectCodec::write(follow);
    EXPECT_NE(text.find("\"skinnedMeshRenderer\""), std::string::npos) << text;
    ParticleEffectDocument back;
    diagnostics.clear();
    ASSERT_TRUE(ParticleEffectCodec::read(text, back, diagnostics)) << ParticleEffectCodec::format(diagnostics);
    EXPECT_EQ(back.shape.shape, ShapeType::SkinnedMeshRenderer);
    EXPECT_TRUE(back.shape.followBone);
    EXPECT_FLOAT_EQ(back.shape.followBoneStrength, 0.25f);
    EXPECT_EQ(ParticleEffectCodec::write(ParticleEffectDocument()).find("followBone"), std::string::npos);
}

TEST(ParticleSkinnedShapeTest, Deterministic){
    uint64_t hashes[2] = {0, 0};
    for (uint64_t& hash : hashes){
        Pose pose(0.5f);
        Sim sim(skinned(ShapeEmitFrom::Triangle, true), 21);
        sim.input.skin = &pose.input;
        sim.ticks(3);
        pose.set(1.5f);
        sim.ticks(3);
        hash = sim.runtime.stateHash();
    }
    EXPECT_EQ(hashes[0], hashes[1]);
}

TEST(ParticleSkinnedShapeTest, UnboundStartsAtTheOrigin){
    Sim sim(skinned(), 3);
    sim.moveTo(4.0f, 0.0f, 0.0f);
    sim.input.gravity[1] = 0.0f;
    sim.ticks(1);
    ASSERT_EQ(sim.count(), 200u);
    for (uint32_t i = 0; i < sim.count(); i++){
        EXPECT_FLOAT_EQ(sim.ch(ChPosX, i), 4.0f);
        EXPECT_FLOAT_EQ(sim.ch(ChPosY, i), 0.0f);
    }
    EXPECT_EQ(sim.runtime.skinnedVertexCount(), 0u);
}

namespace {

    // A two-part "character" as the picking tests make it: a body box on joint 0, an arm box
    // (x in [1, 3]) on joint 1, skinned in mesh space
    Entity makeSkinnedArm(Scene& scene){
        const Entity entity = scene.createEntity();
        scene.addComponent<Transform>(entity);
        scene.addComponent<MeshComponent>(entity);
        MeshComponent& mesh = scene.getComponent<MeshComponent>(entity);
        mesh.buffer.addAttribute(AttributeType::POSITION, 3);
        mesh.buffer.addAttribute(AttributeType::BONEIDS, 4);
        mesh.buffer.addAttribute(AttributeType::BONEWEIGHTS, 4);
        Attribute* position = mesh.buffer.getAttribute(AttributeType::POSITION);
        Attribute* ids = mesh.buffer.getAttribute(AttributeType::BONEIDS);
        Attribute* weights = mesh.buffer.getAttribute(AttributeType::BONEWEIGHTS);
        Attribute* index = mesh.indices.getAttribute(AttributeType::INDEX);
        auto box = [&](Vector3 mn, Vector3 mx, float bone){
            const uint16_t base = (uint16_t)position->getCount();
            for (int corner = 0; corner < 8; corner++){
                mesh.buffer.addVector3(position, Vector3((corner & 1) ? mx.x : mn.x, (corner & 2) ? mx.y : mn.y, (corner & 4) ? mx.z : mn.z));
                mesh.buffer.addVector4(ids, Vector4(bone, 0, 0, 0));
                mesh.buffer.addVector4(weights, Vector4(1, 0, 0, 0));
            }
            const uint16_t faces[36] = {0, 2, 1, 1, 2, 3,  4, 5, 6, 5, 7, 6,  0, 1, 4, 1, 5, 4,
                                        2, 6, 3, 3, 6, 7,  0, 4, 2, 2, 4, 6,  1, 3, 5, 3, 7, 5};
            for (uint16_t f : faces) mesh.indices.addUInt16(index, (uint16_t)(base + f));
        };
        box(Vector3(-1, -1, -1), Vector3(1, 1, 1), 0.0f);
        box(Vector3(1, -0.25f, -0.25f), Vector3(3, 0.25f, 0.25f), 1.0f);
        mesh.numSubmeshes = 1;
        Submesh& submesh = mesh.submeshes[0];
        submesh.primitiveType = PrimitiveType::TRIANGLES;
        submesh.hasSkinning = true;
        submesh.attributes[AttributeType::POSITION] = *position;
        submesh.attributes[AttributeType::POSITION].setBufferName("vertices");
        submesh.attributes[AttributeType::BONEIDS] = *ids;
        submesh.attributes[AttributeType::BONEIDS].setBufferName("vertices");
        submesh.attributes[AttributeType::BONEWEIGHTS] = *weights;
        submesh.attributes[AttributeType::BONEWEIGHTS].setBufferName("vertices");
        mesh.bonesMatrix[0] = Matrix4();
        // the arm raised: joint 1 turns 90 degrees about z around the shoulder (1, 0, 0)
        mesh.bonesMatrix[1] = Matrix4::translateMatrix(Vector3(1, 0, 0)) * Matrix4::rotateZMatrix(Angle::degToDefault(90.0f)) *
                              Matrix4::translateMatrix(Vector3(-1, 0, 0));
        scene.getSystem<MeshSystem>()->calculateMeshAABB(mesh);
        return entity;
    }

}

TEST(ParticleSkinnedShapeTest, SceneTargetEmitsOnThePosedMesh){
    Scene scene;
    const Entity character = makeSkinnedArm(scene);
    // the Particle System on its own GameObject, its Skinned Mesh Renderer the character's root
    const Entity root = scene.createEntity();
    scene.addComponent<Transform>(root);
    scene.addEntityChild(root, character, false);
    ParticleSystem ps(&scene);
    ps.setPlayOnAwake(false);
    ps.setSeed(9);
    ps.setEffectDocument(skinned());

    // no target: this GameObject has no skinned Mesh
    std::vector<Diagnostic> diagnostics = ParticleSubsystem::bindingDiagnostics(&scene, ps.getEntity());
    ASSERT_EQ(diagnostics.size(), 1u);
    EXPECT_EQ(diagnostics[0].code, "skinned_mesh_unbound");
    EXPECT_NE(diagnostics[0].fix.find("Inspector > Particle System > Skinned Mesh Renderer"), std::string::npos);

    ps.setSkinnedMeshRenderer(root);
    EXPECT_TRUE(ParticleSubsystem::hasSkinnedMesh(&scene, root));
    EXPECT_FALSE(ParticleSubsystem::hasSkinnedMesh(&scene, ps.getEntity()));
    EXPECT_EQ(ParticleSubsystem::resolveSkinnedMesh(&scene, ps.getEntity()), character) << "the first skinned Mesh in its children";
    EXPECT_TRUE(ParticleSubsystem::bindingDiagnostics(&scene, ps.getEntity()).empty());

    ps.play();
    ps.step(1);
    particles::ParticleSystemState* state = scene.getSystem<ParticleSubsystem>()->getState(ps.getEntity());
    ASSERT_NE(state, nullptr);
    const ParticleChannels& ch = state->runtime.particleChannels();
    ASSERT_EQ(ch.count, 200u);
    // the arm where it is drawn: its bind-pose box through joint 1's matrix
    const Matrix4 toArm = scene.getComponent<MeshComponent>(character).bonesMatrix[1].inverse();
    bool raised = false;
    for (uint32_t i = 0; i < ch.count; i++){
        const float x = ch.get(ChPosX)[i], y = ch.get(ChPosY)[i], z = ch.get(ChPosZ)[i];
        const float e = 1.0e-4f;
        const bool body = std::fabs(x) <= 1.0f + e && std::fabs(y) <= 1.0f + e && std::fabs(z) <= 1.0f + e;
        const Vector3 bind = toArm * Vector3(x, y, z);
        const bool arm = bind.x >= 1.0f - e && bind.x <= 3.0f + e && std::fabs(bind.y) <= 0.25f + e && std::fabs(bind.z) <= 0.25f + e;
        EXPECT_TRUE(body || arm) << "particle " << i << " at " << x << ", " << y << ", " << z;
        // past the body, off the bind-pose arm's line (y and z within 0.25): on the turned arm
        raised = raised || (!body && (std::fabs(y) > 1.1f || std::fabs(z) > 1.1f));
    }
    EXPECT_TRUE(raised) << "births on the raised arm, where the mesh is drawn";
    EXPECT_EQ(state->runtime.skinnedVertexCount(), 600u);
}

}
