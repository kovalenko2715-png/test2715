// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The 2D world settings (docs/specs/S96-physics-gaps.md REQ-30..REQ-34, AC-27): points per metre as
// a setting that rebuilds the bodies where they are, the rotation cap per step (a Box2D patch) and
// the bodies free of it, the solver tuning. A scene with only its PhysicsSystem running, stepped as
// the engine's fixed phase does.

#include "Engine.h"
#include "Scene.h"
#include "component/Joint2DComponent.h"
#include "component/Rigidbody2DComponent.h"
#include "component/Transform.h"
#include "object/physics/Rigidbody2D.h"
#include "physics/WorldSettings.h"
#include "registry/PhysicsLayers.h"
#include "subsystem/PhysicsSystem.h"
#include "subsystem/RenderSystem.h"
#include "util/Angle.h"
#include "../ecs/EcsTestUtil.h"

#include "box2d/box2d.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace Physics2DWorldSettingsTest_cpp {

using namespace jasperengine;

namespace {

    // points a metre (the default)
    constexpr float M = 64.0f;

    class Physics2DWorldSettingsTest : public ::testing::Test {
    protected:
        std::unique_ptr<Scene> scene;
        PhysicsSystem* physics = nullptr;
        float updateTime = 0.0f;
        float step = 1.0f / 60.0f;

        void SetUp() override{
            updateTime = Engine::getUpdateTime();
            makeScene();
        }

        void TearDown() override{
            scene.reset();
            Engine::setUpdateTime(updateTime);
        }

        void makeScene(float dt = 1.0f / 60.0f){
            step = dt;
            Engine::setUpdateTime(dt);
            scene = std::make_unique<Scene>();
            test::disableSubSystems(*scene);
            scene->getScheduler().setEnabled("PhysicsSystem", true);
            physics = scene->getSystem<PhysicsSystem>().get();
            physics->setInterpolation(false);
            physics->setGravity2D(0.0f, -9.81f);
        }

        // a body at a position (points) with one collider
        Entity body(Vector2 position, BodyType type, const Collider2D& collider){
            const Entity entity = test::makeTransformEntity(*scene);
            Transform& transform = scene->getComponent<Transform>(entity);
            transform.position = Vector3(position.x, position.y, 0.0f);
            transform.needUpdate = true;
            Rigidbody2DComponent rigidbody;
            rigidbody.type = type;
            rigidbody.colliders.push_back(collider);
            scene->addComponent<Rigidbody2DComponent>(entity, rigidbody);
            return entity;
        }

        Entity box(Vector2 position, Vector2 size, BodyType type, float density = 1.0f){
            Collider2D collider;
            collider.type = Collider2DType::POLYGON;
            collider.pointA = Vector2(-size.x * 0.5f, -size.y * 0.5f);
            collider.pointB = Vector2(size.x * 0.5f, size.y * 0.5f);
            collider.density = density;
            return body(position, type, collider);
        }

        Entity ball(Vector2 position, float radius, BodyType type, float restitution = 0.0f){
            Collider2D collider;
            collider.type = Collider2DType::CIRCLE;
            collider.radius = radius;
            collider.restitution = restitution;
            return body(position, type, collider);
        }

        Rigidbody2DComponent& component(Entity entity){
            return scene->getComponent<Rigidbody2DComponent>(entity);
        }

        Rigidbody2D rb(Entity entity){
            return Rigidbody2D(scene.get(), entity);
        }

        void resolveTransforms(){
            auto transforms = scene->getComponentArray<Transform>();
            for (size_t i = 0; i < transforms->size(); i++){
                Transform& transform = transforms->getComponentFromIndex(i);
                if (transform.needUpdate)
                    scene->getSystem<RenderSystem>()->updateTransform(transform, transforms->getEntity(i));
            }
        }

        void steps(int count){
            for (int i = 0; i < count; i++){
                resolveTransforms();
                scene->fixedUpdate(step);
                resolveTransforms();
            }
        }

        Vector2 worldPosition(Entity entity){
            const Vector3 p = scene->getComponent<Transform>(entity).worldPosition;
            return Vector2(p.x, p.y);
        }

        // a pyramid of boxes on a ground: what the bit-identical runs step
        std::vector<Entity> stack(){
            std::vector<Entity> boxes;
            box(Vector2(0.0f, -0.5f * M), Vector2(40.0f * M, 1.0f * M), BodyType::STATIC);
            for (int row = 0; row < 6; row++){
                for (int column = 0; column < 6 - row; column++){
                    const float x = (column - (5 - row) * 0.5f) * 1.05f * M;
                    boxes.push_back(box(Vector2(x, (0.5f + row * 1.02f) * M), Vector2(M, M), BodyType::DYNAMIC));
                }
            }
            return boxes;
        }

        // every dynamic body's Box2D pose and velocity, as bytes
        std::vector<float> state(const std::vector<Entity>& entities){
            std::vector<float> values;
            for (Entity entity : entities){
                const b2BodyId id = component(entity).body;
                const b2Transform xf = b2Body_GetTransform(id);
                const b2Vec2 v = b2Body_GetLinearVelocity(id);
                values.insert(values.end(), {xf.p.x, xf.p.y, xf.q.c, xf.q.s, v.x, v.y, b2Body_GetAngularVelocity(id)});
            }
            return values;
        }
    };

    // a raw Box2D pyramid, the same in every run, stepped 600 times at 60 Hz; the poses at the end
    std::vector<float> rawBox2DStack(const b2WorldDef& def, bool applyLiveDefaults){
        const b2WorldId world = b2CreateWorld(&def);
        if (applyLiveDefaults){
            applyPhysicsWorldSettings(ScenePhysics2DSettings(), world);
        }
        b2BodyDef groundDef = b2DefaultBodyDef();
        const b2BodyId ground = b2CreateBody(world, &groundDef);
        b2ShapeDef shapeDef = b2DefaultShapeDef();
        const b2Polygon groundBox = b2MakeOffsetBox(20.0f, 0.5f, {0.0f, -0.5f}, b2Rot_identity);
        b2CreatePolygonShape(ground, &shapeDef, &groundBox);
        std::vector<b2BodyId> bodies;
        const b2Polygon unit = b2MakeBox(0.5f, 0.5f);
        for (int row = 0; row < 8; row++){
            for (int column = 0; column < 8 - row; column++){
                b2BodyDef bodyDef = b2DefaultBodyDef();
                bodyDef.type = b2_dynamicBody;
                bodyDef.position = {(column - (7 - row) * 0.5f) * 1.05f, 0.5f + row * 1.02f};
                bodyDef.rotation = b2MakeRot(0.01f * (float)column);
                const b2BodyId id = b2CreateBody(world, &bodyDef);
                b2CreatePolygonShape(id, &shapeDef, &unit);
                bodies.push_back(id);
            }
        }
        for (int i = 0; i < 600; i++){
            b2World_Step(world, 1.0f / 60.0f, 4);
        }
        std::vector<float> values;
        for (b2BodyId id : bodies){
            const b2Transform xf = b2Body_GetTransform(id);
            values.insert(values.end(), {xf.p.x, xf.p.y, xf.q.c, xf.q.s});
        }
        b2DestroyWorld(world);
        return values;
    }

    bool sameBits(const std::vector<float>& a, const std::vector<float>& b){
        return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
    }

}

// With every setting at its default the solver computes exactly what it did before the settings
// existed (D11): a world made from Box2D's own defaults, one made through the settings and one given
// them live step the same bits; and an engine scene whose settings went away and back steps as one
// whose settings never changed. A guard: there is no red run.
TEST_F(Physics2DWorldSettingsTest, DefaultsAreBitIdentical){
    EXPECT_FLOAT_EQ(b2DefaultWorldDef().maximumRotation, 0.25f * 3.14159265359f);

    const std::vector<float> plain = rawBox2DStack(b2DefaultWorldDef(), false);
    b2WorldDef throughSettings = b2DefaultWorldDef();
    applyPhysicsWorldSettings(ScenePhysics2DSettings(), throughSettings);
    EXPECT_TRUE(sameBits(plain, rawBox2DStack(throughSettings, false)));
    EXPECT_TRUE(sameBits(plain, rawBox2DStack(b2DefaultWorldDef(), true)));

    const std::vector<Entity> untouched = stack();
    steps(600);
    const std::vector<float> reference = state(untouched);

    makeScene();
    const std::vector<Entity> roundTrip = stack();
    steps(1);
    ScenePhysics2DSettings changed;
    changed.maxRotation = Angle::degToDefault(360.0f);
    changed.contactHertz = 10.0f;
    changed.contactDampingRatio = 1.0f;
    changed.contactPushSpeed = 1.0f;
    if (const PhysicsWorldSettingField* offset = findPhysicsWorldSettingField("physics_2d_contact_offset")){
        ScenePhysics3DSettings unused;
        setPhysicsWorldSetting(*offset, changed, unused, 0.02);
    }
    changed.jointHertz = 20.0f;
    changed.jointDampingRatio = 1.0f;
    changed.bounceThreshold = 3.0f;
    changed.maxLinearSpeed = 50.0f;
    changed.warmStarting = false;
    changed.continuous = false;
    changed.continuousChains = true;
    changed.continuousPairs = true;
    physics->setWorldSettings2D(changed);
    physics->setWorldSettings2D(ScenePhysics2DSettings());
    steps(599);
    EXPECT_TRUE(sameBits(reference, state(roundTrip)));
}

// REQ-30, REQ-31: a new scale with bodies made rebuilds them where they are, moving on at the same
// speed in points, with masses in the new metres (an explicit one kept); joints are made again
// before the next step. Red: the scale only stored, bodies stay in old metres and jump
TEST_F(Physics2DWorldSettingsTest, PointsPerMeterRebuilds){
    physics->setGravity2D(0.0f, 0.0f);
    const Entity fixedMass = box(Vector2(3.0f * M, 2.0f * M), Vector2(M, M), BodyType::DYNAMIC);
    component(fixedMass).useAutoMass = false;
    component(fixedMass).mass = 1.0f;
    const Entity dense = box(Vector2(-3.0f * M, 2.0f * M), Vector2(M, M), BodyType::DYNAMIC);
    const Entity anchor = box(Vector2(0.0f, 4.0f * M), Vector2(0.5f * M, 0.5f * M), BodyType::STATIC);
    const Entity hinge = test::makeTransformEntity(*scene);
    Joint2DComponent joint;
    joint.type = Joint2DType::REVOLUTE;
    joint.bodyA = dense;
    joint.bodyB = anchor;
    joint.anchorA = Vector2(0.0f, 0.5f * M);
    scene->addComponent<Joint2DComponent>(hinge, joint);
    steps(2);
    ASSERT_TRUE(b2Joint_IsValid(scene->getComponent<Joint2DComponent>(hinge).joint));

    rb(fixedMass).setLinearVelocity(Vector2(2.0f * M, -M));
    steps(1);
    EXPECT_NEAR(rb(dense).getMass(), 1.0f, 1e-4f) << "1 m^2 at density 1";
    const Vector2 before = rb(fixedMass).getPosition();
    const Vector2 velocity = rb(fixedMass).getLinearVelocity();
    const Vector2 densePosition = rb(dense).getPosition();

    scene->setPhysics2DPointsPerMeter(1.0f);
    EXPECT_FLOAT_EQ(physics->getPointsToMeterScale2D(), 1.0f);
    EXPECT_FLOAT_EQ(scene->getPhysics2DPointsPerMeter(), 1.0f);
    // where it was and as fast, in points
    EXPECT_NEAR(rb(fixedMass).getPosition().x, before.x, 1e-3f);
    EXPECT_NEAR(rb(fixedMass).getPosition().y, before.y, 1e-3f);
    EXPECT_NEAR(rb(fixedMass).getLinearVelocity().x, velocity.x, 1e-3f);
    EXPECT_NEAR(rb(fixedMass).getLinearVelocity().y, velocity.y, 1e-3f);
    EXPECT_NEAR(rb(dense).getPosition().x, densePosition.x, 1e-3f);
    // the 1 kg box weighs 1 kg; the other is now 64 x 64 m at density 1
    EXPECT_NEAR(rb(fixedMass).getMass(), 1.0f, 1e-5f);
    EXPECT_NEAR(rb(dense).getMass(), M * M, 1e-1f);

    steps(1);
    EXPECT_NEAR(worldPosition(fixedMass).x, before.x + velocity.x * step, 1e-2f);
    EXPECT_NEAR(worldPosition(fixedMass).y, before.y + velocity.y * step, 1e-2f);
    EXPECT_TRUE(b2Joint_IsValid(scene->getComponent<Joint2DComponent>(hinge).joint)) << "the joint is made again";

    // and back to the default units: the same again
    const Vector2 at = rb(fixedMass).getPosition();
    physics->setPointsToMeterScale2D(M);
    EXPECT_FLOAT_EQ(scene->getPhysics2DPointsPerMeter(), M);
    EXPECT_NEAR(rb(fixedMass).getPosition().x, at.x, 1e-3f);
    EXPECT_NEAR(rb(dense).getMass(), 1.0f, 1e-4f);
}

// REQ-32, REQ-33: Box2D turns a body at most 0.25 pi a step (39.3 rad/s at 50 Hz); the scene's
// Max Rotation Per Step raises it, a body with allowFastRotation is free of it, live. Red: the
// constant (no setting, no setter) caps all three
TEST_F(Physics2DWorldSettingsTest, MaxRotation){
    const float capAt50Hz = 0.25f * 3.14159265359f * 50.0f;
    auto spin = [&](float maxRotationDegrees, bool fastBody, bool fastLive){
        makeScene(1.0f / 50.0f);
        physics->setGravity2D(0.0f, 0.0f);
        if (maxRotationDegrees > 0.0f){
            scene->setPhysics2DMaxRotation(Angle::degToDefault(maxRotationDegrees));
        }
        const Entity wheel = ball(Vector2(0.0f, 0.0f), 0.5f * M, BodyType::DYNAMIC);
        component(wheel).allowFastRotation = fastBody;
        steps(1);
        if (fastLive){
            rb(wheel).setAllowFastRotation(true);
        }
        for (int i = 0; i < 100; i++){
            rb(wheel).applyTorque(200.0f, true);
            steps(1);
        }
        return b2Body_GetAngularVelocity(component(wheel).body);
    };

    const float capped = spin(0.0f, false, false);
    EXPECT_NEAR(capped, capAt50Hz, 0.05f) << "Box2D's 0.25 pi a step";
    EXPECT_GT(spin(360.0f, false, false), capAt50Hz + 1.0f) << "Max Rotation Per Step 360";
    EXPECT_GT(spin(0.0f, true, false), capAt50Hz + 1.0f) << "allowFastRotation from the body";
    EXPECT_GT(spin(0.0f, false, true), capAt50Hz + 1.0f) << "allowFastRotation set live";
    std::printf("[MaxRotation] default cap %.2f rad/s, 360 deg %.2f rad/s\n", capped, spin(360.0f, false, false));
}

// REQ-34: the tuning reaches the world when it is made and when it changes; a bounce threshold of
// 5 m/s stops a ball bouncing earlier than 1. Red: the world made from Box2D's defaults only
TEST_F(Physics2DWorldSettingsTest, WorldTuning){
    auto bounces = [&](float threshold){
        makeScene();
        scene->setPhysics2DBounceThreshold(threshold);
        box(Vector2(0.0f, -0.5f * M), Vector2(40.0f * M, 1.0f * M), BodyType::STATIC);
        const Entity dropped = ball(Vector2(0.0f, 5.0f * M), 0.25f * M, BodyType::DYNAMIC, 0.8f);
        int count = 0;
        float previous = 0.0f;
        for (int i = 0; i < 600; i++){
            steps(1);
            const float vy = b2Body_GetLinearVelocity(component(dropped).body).y;
            if (previous < -0.01f && vy > 0.01f){
                count++;
            }
            previous = vy;
        }
        EXPECT_FLOAT_EQ(b2World_GetRestitutionThreshold(physics->getWorld2D()), threshold);
        return count;
    };
    const int atOne = bounces(1.0f);
    const int atFive = bounces(5.0f);
    std::printf("[WorldTuning] bounces: threshold 1 m/s %d, 5 m/s %d\n", atOne, atFive);
    EXPECT_GT(atOne, atFive);
    EXPECT_GT(atFive, 0);

    // made with them, then changed live (applied before the next step)
    makeScene();
    ScenePhysics2DSettings settings;
    settings.maxLinearSpeed = 50.0f;
    settings.warmStarting = false;
    settings.sleep = false;
    settings.continuous = false;
    settings.maxRotation = Angle::degToDefault(90.0f);
    settings.continuousChains = true;
    scene->setPhysics2DWorldSettings(settings);
    box(Vector2(0.0f, 0.0f), Vector2(M, M), BodyType::DYNAMIC);
    steps(1);
    const b2WorldId world = physics->getWorld2D();
    ASSERT_TRUE(b2World_IsValid(world));
    EXPECT_TRUE(b2World_IsChainSweepEnabled(world)) << "Continuous Chains made the world with it";
    EXPECT_FALSE(b2World_IsBulletSweepEnabled(world)) << "Continuous Pairs off by default";
    EXPECT_FLOAT_EQ(b2World_GetMaximumLinearSpeed(world), 50.0f);
    EXPECT_FALSE(b2World_IsWarmStartingEnabled(world));
    EXPECT_FALSE(b2World_IsSleepingEnabled(world));
    EXPECT_FALSE(b2World_IsContinuousEnabled(world));
    EXPECT_NEAR(b2World_GetMaximumRotation(world), 0.5f * 3.14159265f, 1e-5f);

    scene->setPhysics2DMaxLinearSpeed(80.0f);
    scene->setPhysics2DSleep(true);
    scene->setPhysics2DMaxRotation(ScenePhysics2DSettings::defaultMaxRotation());
    scene->setPhysics2DContinuousChains(false);
    scene->setPhysics2DContinuousPairs(true);
    steps(1);
    EXPECT_FALSE(b2World_IsChainSweepEnabled(world));
    EXPECT_TRUE(b2World_IsBulletSweepEnabled(world));
    EXPECT_FLOAT_EQ(b2World_GetMaximumLinearSpeed(world), 80.0f);
    EXPECT_TRUE(b2World_IsSleepingEnabled(world));
    EXPECT_EQ(b2World_GetMaximumRotation(world), b2DefaultWorldDef().maximumRotation) << "Box2D's own float at the default";

    // out of range values are clamped, a non-finite one is the default
    scene->setPhysics2DPointsPerMeter(-5.0f);
    EXPECT_GT(scene->getPhysics2DPointsPerMeter(), 0.0f);
    scene->setPhysics2DContactHertz(NAN);
    EXPECT_FLOAT_EQ(scene->getPhysics2DContactHertz(), 30.0f);
    scene->setPhysics3DCollisionSteps(9);
    EXPECT_EQ(scene->getPhysics3DCollisionSteps(), 4);
}

// #441, #445: Contact Offset keeps that gap between touching colliders (Unity's Default Contact
// Offset; a Box2D patch), for a box, a ball and a capsule resting on a floor and for a capsule landing
// on it at 10 m/s; at 0 they rest on the floor or a little in it, as Box2D does. Rays still see the
// floor where it is. Through the settings table (what the scene file, Lua, MCP and the Inspector
// use). Red: no such setting, every body rests at 0 or below
TEST_F(Physics2DWorldSettingsTest, ContactOffsetKeepsAGap){
    const PhysicsWorldSettingField* field = findPhysicsWorldSettingField("physics_2d_contact_offset");
    EXPECT_NE(field, nullptr) << "the scene setting physics_2d_contact_offset";
    auto setOffset = [&](double value){
        if (!field) return;
        ScenePhysics2DSettings settings = scene->getPhysics2DWorldSettings();
        ScenePhysics3DSettings unused;
        setPhysicsWorldSetting(*field, settings, unused, value);
        scene->setPhysics2DWorldSettings(settings);
    };
    auto offsetSetting = [&](){
        return field ? getPhysicsWorldSetting(*field, scene->getPhysics2DWorldSettings(), scene->getPhysics3DWorldSettings()) : 0.0;
    };

    // the bottoms (metres) of the resting box, ball and capsule, of the capsule dropped at 10 m/s and
    // the lowest it reached, over a floor whose top is at y = 0
    struct Rest { float box, ball, capsule, landed, landedLowest; };
    auto rest = [&](float offset){
        makeScene();
        if (offset > 0.0f){
            setOffset(offset);
        }
        box(Vector2(0.0f, -0.5f * M), Vector2(40.0f * M, 1.0f * M), BodyType::STATIC);
        const Entity cube = box(Vector2(-4.0f * M, 0.6f * M), Vector2(M, M), BodyType::DYNAMIC);
        const Entity round = ball(Vector2(-2.0f * M, 0.35f * M), 0.25f * M, BodyType::DYNAMIC);
        Collider2D pill;
        pill.type = Collider2DType::CAPSULE;
        pill.pointA = Vector2(0.0f, -0.25f * M);
        pill.pointB = Vector2(0.0f, 0.25f * M);
        pill.radius = 0.3f * M;
        const Entity standing = body(Vector2(0.0f, 0.6f * M), BodyType::DYNAMIC, pill);
        component(standing).fixedRotation = true;
        const Entity falling = body(Vector2(4.0f * M, (1.05f + 0.55f) * M), BodyType::DYNAMIC, pill);
        component(falling).fixedRotation = true;
        component(falling).gravityScale = 0.0f;
        steps(1);
        rb(falling).setLinearVelocity(Vector2(0.0f, -10.0f * M));
        Rest out{};
        out.landedLowest = 1e9f;
        for (int i = 0; i < 180; i++){
            steps(1);
            out.landedLowest = std::min(out.landedLowest, b2Body_GetPosition(component(falling).body).y - 0.55f);
            if (i == 30){
                rb(falling).setGravityScale(1.0f);
            }
        }
        out.box = b2Body_GetPosition(component(cube).body).y - 0.5f;
        out.ball = b2Body_GetPosition(component(round).body).y - 0.25f;
        out.capsule = b2Body_GetPosition(component(standing).body).y - 0.55f;
        out.landed = b2Body_GetPosition(component(falling).body).y - 0.55f;
        return out;
    };

    const Rest box2d = rest(0.0f);
    std::printf("[ContactOffset] 0: box %.4f ball %.4f capsule %.4f landed %.4f (lowest %.4f)\n",
                box2d.box, box2d.ball, box2d.capsule, box2d.landed, box2d.landedLowest);
    for (float bottom : {box2d.box, box2d.ball, box2d.capsule, box2d.landed}){
        EXPECT_LE(bottom, 0.001f) << "Box2D's own contacts rest on the floor or in it";
        EXPECT_GT(bottom, -0.01f);
    }

    const Rest unity = rest(0.01f);
    std::printf("[ContactOffset] 0.01: box %.4f ball %.4f capsule %.4f landed %.4f (lowest %.4f)\n",
                unity.box, unity.ball, unity.capsule, unity.landed, unity.landedLowest);
    for (float bottom : {unity.box, unity.ball, unity.capsule, unity.landed}){
        EXPECT_NEAR(bottom, 0.01f, 0.002f) << "a 0.01 m gap";
    }
    EXPECT_GT(unity.landedLowest, -0.02f) << "the landing does not sink into the floor";

    // rays see the floor where it is
    const b2RayResult hit = b2World_CastRayClosest(physics->getWorld2D(), {6.0f, 1.0f}, {0.0f, -2.0f}, b2DefaultQueryFilter());
    ASSERT_TRUE(hit.hit);
    EXPECT_NEAR(hit.point.y, 0.0f, 1e-4f);

    // clamped to what Box2D reaches
    setOffset(0.5);
    EXPECT_NEAR(offsetSetting(), 0.04, 1e-6);
}

// #453: Unity's worldCenterOfMass and GetPointVelocity on a plank spinning about a centre of mass
// away from its origin; angularVelocity is radians per second while angle is in the default unit
TEST_F(Physics2DWorldSettingsTest, WorldCenterOfMassAndPointVelocity){
    physics->setGravity2D(0.0f, 0.0f);
    Collider2D collider;
    collider.type = Collider2DType::POLYGON;
    collider.pointA = Vector2(0.0f, 0.0f);
    collider.pointB = Vector2(2.0f * M, 1.0f * M);
    const Entity plank = body(Vector2(3.0f * M, 1.0f * M), BodyType::DYNAMIC, collider);
    steps(1);
    Rigidbody2D plankBody = rb(plank);
    plankBody.setLinearDamping(0.0f);
    plankBody.setAngularDamping(0.0f);

    const Vector2 center = plankBody.getWorldCenterOfMass();
    EXPECT_NEAR(center.x, 4.0f * M, 0.01f);
    EXPECT_NEAR(center.y, 1.5f * M, 0.01f);

    plankBody.setAngularVelocity(2.0f);
    const float angleBefore = plankBody.getAngle();
    steps(1);
    EXPECT_NEAR(Angle::defaultToRad(plankBody.getAngle() - angleBefore), 2.0f * step, 1e-4f) << "radians per second";

    // it turns about its centre of mass, which stays where it was
    const Vector2 spunCenter = plankBody.getWorldCenterOfMass();
    EXPECT_NEAR(spunCenter.x, center.x, 0.01f);
    EXPECT_NEAR(spunCenter.y, center.y, 0.01f);
    const Vector2 atCenter = plankBody.getPointVelocity(spunCenter);
    EXPECT_NEAR(atCenter.x, 0.0f, 0.01f);
    EXPECT_NEAR(atCenter.y, 0.0f, 0.01f);

    // the body's origin moves with the spin, from Box2D's own values in metres: v + w x (p - c)
    const Vector2 origin = plankBody.getPosition();
    const Vector2 atOrigin = plankBody.getPointVelocity(origin);
    const b2BodyId id = component(plank).body;
    const b2Vec2 c = b2Body_GetWorldCenterOfMass(id);
    const b2Vec2 v = b2Body_GetLinearVelocity(id);
    const float w = b2Body_GetAngularVelocity(id);
    const b2Vec2 arm = {origin.x / M - c.x, origin.y / M - c.y};
    EXPECT_NEAR(atOrigin.x, (v.x - w * arm.y) * M, 0.05f);
    EXPECT_NEAR(atOrigin.y, (v.y + w * arm.x) * M, 0.05f);
    EXPECT_GT(std::hypot(atOrigin.x, atOrigin.y), 2.0f * M);   // 2 rad/s at 1.1 m from the centre
    // and it is where the origin goes: its move over the next step (a short arc, 3 % slack)
    steps(1);
    const Vector2 moved = (plankBody.getPosition() - origin) / step;
    EXPECT_NEAR(moved.x, atOrigin.x, 0.03f * std::hypot(atOrigin.x, atOrigin.y));
    EXPECT_NEAR(moved.y, atOrigin.y, 0.03f * std::hypot(atOrigin.x, atOrigin.y));
}

// #432's hazard in 2D: a script driving the bodies of switched-off roots (velocities, forces, poses,
// setAwake) must not bring them back into the step; Box2D keeps a disabled body in its disabled set
// whatever is called on it, and the bodies return where they were left when switched on
TEST_F(Physics2DWorldSettingsTest, BodiesOfSwitchedOffRootsStayOutWhateverDrivesThem){
    box(Vector2(0.0f, -0.5f * M), Vector2(40.0f * M, 1.0f * M), BodyType::STATIC);
    std::vector<Entity> karts;
    for (int i = 0; i < 5; i++){
        karts.push_back(box(Vector2((i * 1.6f - 3.2f) * M, 0.3f * M), Vector2(1.0f * M, 0.5f * M), BodyType::DYNAMIC));
    }
    const auto drive = [&](){
        for (Entity kart : karts){
            Rigidbody2D body = rb(kart);
            body.setLinearVelocity(Vector2(3.0f * M, body.getLinearVelocity().y));
            body.setAngularVelocity(0.5f);
        }
    };
    const auto poke = [&](Entity kart){
        Rigidbody2D body = rb(kart);
        body.applyForceToCenter(Vector2(10.0f * M, 0.0f), true);
        body.applyForce(Vector2(10.0f * M, 0.0f), body.getPosition(), true);
        body.applyTorque(5.0f, true);
        body.applyLinearImpulseToCenter(Vector2(0.0f, 2.0f * M), true);
        body.applyLinearImpulse(Vector2(0.0f, 2.0f * M), body.getPosition(), true);
        body.setPosition(body.getPosition() + Vector2(0.0f, 0.01f * M));
        body.setAwake(true);
    };
    for (int i = 0; i < 30; i++){
        drive();
        steps(1);
    }
    for (Entity kart : karts) scene->setEntityActive(kart, false);
    drive();
    steps(1);
    std::vector<Vector2> left;
    for (Entity kart : karts){
        poke(kart);
        left.push_back(rb(kart).getPosition());
    }
    for (int i = 0; i < 30; i++){
        drive();
        steps(1);
        for (Entity kart : karts){
            ASSERT_FALSE(b2Body_IsEnabled(component(kart).body));
            ASSERT_FALSE(b2Body_IsAwake(component(kart).body)) << "a disabled body was woken";
        }
    }
    for (size_t i = 0; i < karts.size(); i++){
        EXPECT_EQ(rb(karts[i]).getPosition().x, left[i].x) << "a switched-off body moved";
    }
    for (Entity kart : karts) scene->setEntityActive(kart, true);
    for (int i = 0; i < 30; i++){
        drive();
        steps(1);
    }
    for (size_t i = 0; i < karts.size(); i++){
        EXPECT_TRUE(b2Body_IsEnabled(component(karts[i]).body));
        EXPECT_GT(rb(karts[i]).getPosition().x - left[i].x, 0.5f * M) << "kart " << i << " drives again";
        EXPECT_GT(rb(karts[i]).getPosition().y, 0.0f) << "kart " << i << " fell through the ground";
    }
}

// physics2d-new-scene-defaults: a Scene made at runtime (Lua Scene(), C++ new Scene) starts with the
// project's New Scenes sweeps (Physics2D::setNewSceneSweeps: the editor's open project, a player's
// game.json) and reaches the world with them; off by default, as every scene before them. Red: main
// before it (no such setting: a runtime scene starts off)
TEST(Physics2DNewScenes, ARuntimeSceneStartsWithTheProjectsSweeps) {
    {
        Scene before;
        EXPECT_FALSE(before.isPhysics2DContinuousChains()) << "off unless a project turns them on";
        EXPECT_FALSE(before.isPhysics2DContinuousPairs());
    }
    Physics2D::setNewSceneSweeps(true, false);
    {
        Scene made;
        EXPECT_TRUE(made.isPhysics2DContinuousChains());
        EXPECT_FALSE(made.isPhysics2DContinuousPairs());
    }
    Physics2D::setNewSceneSweeps(true, true);
    {
        Scene made;
        EXPECT_TRUE(made.isPhysics2DContinuousChains());
        EXPECT_TRUE(made.isPhysics2DContinuousPairs());
        // what its world steps with: the settings the PhysicsSystem holds
        EXPECT_TRUE(made.getSystem<PhysicsSystem>()->getWorldSettings2D().continuousChains);
    }
    Physics2D::setNewSceneSweeps(false, false);
}

}  // namespace Physics2DWorldSettingsTest_cpp
