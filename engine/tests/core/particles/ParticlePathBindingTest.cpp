// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A plain Particle System's Path (docs/specs/particle-limits-paths-skinned-shape.md R6-R11,
// AC5, AC7, AC8): Endpoints between two moving GameObjects, a Spline, the binding sent only when
// it moved, the path_unbound warning, and the Distance to Path End driver.

#include "ParticleTestUtil.h"

#include "Scene.h"
#include "component/SplineComponent.h"
#include "component/Transform.h"
#include "object/ParticleSystem.h"
#include "registry/EntityCloner.h"
#include "subsystem/ParticleSubsystem.h"

#include <cmath>
#include <memory>

namespace ParticlePathBindingTest_cpp {

using namespace particletest;

namespace {

    // births along the Path shape (no ring), standing still and long lived, in world space
    ParticleEffectDocument alongPath(SimulationMode mode = SimulationMode::Simulated){
        ParticleEffectDocument d;
        d.tickRate = 30;
        d.looping = true;
        d.simulationSpace = SimulationSpace::World;
        d.simulationMode = mode;
        d.maxParticles = 400;
        d.main.startLifetime = MinMaxCurve(100.0f);
        d.main.startSpeed = MinMaxCurve(0.0f);
        d.emission.rateOverTime = MinMaxCurve(30.0f);
        d.shape.shape = ShapeType::Path;
        d.shape.radius = 0.0f;
        return d;
    }

    Entity object(Scene& scene, const Vector3& at){
        const Entity entity = scene.createEntity();
        Transform transform;
        transform.modelMatrix = Matrix4::translateMatrix(at);
        scene.addComponent<Transform>(entity, transform);
        return entity;
    }

    // the distance from p to the segment a-b, and where along it (0..1)
    float segmentDistance(const Vector3& p, const Vector3& a, const Vector3& b, float& along){
        const Vector3 ab = b - a;
        along = std::clamp((p - a).dotProduct(ab) / ab.dotProduct(ab), 0.0f, 1.0f);
        return (p - (a + ab * along)).length();
    }

    particles::ParticleSystemState* stateOf(Scene& scene, const ParticleSystem& ps){
        return scene.getSystem<ParticleSubsystem>()->getState(ps.getEntity());
    }

}

TEST(ParticlePathBindingTest, EndpointsFollowTwoGameObjects){
    Scene scene;
    const Entity hand = object(scene, Vector3(2.0f, 0.0f, 0.0f));
    const Entity target = object(scene, Vector3(2.0f, 4.0f, 0.0f));
    ParticleSystem ps(&scene);
    ps.setPlayOnAwake(false);
    ps.setSeed(3);
    ps.setEffectDocument(alongPath());
    ps.setPathEndpoints(Vector3(0.0f, 0.0f, 0.0f), hand, Vector3(0.0f, 0.0f, 0.0f), target);
    ps.play();
    ps.step(20);
    ASSERT_GT(ps.getParticleCount(), 10u);
    const ParticleChannels& ch = stateOf(scene, ps)->runtime.particleChannels();
    float lo = 1.0f, hi = 0.0f;
    for (uint32_t i = 0; i < ch.count; i++){
        float along = 0.0f;
        const Vector3 p(ch.get(ChPosX)[i], ch.get(ChPosY)[i], ch.get(ChPosZ)[i]);
        EXPECT_LT(segmentDistance(p, Vector3(2.0f, 0.0f, 0.0f), Vector3(2.0f, 4.0f, 0.0f), along), 1.0e-3f) << "particle " << i;
        lo = std::min(lo, along);
        hi = std::max(hi, along);
    }
    EXPECT_LT(lo, 0.2f) << "births spread along the whole tether";
    EXPECT_GT(hi, 0.8f);

    // the target moves: the newborns are on the new segment (the old ones stay where they were)
    const uint64_t binds = stateOf(scene, ps)->runtime.pathBinds();
    scene.getComponent<Transform>(target).modelMatrix = Matrix4::translateMatrix(Vector3(6.0f, 0.0f, 0.0f));
    const uint32_t before = ps.getParticleCount();
    ps.step(10);
    EXPECT_EQ(stateOf(scene, ps)->runtime.pathBinds(), binds + 1) << "one bind for the move";
    for (uint32_t i = before; i < ch.count; i++){
        float along = 0.0f;
        const Vector3 p(ch.get(ChPosX)[i], ch.get(ChPosY)[i], ch.get(ChPosZ)[i]);
        EXPECT_LT(segmentDistance(p, Vector3(2.0f, 0.0f, 0.0f), Vector3(6.0f, 0.0f, 0.0f), along), 1.0e-3f) << "newborn " << i;
    }
}

TEST(ParticlePathBindingTest, AStillBindingIsSentOnce){
    for (SimulationMode mode : {SimulationMode::Simulated, SimulationMode::Analytic}){
        Scene scene;
        std::shared_ptr<ParticleSubsystem> particles = scene.getSystem<ParticleSubsystem>();
        ParticleSystem ps(&scene);
        ps.setPlayOnAwake(false);
        ps.setSeed(3);
        ps.setEffectDocument(alongPath(mode));
        ps.setPathEndpoints(Vector3(0.0f, 0.0f, 0.0f), NULL_ENTITY, Vector3(0.0f, 3.0f, 0.0f), NULL_ENTITY);
        ps.play();
        for (int i = 0; i < 30; i++) particles->update(1.0 / 30.0);
        ASSERT_NE(stateOf(scene, ps), nullptr);
        EXPECT_EQ(stateOf(scene, ps)->runtime.isAnalytic(), mode == SimulationMode::Analytic);
        EXPECT_EQ(stateOf(scene, ps)->runtime.pathBinds(), 1u) << "30 frames of a still path: one bind (R8, R9)";
        // moving the emitter moves the path in its space: one more
        ps.setPosition(Vector3(0.0f, 0.0f, 1.0f));
        for (int i = 0; i < 5; i++) particles->update(1.0 / 30.0);
        ps.step(1);
        EXPECT_EQ(stateOf(scene, ps)->runtime.pathBinds(), 2u);
    }
}

TEST(ParticlePathBindingTest, SplineBinding){
    Scene scene;
    const Entity splineEntity = object(scene, Vector3(3.0f, 0.0f, 0.0f));
    SplineComponent splineComponent;
    spline::SplineKnot a;
    a.position = Vector3(0.0f, 0.0f, 0.0f);
    spline::SplineKnot b;
    b.position = Vector3(0.0f, 0.0f, 5.0f);
    splineComponent.spline.setKnots({a, b});
    scene.addComponent<SplineComponent>(splineEntity, splineComponent);

    ParticleSystem ps(&scene);
    ps.setPlayOnAwake(false);
    ps.setSeed(5);
    ps.setEffectDocument(alongPath());
    ASSERT_TRUE(ps.setPathSpline(splineEntity));
    ps.play();
    ps.step(20);
    const ParticleChannels& ch = stateOf(scene, ps)->runtime.particleChannels();
    ASSERT_GT(ch.count, 10u);
    for (uint32_t i = 0; i < ch.count; i++){
        float along = 0.0f;
        const Vector3 p(ch.get(ChPosX)[i], ch.get(ChPosY)[i], ch.get(ChPosZ)[i]);
        EXPECT_LT(segmentDistance(p, Vector3(3.0f, 0.0f, 0.0f), Vector3(3.0f, 0.0f, 5.0f), along), 1.0e-2f) << "particle " << i;
    }
    EXPECT_TRUE(ParticleSubsystem::bindingDiagnostics(&scene, ps.getEntity()).empty());

    // a GameObject without a Spline is no binding
    const Entity plain = object(scene, Vector3(0.0f, 0.0f, 0.0f));
    EXPECT_FALSE(ps.setPathSpline(plain));
}

TEST(ParticlePathBindingTest, UnboundWarning){
    Scene scene;
    ParticleSystem ps(&scene);
    ps.setPlayOnAwake(false);
    ps.setEffectDocument(alongPath());
    std::vector<Diagnostic> diagnostics = ParticleSubsystem::bindingDiagnostics(&scene, ps.getEntity());
    ASSERT_EQ(diagnostics.size(), 1u);
    EXPECT_EQ(diagnostics[0].code, "path_unbound");
    EXPECT_EQ(diagnostics[0].severity, Diagnostic::Severity::Warning);
    EXPECT_NE(diagnostics[0].fix.find("Inspector > Particle System > Path"), std::string::npos) << diagnostics[0].fix;

    ps.setPathEndpoints(Vector3(0.0f, 0.0f, 0.0f), NULL_ENTITY, Vector3(1.0f, 0.0f, 0.0f), NULL_ENTITY);
    EXPECT_TRUE(ParticleSubsystem::bindingDiagnostics(&scene, ps.getEntity()).empty());

    // an effect that reads no path needs no binding
    ps.clearPath();
    ParticleEffectDocument cone = alongPath();
    cone.shape.shape = ShapeType::Cone;
    ps.setEffectDocument(cone);
    EXPECT_TRUE(ParticleSubsystem::bindingDiagnostics(&scene, ps.getEntity()).empty());
}

TEST(ParticlePathBindingTest, DistanceToPathEndDrivesVelocity){
    // Velocity over Lifetime Y over the distance to the path's end (0 to 10 units: 0 to 1 unit/s)
    ParticleEffectDocument d = alongPath();
    d.emission.rateOverTime = MinMaxCurve(0.0f);
    Burst burst;
    burst.count = MinMaxCurve(64.0f);
    d.emission.bursts = {burst};
    d.velocityOverLifetime.present = true;
    d.velocityOverLifetime.space = ValueSpace::World;
    d.velocityOverLifetime.y = MinMaxCurve::fromCurve(Curve::linear(0.0f, 1.0f));
    d.velocityOverLifetime.y.driver = CurveDriver::DistanceToPathEnd;
    d.velocityOverLifetime.y.driverMin = 0.0f;
    d.velocityOverLifetime.y.driverMax = 10.0f;
    // Size over Lifetime over the same distance: the scalar twin reads it (appearance)
    d.sizeOverLifetime.present = true;
    d.sizeOverLifetime.size = MinMaxCurve::fromCurve(Curve::linear(0.0f, 1.0f));
    d.sizeOverLifetime.size.driver = CurveDriver::DistanceToPathEnd;
    d.sizeOverLifetime.size.driverMin = 0.0f;
    d.sizeOverLifetime.size.driverMax = 10.0f;
    const Vector3 ends[2] = {Vector3(0.0f, 0.0f, 0.0f), Vector3(10.0f, 0.0f, 0.0f)};
    const Vector3 normals[2] = {Vector3(0.0f, 1.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f)};
    const ParticlePath path = ParticlePath::fromPoints(ends, normals, 2, false);

    uint64_t hashes[2] = {0, 0};
    for (int pass = 0; pass < 2; pass++){
        setForceScalarKernels(pass == 1);
        Sim sim(d, 7);
        sim.input.gravity[1] = 0.0f;
        sim.runtime.setPath(path);
        sim.ticks(31);
        ASSERT_EQ(sim.count(), 64u);
        for (uint32_t i = 0; i < sim.count(); i++){
            const float x = sim.ch(ChPosX, i);
            const float distance = std::fabs(10.0f - x);
            // rising at distance / 10 units a second for its age (it rises straight up from the
            // segment: the distance barely changes)
            EXPECT_NEAR(sim.ch(ChPosY, i), sim.ch(ChAge, i) * distance / 10.0f, 0.01f) << "particle " << i << " at x " << x;
            float color[4], size = 0.0f, rotation = 0.0f;
            sim.runtime.appearance(i, color, size, rotation);
            const float y = sim.ch(ChPosY, i);
            EXPECT_NEAR(size, std::sqrt(distance * distance + y * y) / 10.0f, 1.0e-3f) << "particle " << i;
        }
        hashes[pass] = sim.runtime.stateHash();
    }
    setForceScalarKernels(false);
    EXPECT_EQ(hashes[0], hashes[1]) << "the native and the scalar kernels agree";

    // Analytic refuses the driver (it computes Normalized Age only)
    ParticleEffectDocument analytic = alongPath(SimulationMode::Analytic);
    analytic.sizeOverLifetime = d.sizeOverLifetime;
    std::shared_ptr<CompiledEffect> effect = ParticleCompiler::compile(analytic);
    EXPECT_FALSE(effect->valid);
    bool refused = false;
    for (const Diagnostic& diagnostic : effect->diagnostics) refused = refused || diagnostic.code == "analytic_unsupported";
    EXPECT_TRUE(refused) << ParticleEffectCodec::format(effect->diagnostics);
}

TEST(ParticlePathBindingTest, DriverRoundTrips){
    ParticleEffectDocument d = alongPath();
    d.sizeOverLifetime.present = true;
    d.sizeOverLifetime.size = MinMaxCurve::fromCurve(Curve::linear(1.0f, 0.0f));
    d.sizeOverLifetime.size.driver = CurveDriver::DistanceToPathEnd;
    d.sizeOverLifetime.size.driverMax = 4.0f;
    const std::string text = ParticleEffectCodec::write(d);
    EXPECT_NE(text.find("\"distanceToPathEnd\""), std::string::npos) << text;
    ParticleEffectDocument back;
    std::vector<Diagnostic> diagnostics;
    ASSERT_TRUE(ParticleEffectCodec::read(text, back, diagnostics)) << ParticleEffectCodec::format(diagnostics);
    EXPECT_EQ(back.sizeOverLifetime.size.driver, CurveDriver::DistanceToPathEnd);
    EXPECT_TRUE(ParticleCompiler::usesDriver(back, CurveDriver::DistanceToPathEnd));
    EXPECT_TRUE(compileOrFail(back)->program.usesPathEndDistance);
    EXPECT_FALSE(compileOrFail(alongPath())->program.usesPathEndDistance);
}

TEST(ParticlePathBindingTest, CloneRemapsTheBindings){
    // R28: a copied tree's bindings name the copies; one outside the tree stays the same GameObject
    Scene scene;
    ParticleSystem ps(&scene);
    ps.setPlayOnAwake(false);
    const Entity hand = object(scene, Vector3(1.0f, 0.0f, 0.0f));
    const Entity outside = object(scene, Vector3(5.0f, 0.0f, 0.0f));
    scene.addEntityChild(ps.getEntity(), hand, false);
    ps.setPathEndpoints(Vector3(0.0f, 0.0f, 0.0f), hand, Vector3(0.0f, 0.0f, 0.0f), outside);
    ps.setSkinnedMeshRenderer(hand);
    const std::vector<Entity> copies = EntityCloner::clone(&scene, EntityCloner::collectHierarchy(&scene, ps.getEntity()), &scene);
    ASSERT_EQ(copies.size(), 2u);
    const ParticleSystemComponent* copy = scene.findComponent<ParticleSystemComponent>(copies[0]);
    ASSERT_NE(copy, nullptr);
    EXPECT_EQ(copy->path.fromObject, copies[1]) << "the copied child";
    EXPECT_EQ(copy->path.toObject, outside) << "outside the tree: the same GameObject";
    EXPECT_EQ(copy->skinnedMeshRenderer, copies[1]);
    EXPECT_EQ(copy->path.mode, VisualEffectPathMode::Endpoints);
}

}
