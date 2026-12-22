// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Launch Pads, Area and Surface Effectors and the trajectory sweep in physics worlds
// (docs/specs/physics-gameplay-volumes.md AC2-AC4): a pad throws a body (2D, 3D) and a Character
// Controller onto its target, holds its refire delay and layers and tells onLaunched; an Area
// Effector pushes what touches it by F / m, its mask, drag and force target; a Surface Effector
// carries a box at its speed; a controller is pushed only when it opts in; a disabled effector
// records nothing; predictTrajectory finds the wall the arc meets.

#include "Engine.h"
#include "Input.h"
#include "LogCapture.h"
#include "Scene.h"
#include "component/CharacterCollision.h"
#include "component/CharacterController2DComponent.h"
#include "component/CharacterControllerComponent.h"
#include "component/EffectorComponents.h"
#include "component/LaunchPadComponent.h"
#include "component/Rigidbody2DComponent.h"
#include "component/RigidbodyComponent.h"
#include "component/Transform.h"
#include "object/physics/CharacterController.h"
#include "object/physics/CharacterController2D.h"
#include "object/physics/Rigidbody.h"
#include "object/physics/Rigidbody2D.h"
#include "physics/ContactTracker.h"
#include "physics/PhysicsQueries2D.h"
#include "physics/PhysicsQueries3D.h"
#include "physics/PhysicsVolumes.h"
#include "physics/WorldSettings.h"
#include "registry/PhysicsLayers.h"
#include "subsystem/PhysicsSystem.h"
#include "subsystem/RenderSystem.h"
#include "../ecs/EcsTestUtil.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace PhysicsVolumesTest_cpp {

using namespace jasperengine;

namespace {

    constexpr float VOLUME_DT = 1.0f / 60.0f;
    // the 2D world's points a metre
    constexpr float M = 64.0f;

    class PhysicsVolumesTest : public ::testing::Test {
    protected:
        std::unique_ptr<Scene> scene;
        PhysicsSystem* physics = nullptr;
        float updateTime = 0.0f;

        void SetUp() override{
            updateTime = Engine::getUpdateTime();
            Engine::setUpdateTime(VOLUME_DT);
            scene = std::make_unique<Scene>();
            test::disableSubSystems(*scene);
            scene->getScheduler().setEnabled("PhysicsSystem", true);
            physics = scene->getSystem<PhysicsSystem>().get();
            physics->setGravity3D(0.0f, -9.81f, 0.0f);
            physics->setPointsToMeterScale2D(M);
            physics->setGravity2D(0.0f, -9.81f);
        }

        void TearDown() override{
            scene.reset();
            Engine::setUpdateTime(updateTime);
        }

        Entity at(Vector3 position){
            const Entity entity = test::makeTransformEntity(*scene);
            Transform& transform = scene->getComponent<Transform>(entity);
            transform.position = position;
            transform.needUpdate = true;
            return entity;
        }

        static Collider3D box3D(Vector3 size, bool trigger = false, Vector3 center = Vector3(0, 0, 0)){
            Collider3D collider;
            collider.type = Collider3DType::BOX;
            collider.width = size.x;
            collider.height = size.y;
            collider.depth = size.z;
            collider.isTrigger = trigger;
            collider.position = center;
            return collider;
        }

        Entity body3D(Vector3 position, std::vector<Collider3D> colliders, BodyType type){
            const Entity entity = at(position);
            RigidbodyComponent rigidbody;
            rigidbody.type = type;
            rigidbody.colliders = std::move(colliders);
            rigidbody.linearDamping = 0.0f;
            rigidbody.angularDamping = 0.0f;
            scene->addComponent<RigidbodyComponent>(entity, rigidbody);
            return entity;
        }

        // a dynamic 1 m cube of 2 kg
        Entity crate3D(Vector3 position){
            Collider3D collider = box3D(Vector3(1, 1, 1));
            collider.density = 2.0f;
            return body3D(position, {collider}, BodyType::DYNAMIC);
        }

        // a box of a size (metres) centred at a position (metres), 2D
        Entity box2D(Vector2 position, Vector2 size, BodyType type, bool sensor = false, float density = 1.0f){
            const Entity entity = at(Vector3(position.x * M, position.y * M, 0.0f));
            Rigidbody2DComponent rigidbody;
            rigidbody.type = type;
            rigidbody.colliders.resize(1);
            rigidbody.colliders[0].type = Collider2DType::POLYGON;
            rigidbody.colliders[0].pointA = Vector2(-size.x * 0.5f * M, -size.y * 0.5f * M);
            rigidbody.colliders[0].pointB = Vector2(size.x * 0.5f * M, size.y * 0.5f * M);
            rigidbody.colliders[0].sensor = sensor;
            rigidbody.colliders[0].density = density;
            scene->addComponent<Rigidbody2DComponent>(entity, rigidbody);
            return entity;
        }

        void step(){
            auto transforms = scene->getComponentArray<Transform>();
            for (size_t i = 0; i < transforms->size(); i++){
                Transform& transform = transforms->getComponentFromIndex(i);
                if (transform.needUpdate)
                    scene->getSystem<RenderSystem>()->updateTransform(transform, transforms->getEntity(i));
            }
            scene->fixedUpdate(VOLUME_DT);
        }

        void run(int steps){
            for (int i = 0; i < steps; i++) step();
        }

        Vector3 centre3D(Entity entity){
            return Rigidbody(scene.get(), entity).getCenterOfMassPosition();
        }

        Vector2 centre2D(Entity entity){
            const Rigidbody2DComponent& body = scene->getComponent<Rigidbody2DComponent>(entity);
            const b2Vec2 centre = b2Body_GetWorldCenterOfMass(body.body);
            return Vector2(centre.x * M, centre.y * M);
        }

        // the nearest a body comes to a point over the next steps
        template<typename Centre>
        float nearestOver(int steps, const Vector3& target, Centre centre){
            float nearest = 1.0e9f;
            for (int i = 0; i < steps; i++){
                step();
                nearest = std::min(nearest, (centre() - target).length());
            }
            return nearest;
        }
    };

}

// ============================================================================================ Launch Pad

TEST_F(PhysicsVolumesTest, LaunchPadLandsABodyOnItsTargetIn3D){
    physics->setGravity3D(0.0f, -9.81f, 0.0f);
    for (LaunchMode mode : {LaunchMode::FIXED_FLIGHT_TIME, LaunchMode::FIXED_SPEED_LOW_ARC, LaunchMode::FIXED_SPEED_HIGH_ARC}){
        scene = std::make_unique<Scene>();
        test::disableSubSystems(*scene);
        scene->getScheduler().setEnabled("PhysicsSystem", true);
        physics = scene->getSystem<PhysicsSystem>().get();
        physics->setGravity3D(0.0f, -9.81f, 0.0f);
        const Entity pad = body3D(Vector3(0, 0, 0), {box3D(Vector3(2, 1, 2), true)}, BodyType::STATIC);
        LaunchPadComponent launch;
        launch.targetOffset = Vector3(10.0f, 2.0f, 0.0f);
        launch.mode = mode;
        launch.flightTime = 1.0f;
        launch.speed = 15.0f;
        launch.refireDelay = 100.0f;
        scene->addComponent<LaunchPadComponent>(pad, launch);
        const Entity crate = crate3D(Vector3(0, 0.2f, 0));
        // linear damping as bodies have it by default: compensated
        scene->getComponent<RigidbodyComponent>(crate).linearDamping = 0.05f;
        int waited = 0;
        while (scene->getComponent<LaunchPadComponent>(pad).runtime.launches == 0 && waited < 10){
            step();
            waited++;
        }
        ASSERT_EQ(scene->getComponent<LaunchPadComponent>(pad).runtime.launches, 1u) << "the crate in the pad's trigger is launched";
        const float nearest = nearestOver(240, Vector3(10.0f, 2.0f, 0.0f), [&]{ return centre3D(crate); });
        EXPECT_LT(nearest, 0.05f) << "mode " << (int)mode;
        EXPECT_EQ(scene->getComponent<LaunchPadComponent>(pad).runtime.launches, 1u) << "once";
    }
}

TEST_F(PhysicsVolumesTest, LaunchPadLandsABodyOnItsTargetIn2D){
    const Entity pad = box2D(Vector2(0, 0), Vector2(2, 1), BodyType::STATIC, true);
    LaunchPad2DComponent launch;
    launch.targetOffset = Vector2(8.0f * M, 1.0f * M);
    launch.flightTime = 1.2f;
    launch.refireDelay = 100.0f;
    scene->addComponent<LaunchPad2DComponent>(pad, launch);
    const Entity crate = box2D(Vector2(0, 0.2f), Vector2(0.5f, 0.5f), BodyType::DYNAMIC);
    run(3);
    ASSERT_EQ(scene->getComponent<LaunchPad2DComponent>(pad).runtime.launches, 1u);
    const float nearest = nearestOver(240, Vector3(8.0f * M, 1.0f * M, 0.0f), [&]{
        const Vector2 c = centre2D(crate);
        return Vector3(c.x, c.y, 0.0f);
    });
    EXPECT_LT(nearest, 2.0f) << "within two points";
}

TEST_F(PhysicsVolumesTest, LaunchPadFixedSpeedArcsIn2D){
    // the same target by the low and the high arc at 12 m/s (the least is about 6.7 m/s at half gravity)
    for (LaunchMode mode : {LaunchMode::FIXED_SPEED_LOW_ARC, LaunchMode::FIXED_SPEED_HIGH_ARC}){
        scene = std::make_unique<Scene>();
        test::disableSubSystems(*scene);
        scene->getScheduler().setEnabled("PhysicsSystem", true);
        physics = scene->getSystem<PhysicsSystem>().get();
        physics->setPointsToMeterScale2D(M);
        physics->setGravity2D(0.0f, -9.81f);
        const Entity pad = box2D(Vector2(0, 0), Vector2(2, 1), BodyType::STATIC, true);
        LaunchPad2DComponent launch;
        launch.targetOffset = Vector2(8.0f * M, 1.0f * M);
        launch.mode = mode;
        launch.speed = 12.0f * M;
        launch.refireDelay = 100.0f;
        scene->addComponent<LaunchPad2DComponent>(pad, launch);
        const Entity crate = box2D(Vector2(0, 0.2f), Vector2(0.5f, 0.5f), BodyType::DYNAMIC);
        // its own gravity scale: the solve uses it
        scene->getComponent<Rigidbody2DComponent>(crate).gravityScale = 0.5f;
        run(3);
        const LaunchPadRuntime& runtime = scene->getComponent<LaunchPad2DComponent>(pad).runtime;
        ASSERT_EQ(runtime.launches, 1u) << "mode " << (int)mode;
        EXPECT_TRUE(runtime.reachable);
        const float nearest = nearestOver(300, Vector3(8.0f * M, 1.0f * M, 0.0f), [&]{
            const Vector2 c = centre2D(crate);
            return Vector3(c.x, c.y, 0.0f);
        });
        EXPECT_LT(nearest, 2.0f) << "within two points, mode " << (int)mode;
    }
}

// The pad's own solve (what the Inspector, its Fix and query_physics show) is a default body's:
// its linear damping and Jolt's collision steps. A pad fixed to the speed it asks for throws a
// default-damped crate onto the target with Collision Steps 2.
TEST_F(PhysicsVolumesTest, LaunchPadFixReachesWithDampingAndCollisionSteps){
    ScenePhysics3DSettings settings = physics->getWorldSettings3D();
    settings.collisionSteps = 2;
    physics->setWorldSettings3D(settings);
    physics->setGravity3D(0.0f, -9.81f, 0.0f);
    const Entity pad = body3D(Vector3(0, 0, 0), {box3D(Vector3(2, 1, 2), true)}, BodyType::STATIC);
    LaunchPadComponent launch;
    launch.targetOffset = Vector3(30.0f, 0.0f, 0.0f);
    launch.mode = LaunchMode::FIXED_SPEED_LOW_ARC;
    launch.speed = 5.0f;
    launch.refireDelay = 100.0f;
    scene->addComponent<LaunchPadComponent>(pad, launch);
    step();
    LaunchSolution shown;
    Vector3 from;
    Vector3 target;
    ASSERT_TRUE(PhysicsVolumes::padThrow(scene.get(), pad, false, shown, from, target));
    EXPECT_FALSE(shown.reachable);
    // with drag the least speed is above the drag-free sqrt(g d)
    EXPECT_GT(shown.minSpeed, std::sqrt(9.81f * 30.0f) * 1.005f);
    // the Inspector's Fix: the least speed rounded up to the next tenth
    const float fixed = std::ceil(shown.minSpeed * 10.0f) / 10.0f;
    scene->getComponent<LaunchPadComponent>(pad).speed = fixed;
    ASSERT_TRUE(PhysicsVolumes::padThrow(scene.get(), pad, false, shown, from, target));
    EXPECT_TRUE(shown.reachable);

    const Entity crate = crate3D(Vector3(0, 0.2f, 0));
    scene->getComponent<RigidbodyComponent>(crate).linearDamping = RigidbodyComponent().linearDamping;
    int waited = 0;
    while (scene->getComponent<LaunchPadComponent>(pad).runtime.launches == 0 && waited < 10){
        step();
        waited++;
    }
    ASSERT_EQ(scene->getComponent<LaunchPadComponent>(pad).runtime.launches, 1u);
    EXPECT_TRUE(scene->getComponent<LaunchPadComponent>(pad).runtime.reachable) << "the readout says what the crate got";
    const float nearest = nearestOver(300, target, [&]{ return centre3D(crate); });
    EXPECT_LT(nearest, 0.05f) << "lands where the prediction puts it";
}

TEST_F(PhysicsVolumesTest, LaunchPadLaunchesACharacterController){
    body3D(Vector3(0, -0.5f, 0), {box3D(Vector3(40, 1, 40))}, BodyType::STATIC);
    const Entity pad = body3D(Vector3(0, 0.5f, 0), {box3D(Vector3(2, 1, 2), true)}, BodyType::STATIC);
    LaunchPadComponent launch;
    // the capsule's centre lands there: feet on the ground
    launch.targetOffset = Vector3(8.0f, 0.4f, 0.0f);
    launch.flightTime = 1.0f;
    launch.refireDelay = 100.0f;
    scene->addComponent<LaunchPadComponent>(pad, launch);
    const Entity character = at(Vector3(0, 0.9f, 0));
    CharacterControllerComponent controller;
    controller.radius = 0.4f;
    controller.height = 1.8f;
    scene->addComponent<CharacterControllerComponent>(character, controller);
    run(3);
    ASSERT_EQ(scene->getComponent<LaunchPadComponent>(pad).runtime.launches, 1u);
    EXPECT_TRUE(scene->getComponent<CharacterControllerComponent>(character).isLaunched);
    run(120);
    const CharacterControllerComponent& after = scene->getComponent<CharacterControllerComponent>(character);
    const Transform& transform = scene->getComponent<Transform>(character);
    EXPECT_NEAR(transform.worldPosition.x, 8.0f, 0.3f);
    EXPECT_FALSE(after.isLaunched) << "landed";
    EXPECT_TRUE(after.isGrounded);
}

TEST_F(PhysicsVolumesTest, LaunchPadRefireDelayLayersAndOnLaunched){
    physics->setGravity3D(0.0f, -9.81f, 0.0f);
    // up and back down into the trigger, onto a floor: launched again only past the delay
    body3D(Vector3(0, -0.5f, 0), {box3D(Vector3(20, 1, 20))}, BodyType::STATIC);
    const Entity pad = body3D(Vector3(0, 0, 0), {box3D(Vector3(6, 1, 2), true)}, BodyType::STATIC);
    LaunchPadComponent launch;
    launch.targetOffset = Vector3(0.0f, 0.5f, 0.0f);
    launch.flightTime = 0.5f;
    launch.refireDelay = 1.5f;
    scene->addComponent<LaunchPadComponent>(pad, launch);
    int heard = 0;
    Entity heardBody = NULL_ENTITY;
    scene->getComponent<LaunchPadComponent>(pad).onLaunched.add("test", std::function<void(Entity, Vector3)>([&](Entity launched, Vector3 velocity){
        heard++;
        heardBody = launched;
        EXPECT_GT(velocity.y, 0.0f);
    }));
    const Entity crate = crate3D(Vector3(-1.5f, 0.5f, 0));
    // on a layer the pad does not launch, in its trigger too
    const Entity other = crate3D(Vector3(1.5f, 0.5f, 0));
    scene->setEntityLayer(other, 3);
    scene->getComponent<LaunchPadComponent>(pad).layers = ~(1u << 3);
    run(150);
    const uint32_t launches = scene->getComponent<LaunchPadComponent>(pad).runtime.launches;
    // 2.5 s: launched at the start and once more after the 1.5 s delay, not at every landing (0.5 s)
    EXPECT_EQ(launches, 2u);
    EXPECT_EQ(heard, (int)launches) << "onLaunched for each launch, after the step";
    EXPECT_EQ(heardBody, crate);
    EXPECT_EQ(scene->getComponent<LaunchPadComponent>(pad).runtime.launchedAt.count(other), 0u);
}

TEST_F(PhysicsVolumesTest, LaunchPad2DRefireDelayLayersAndACharacter){
    box2D(Vector2(0, -0.5f), Vector2(40, 1), BodyType::STATIC);
    const Entity pad = box2D(Vector2(0, 0.5f), Vector2(6, 1), BodyType::STATIC, true);
    LaunchPad2DComponent launch;
    launch.targetOffset = Vector2(0.0f, 0.5f * M);
    launch.flightTime = 0.5f;
    launch.refireDelay = 1.5f;
    scene->addComponent<LaunchPad2DComponent>(pad, launch);
    int heard = 0;
    scene->getComponent<LaunchPad2DComponent>(pad).onLaunched.add("test", std::function<void(Entity, Vector2)>([&](Entity, Vector2 velocity){
        heard++;
        EXPECT_GT(velocity.y, 0.0f);
    }));
    const Entity crate = box2D(Vector2(-1.5f, 0.5f), Vector2(0.5f, 0.5f), BodyType::DYNAMIC);
    const Entity other = box2D(Vector2(1.5f, 0.5f), Vector2(0.5f, 0.5f), BodyType::DYNAMIC);
    scene->setEntityLayer(other, 3);
    scene->getComponent<LaunchPad2DComponent>(pad).layers = ~(1u << 3);
    run(150);
    const LaunchPadRuntime& runtime = scene->getComponent<LaunchPad2DComponent>(pad).runtime;
    EXPECT_EQ(runtime.launchedAt.count(crate), 1u);
    EXPECT_EQ(runtime.launches, 2u) << "at the start and once more past the delay";
    EXPECT_EQ(heard, (int)runtime.launches);
    EXPECT_EQ(runtime.launchedAt.count(other), 0u) << "not on its layers";
}

TEST_F(PhysicsVolumesTest, LaunchPad2DLaunchesACharacterController){
    box2D(Vector2(0, -0.5f), Vector2(40, 1), BodyType::STATIC);
    const Entity pad = box2D(Vector2(0, 0.5f), Vector2(2, 1), BodyType::STATIC, true);
    LaunchPad2DComponent launch;
    // the capsule's centre (1 m up its 2 m height) lands there: feet on the ground
    launch.targetOffset = Vector2(6.0f * M, 0.52f * M);
    launch.flightTime = 1.0f;
    launch.refireDelay = 100.0f;
    scene->addComponent<LaunchPad2DComponent>(pad, launch);
    const Entity character = at(Vector3(0, 1.02f * M, 0));
    scene->addComponent<CharacterController2DComponent>(character, CharacterController2DComponent{});
    run(3);
    ASSERT_EQ(scene->getComponent<LaunchPad2DComponent>(pad).runtime.launches, 1u);
    EXPECT_TRUE(scene->getComponent<CharacterController2DComponent>(character).isLaunched);
    run(120);
    EXPECT_NEAR(scene->getComponent<Transform>(character).worldPosition.x, 6.0f * M, 0.3f * M);
    EXPECT_FALSE(scene->getComponent<CharacterController2DComponent>(character).isLaunched) << "landed";
}

TEST_F(PhysicsVolumesTest, LaunchPadOutOfReachWarnsOnce){
    const Entity pad = body3D(Vector3(0, 0, 0), {box3D(Vector3(2, 1, 2), true)}, BodyType::STATIC);
    LaunchPadComponent launch;
    launch.targetOffset = Vector3(30.0f, 0.0f, 0.0f);
    launch.mode = LaunchMode::FIXED_SPEED_LOW_ARC;
    launch.speed = 5.0f;
    launch.refireDelay = 0.1f;
    scene->addComponent<LaunchPadComponent>(pad, launch);
    crate3D(Vector3(0, 0.2f, 0));
    crate3D(Vector3(0.5f, 0.2f, 0));
    test::LogCapture log;
    run(10);
    EXPECT_EQ(log.count(D_LOG_WARN, "out of reach"), 1u);
    const LaunchPadComponent& after = scene->getComponent<LaunchPadComponent>(pad);
    // the readout: what the last crate thrown got (from where it was then, no damping)
    EXPECT_FALSE(after.runtime.reachable);
    EXPECT_GT(after.runtime.minSpeed, 15.0f);
    // the pad's own solve (the Inspector's): a default body's damping asks a little more than sqrt(g d)
    LaunchSolution shown;
    Vector3 from, target;
    ASSERT_TRUE(PhysicsVolumes::padThrow(scene.get(), pad, false, shown, from, target));
    EXPECT_FALSE(shown.reachable);
    EXPECT_GT(shown.minSpeed, std::sqrt(9.81f * 30.0f));
    EXPECT_LT(shown.minSpeed, std::sqrt(9.81f * 30.0f) * 1.1f);
}

// ============================================================================================ Area Effector

TEST_F(PhysicsVolumesTest, AreaEffectorPushesByForceOverMassIn3D){
    physics->setGravity3D(0.0f, 0.0f, 0.0f);
    const Entity effector = body3D(Vector3(0, 0, 0), {box3D(Vector3(40, 40, 40), true)}, BodyType::STATIC);
    AreaEffectorComponent area;
    area.useGlobalDirection = true;
    area.forceDirection = Vector3(1, 0, 0);
    area.forceMagnitude = 10.0f;
    scene->addComponent<AreaEffectorComponent>(effector, area);
    const Entity crate = crate3D(Vector3(0, 0, 0));
    // the first step finds the pair, the next 60 push: 10 N on 2 kg for 1 s
    run(61);
    const Vector3 velocity = Rigidbody(scene.get(), crate).getLinearVelocity();
    EXPECT_NEAR(velocity.x, 5.0f, 5.0f * 0.02f);
    EXPECT_NEAR(velocity.y, 0.0f, 1.0e-3f);
    // the readouts
    const std::vector<Entity> acting = physics->getVolumes().effectorsOn(crate);
    ASSERT_EQ(acting.size(), 1u);
    EXPECT_EQ(acting[0], effector);
    const AreaEffectorComponent& after = scene->getComponent<AreaEffectorComponent>(effector);
    ASSERT_EQ(after.runtime.bodies.size(), 1u);
    EXPECT_EQ(after.runtime.bodies[0], crate);
}

TEST_F(PhysicsVolumesTest, AreaEffectorPushesByForceOverMassIn2D){
    physics->setGravity2D(0.0f, 0.0f);
    const Entity effector = box2D(Vector2(0, 0), Vector2(40, 40), BodyType::STATIC, true);
    AreaEffector2DComponent area;
    area.useGlobalAngle = true;
    area.forceAngle = 0.0f;
    area.forceMagnitude = 10.0f;
    scene->addComponent<AreaEffector2DComponent>(effector, area);
    // 1 m x 1 m of density 2: 2 kg
    const Entity crate = box2D(Vector2(0, 0), Vector2(1, 1), BodyType::DYNAMIC, false, 2.0f);
    run(61);
    const Vector2 velocity = Rigidbody2D(scene.get(), crate).getLinearVelocity();
    EXPECT_NEAR(velocity.x / M, 5.0f, 5.0f * 0.02f);
    EXPECT_NEAR(velocity.y / M, 0.0f, 1.0e-3f);
    ASSERT_EQ(physics->getVolumes().effectorsOn(crate).size(), 1u);
}

TEST_F(PhysicsVolumesTest, AreaEffectorMaskDragAndForceTarget){
    physics->setGravity3D(0.0f, 0.0f, 0.0f);
    const Entity effector = body3D(Vector3(0, 0, 0), {box3D(Vector3(40, 40, 40), true)}, BodyType::STATIC);
    AreaEffectorComponent area;
    area.useGlobalDirection = true;
    area.forceDirection = Vector3(0, 0, 1);
    area.forceMagnitude = 10.0f;
    area.useColliderMask = true;
    area.colliderMask = ~(1u << 4);
    area.forceTarget = EffectorForceTarget::COLLIDER;
    scene->addComponent<AreaEffectorComponent>(effector, area);
    const Entity masked = crate3D(Vector3(-10, 0, 0));
    scene->setEntityLayer(masked, 4);
    // two colliders across the effector's edge (x = 20): the force at the one inside, off the
    // centre of mass: it turns
    Collider3D left = box3D(Vector3(1, 1, 1), false, Vector3(-1, 0, 0));
    Collider3D right = box3D(Vector3(1, 1, 1), false, Vector3(1, 0, 0));
    left.density = right.density = 1.0f;
    const Entity turned = body3D(Vector3(20, 0, 0), {left, right}, BodyType::DYNAMIC);
    run(30);
    EXPECT_NEAR(Rigidbody(scene.get(), masked).getLinearVelocity().length(), 0.0f, 1.0e-4f) << "not on the Collider Mask";
    EXPECT_GT(Rigidbody(scene.get(), turned).getLinearVelocity().z, 0.5f) << "pushed";
    EXPECT_GT(Rigidbody(scene.get(), turned).getAngularVelocity().length(), 0.01f) << "Force Target Collider turns it";

    // drag slows: 1/s over a second takes about two thirds off
    scene->getComponent<AreaEffectorComponent>(effector).forceMagnitude = 0.0f;
    scene->getComponent<AreaEffectorComponent>(effector).drag = 1.0f;
    Rigidbody(scene.get(), turned).setLinearVelocity(Vector3(-5, 0, 0));
    Rigidbody(scene.get(), turned).setAngularVelocity(Vector3(0, 0, 0));
    run(60);
    const float speed = Rigidbody(scene.get(), turned).getLinearVelocity().length();
    EXPECT_GT(speed, 1.7f);
    EXPECT_LT(speed, 2.0f);
}

TEST_F(PhysicsVolumesTest, AreaEffector2DMaskDragAndForceTarget){
    physics->setGravity2D(0.0f, 0.0f);
    const Entity effector = box2D(Vector2(0, 0), Vector2(40, 40), BodyType::STATIC, true);
    AreaEffector2DComponent area;
    area.useGlobalAngle = true;
    area.forceAngle = 90.0f;
    area.forceMagnitude = 10.0f;
    area.useColliderMask = true;
    area.colliderMask = ~(1u << 4);
    area.forceTarget = EffectorForceTarget::COLLIDER;
    scene->addComponent<AreaEffector2DComponent>(effector, area);
    const Entity masked = box2D(Vector2(-10, 0), Vector2(1, 1), BodyType::DYNAMIC);
    scene->setEntityLayer(masked, 4);
    // Force Target Collider: pushed at its collider's centre (a box half in, on the edge)
    const Entity turned = box2D(Vector2(20, 0), Vector2(1, 1), BodyType::DYNAMIC);
    run(30);
    EXPECT_NEAR(Rigidbody2D(scene.get(), masked).getLinearVelocity().length(), 0.0f, 1.0e-3f) << "not on the Collider Mask";
    EXPECT_GT(Rigidbody2D(scene.get(), turned).getLinearVelocity().y, 0.1f * M) << "pushed";

    // drag slows: 1/s over a second takes about two thirds off
    scene->getComponent<AreaEffector2DComponent>(effector).forceMagnitude = 0.0f;
    scene->getComponent<AreaEffector2DComponent>(effector).drag = 1.0f;
    const Entity slowed = box2D(Vector2(0, 0), Vector2(1, 1), BodyType::DYNAMIC);
    step();
    Rigidbody2D(scene.get(), slowed).setLinearVelocity(Vector2(5.0f * M, 0.0f));
    run(60);
    const float speed = Rigidbody2D(scene.get(), slowed).getLinearVelocity().length() / M;
    EXPECT_GT(speed, 1.7f);
    EXPECT_LT(speed, 2.0f);
}

// forceVariation is the same for the same step, body and effector, and stays within [-1, 1]
TEST_F(PhysicsVolumesTest, VariationIsRepeatableAndBounded){
    float low = 1.0f, high = -1.0f;
    for (uint32_t step = 0; step < 2000; step++){
        const float value = PhysicsVolumes::variation(step, (Entity)(step % 17 + 1), 5);
        EXPECT_EQ(value, PhysicsVolumes::variation(step, (Entity)(step % 17 + 1), 5));
        low = std::min(low, value);
        high = std::max(high, value);
    }
    EXPECT_GE(low, -1.0f);
    EXPECT_LE(high, 1.0f);
    EXPECT_LT(low, -0.9f) << "it spans the range";
    EXPECT_GT(high, 0.9f);
}

TEST_F(PhysicsVolumesTest, DisabledEffectorRecordsNothing){
    physics->setGravity3D(0.0f, 0.0f, 0.0f);
    const Entity effector = body3D(Vector3(0, 0, 0), {box3D(Vector3(40, 40, 40), true)}, BodyType::STATIC);
    AreaEffectorComponent area;
    area.enabled = false;
    area.forceMagnitude = 50.0f;
    scene->addComponent<AreaEffectorComponent>(effector, area);
    const Entity crate = crate3D(Vector3(0, 0, 0));
    // at rest long enough to sleep (a sleeping body makes no contact)
    run(150);
    EXPECT_TRUE(Rigidbody(scene.get(), crate).isSleeping()) << "asleep before the effector comes on";
    EXPECT_EQ(scene->getComponent<RigidbodyComponent>(effector).listenerMask & PhysicsCallbacks::VOLUME_3D, 0);
    EXPECT_TRUE(physics->getContactTracker3D().getPairsOf(effector).empty()) << "no pair recorded for a disabled effector";
    EXPECT_NEAR(Rigidbody(scene.get(), crate).getLinearVelocity().length(), 0.0f, 1.0e-4f);

    // switched on: the bit, the pair and the push follow within a few steps
    scene->getComponent<AreaEffectorComponent>(effector).enabled = true;
    run(10);
    EXPECT_NE(scene->getComponent<RigidbodyComponent>(effector).listenerMask & PhysicsCallbacks::VOLUME_3D, 0);
    EXPECT_FALSE(physics->getContactTracker3D().getPairsOf(effector).empty());
    EXPECT_GT(Rigidbody(scene.get(), crate).getLinearVelocity().length(), 0.1f);
}

// ============================================================================================ Surface Effector

TEST_F(PhysicsVolumesTest, SurfaceEffectorCarriesABoxIn3D){
    Collider3D floor = box3D(Vector3(60, 1, 60));
    const Entity belt = body3D(Vector3(0, -0.5f, 0), {floor}, BodyType::STATIC);
    scene->getComponent<RigidbodyComponent>(belt).friction = 0.0f;
    SurfaceEffectorComponent surface;
    surface.speed = 3.0f;
    surface.forceScale = 0.2f;
    surface.direction = Vector3(1, 0, 0);
    scene->addComponent<SurfaceEffectorComponent>(belt, surface);
    const Entity crate = crate3D(Vector3(0, 0.5f, 0));
    scene->getComponent<RigidbodyComponent>(crate).friction = 0.0f;
    run(120);
    const Vector3 velocity = Rigidbody(scene.get(), crate).getLinearVelocity();
    EXPECT_NEAR(velocity.x, 3.0f, 0.1f);
    EXPECT_NEAR(velocity.z, 0.0f, 0.05f);
}

TEST_F(PhysicsVolumesTest, SurfaceEffectorCarriesABoxIn2D){
    const Entity belt = box2D(Vector2(0, -0.5f), Vector2(60, 1), BodyType::STATIC);
    scene->getComponent<Rigidbody2DComponent>(belt).colliders[0].friction = 0.0f;
    SurfaceEffector2DComponent surface;
    surface.speed = 3.0f * M;
    surface.forceScale = 0.2f;
    scene->addComponent<SurfaceEffector2DComponent>(belt, surface);
    const Entity crate = box2D(Vector2(0, 0.5f), Vector2(1, 1), BodyType::DYNAMIC);
    scene->getComponent<Rigidbody2DComponent>(crate).colliders[0].friction = 0.0f;
    run(120);
    const Vector2 velocity = Rigidbody2D(scene.get(), crate).getLinearVelocity();
    EXPECT_NEAR(velocity.x / M, 3.0f, 0.1f) << "positive speed: right along a floor";
}

// ============================================================================================ Controllers

TEST_F(PhysicsVolumesTest, ControllerIsPushedOnlyWhenItOptsIn){
    body3D(Vector3(0, -0.5f, 0), {box3D(Vector3(60, 1, 60))}, BodyType::STATIC);
    const Entity effector = body3D(Vector3(0, 1, 0), {box3D(Vector3(60, 2, 60), true)}, BodyType::STATIC);
    AreaEffectorComponent area;
    area.useGlobalDirection = true;
    area.forceDirection = Vector3(1, 0, 0);
    area.forceMagnitude = 70.0f;
    scene->addComponent<AreaEffectorComponent>(effector, area);
    auto character = [&](float z, bool optIn){
        const Entity entity = at(Vector3(0, 0.9f, z));
        CharacterControllerComponent controller;
        controller.radius = 0.4f;
        controller.height = 1.8f;
        controller.affectedByEffectors = optIn;
        scene->addComponent<CharacterControllerComponent>(entity, controller);
        return entity;
    };
    const Entity pushed = character(-5.0f, true);
    const Entity kept = character(5.0f, false);
    run(61);
    // 70 N on 70 kg for a second: 1 m/s, about half a metre covered
    EXPECT_NEAR(scene->getComponent<CharacterControllerComponent>(pushed).externalVelocity.x, 1.0f, 0.05f);
    EXPECT_GT(scene->getComponent<Transform>(pushed).worldPosition.x, 0.4f);
    EXPECT_NEAR(scene->getComponent<Transform>(kept).worldPosition.x, 0.0f, 1.0e-3f);
    ASSERT_EQ(physics->getVolumes().effectorsOn(pushed).size(), 1u);
    EXPECT_TRUE(physics->getVolumes().effectorsOn(kept).empty());
}

// R17 with the scene's last effector gone: the push stops (a destroyed fan, a destroyed conveyor)
TEST_F(PhysicsVolumesTest, ControllerPushEndsWhenTheLastEffectorIsDestroyed){
    body3D(Vector3(0, -0.5f, 0), {box3D(Vector3(60, 1, 60))}, BodyType::STATIC);
    auto character = [&](Vector3 position){
        const Entity entity = at(position);
        CharacterControllerComponent controller;
        controller.radius = 0.4f;
        controller.height = 1.8f;
        controller.affectedByEffectors = true;
        scene->addComponent<CharacterControllerComponent>(entity, controller);
        return entity;
    };

    // a fan pushing up
    const Entity fan = body3D(Vector3(0, 3, 0), {box3D(Vector3(4, 6, 4), true)}, BodyType::STATIC);
    AreaEffectorComponent area;
    area.useGlobalDirection = true;
    area.forceDirection = Vector3(0, 1, 0);
    area.forceMagnitude = 1400.0f;
    scene->addComponent<AreaEffectorComponent>(fan, area);
    const Entity flyer = character(Vector3(0, 1.0f, 0));
    run(30);
    ASSERT_GT(scene->getComponent<CharacterControllerComponent>(flyer).externalVelocity.y, 1.0f) << "the fan lifts it";
    scene->destroyEntity(fan);
    run(90);
    const float height = scene->getComponent<Transform>(flyer).worldPosition.y;
    run(30);
    EXPECT_LE(scene->getComponent<CharacterControllerComponent>(flyer).externalVelocity.y, 0.0f) << "no push without the fan";
    EXPECT_LE(scene->getComponent<Transform>(flyer).worldPosition.y, height + 1.0e-3f) << "it stops rising";
    scene->destroyEntity(flyer);

    // a conveyor under a walking character (simpleMove each step keeps it grounded; called in the
    // fixed phase, as from onFixedUpdate, so its step is the fixed one and not whatever frame delta
    // an earlier test left: a tiny one never grounds it)
    const Entity belt = body3D(Vector3(10, 0.05f, 0), {box3D(Vector3(4, 0.1f, 4))}, BodyType::STATIC);
    SurfaceEffectorComponent surface;
    surface.speed = 2.0f;
    surface.direction = Vector3(0, 0, 1);
    surface.forceScale = 1.0f;
    scene->addComponent<SurfaceEffectorComponent>(belt, surface);
    const Entity rider = character(Vector3(10, 1.0f, 0));
    CharacterController cc(scene.get(), rider);
    auto walk = [&](int steps){
        for (int i = 0; i < steps; i++){
            Input::beginFixedStep();
            cc.simpleMove(Vector3(0, 0, 0));
            step();
            Input::endFixedStep();
        }
    };
    walk(30);
    ASSERT_NEAR(scene->getComponent<CharacterControllerComponent>(rider).externalVelocity.z, 2.0f, 0.05f) << "the belt carries it";
    scene->destroyEntity(belt);
    walk(60);
    const float z = scene->getComponent<Transform>(rider).worldPosition.z;
    walk(60);
    EXPECT_NEAR(scene->getComponent<CharacterControllerComponent>(rider).externalVelocity.length(), 0.0f, 1.0e-4f);
    EXPECT_NEAR(scene->getComponent<Transform>(rider).worldPosition.z, z, 1.0e-3f) << "it stops sliding";
}

TEST_F(PhysicsVolumesTest, Controller2DPushEndsWhenTheLastEffectorIsDestroyed){
    physics->setGravity2D(0.0f, -9.81f);
    box2D(Vector2(0, -0.5f), Vector2(60, 1), BodyType::STATIC);
    const Entity fan = box2D(Vector2(0, 3), Vector2(4, 6), BodyType::STATIC, true);
    AreaEffector2DComponent area;
    area.useGlobalAngle = true;
    area.forceAngle = 90.0f;
    area.forceMagnitude = 1400.0f;
    scene->addComponent<AreaEffector2DComponent>(fan, area);
    const Entity flyer = at(Vector3(0, 1.0f * M, 0));
    CharacterController2DComponent controller;
    controller.affectedByEffectors = true;
    scene->addComponent<CharacterController2DComponent>(flyer, controller);
    run(30);
    ASSERT_GT(scene->getComponent<CharacterController2DComponent>(flyer).externalVelocity.y, 1.0f * M) << "the fan lifts it";
    scene->destroyEntity(fan);
    run(90);
    const float height = scene->getComponent<Transform>(flyer).worldPosition.y;
    run(30);
    EXPECT_LE(scene->getComponent<CharacterController2DComponent>(flyer).externalVelocity.y, 0.0f);
    EXPECT_LE(scene->getComponent<Transform>(flyer).worldPosition.y, height + 0.1f);
}

TEST_F(PhysicsVolumesTest, ExternalVelocityRule){
    // launched: gravity acts; landing ends it
    Vector3 velocity(2.0f, 5.0f, 0.0f);
    bool launched = true;
    PhysicsVolumes::stepExternalVelocity(velocity, Vector3(0, -10, 0), true, false, false, 0.1f);
    EXPECT_NEAR(velocity.y, 4.0f, 1.0e-5f);
    // rising off the pad, still touching it: not a landing
    PhysicsVolumes::collideExternalVelocity(velocity, launched, Vector3(2, 4, 0), CharacterCollision_Below, Vector3(0, 1, 0));
    EXPECT_TRUE(launched);
    velocity = Vector3(2.0f, -1.0f, 0.0f);
    PhysicsVolumes::collideExternalVelocity(velocity, launched, Vector3(2, 0, 0), CharacterCollision_Below, Vector3(0, 1, 0));
    EXPECT_FALSE(launched);
    EXPECT_NEAR(velocity.y, 0.0f, 1.0e-6f);
    // outside every effector, in the air: an upward push dies under gravity, horizontal kept
    velocity = Vector3(1.0f, 0.5f, 0.0f);
    PhysicsVolumes::stepExternalVelocity(velocity, Vector3(0, -10, 0), false, false, false, 0.1f);
    EXPECT_NEAR(velocity.y, 0.0f, 1.0e-6f);
    EXPECT_NEAR(velocity.x, 1.0f, 1.0e-6f);
    // a downward part is the script's gravity's
    velocity = Vector3(1.0f, -3.0f, 0.0f);
    PhysicsVolumes::stepExternalVelocity(velocity, Vector3(0, -10, 0), false, false, false, 0.1f);
    EXPECT_NEAR(velocity.y, 0.0f, 1.0e-6f);
    // on the ground, out of effectors: stopped
    PhysicsVolumes::stepExternalVelocity(velocity, Vector3(0, -10, 0), false, false, true, 0.1f);
    EXPECT_NEAR(velocity.length(), 0.0f, 1.0e-6f);
    // a wall keeps what the slide achieved
    velocity = Vector3(3.0f, 0.0f, 1.0f);
    PhysicsVolumes::collideExternalVelocity(velocity, launched, Vector3(0.0f, 0.0f, 1.0f), CharacterCollision_Sides, Vector3(0, 1, 0));
    EXPECT_NEAR(velocity.x, 0.0f, 1.0e-6f);
    EXPECT_NEAR(velocity.z, 1.0f, 1.0e-6f);
}

// ============================================================================================ Trajectory

TEST_F(PhysicsVolumesTest, PredictTrajectoryFindsTheWallIn3D){
    const Entity wall = body3D(Vector3(10, 0, 0), {box3D(Vector3(1, 20, 20))}, BodyType::STATIC);
    step();
    TrajectoryOptions options;
    options.timeStep = VOLUME_DT;
    options.maxTime = 3.0f;
    std::vector<Vector3> points;
    float time = 0.0f;
    const RayReturn hit = PhysicsQueries3D::predictTrajectory(scene.get(), Vector3(0, 0, 0), Vector3(10, 5, 0), Vector3(0, -9.81f, 0), 0.0f,
                                                              options, points, time);
    ASSERT_TRUE(hit.hit);
    EXPECT_EQ(hit.body, wall);
    EXPECT_NEAR(time, 0.95f, VOLUME_DT);
    EXPECT_NEAR(points.back().x, 9.5f, 0.02f);
    // with a radius the sphere meets it earlier
    const RayReturn sphere = PhysicsQueries3D::predictTrajectory(scene.get(), Vector3(0, 0, 0), Vector3(10, 5, 0), Vector3(0, -9.81f, 0), 0.5f,
                                                                 options, points, time);
    ASSERT_TRUE(sphere.hit);
    EXPECT_NEAR(time, 0.9f, VOLUME_DT);
    // a layer mask without its layer sees through it
    scene->setEntityLayer(wall, 6);
    QueryOptions query;
    query.layerMask = ~(1u << 6);
    run(2);
    EXPECT_FALSE(PhysicsQueries3D::predictTrajectory(scene.get(), Vector3(0, 0, 0), Vector3(10, 5, 0), Vector3(0, -9.81f, 0), 0.0f,
                                                     options, points, time, query).hit);
}

TEST_F(PhysicsVolumesTest, PredictTrajectoryFindsTheWallIn2D){
    const Entity wall = box2D(Vector2(10, 0), Vector2(1, 20), BodyType::STATIC);
    step();
    TrajectoryOptions options;
    options.timeStep = VOLUME_DT;
    options.maxTime = 3.0f;
    std::vector<Vector3> points;
    float time = 0.0f;
    const RayReturn hit = PhysicsQueries2D::predictTrajectory(scene.get(), Vector2(0, 0), Vector2(10 * M, 5 * M), Vector2(0, -9.81f * M), 0.0f,
                                                              options, points, time);
    ASSERT_TRUE(hit.hit);
    EXPECT_EQ(hit.body, wall);
    EXPECT_NEAR(time, 0.95f, VOLUME_DT);
    // a circle of half a metre meets it earlier
    ASSERT_TRUE(PhysicsQueries2D::predictTrajectory(scene.get(), Vector2(0, 0), Vector2(10 * M, 5 * M), Vector2(0, -9.81f * M), 0.5f * M,
                                                    options, points, time).hit);
    EXPECT_NEAR(time, 0.9f, VOLUME_DT);
    // a layer mask without its layer sees through it
    scene->setEntityLayer(wall, 6);
    QueryOptions query;
    query.layerMask = ~(1u << 6);
    run(2);
    EXPECT_FALSE(PhysicsQueries2D::predictTrajectory(scene.get(), Vector2(0, 0), Vector2(10 * M, 5 * M), Vector2(0, -9.81f * M), 0.0f,
                                                     options, points, time, query).hit);
}

}
