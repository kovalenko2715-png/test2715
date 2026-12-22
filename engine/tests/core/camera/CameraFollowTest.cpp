// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Camera Follow (spec 14, test 11): SmoothDamp against Unity's formula, rigid follow, the dead
// zone, bounds, look-at (useTarget cameras and rotation), the current-frame target pose, offset
// spaces, foreign writes and the frame order with the shake.

#include <gtest/gtest.h>

#include "CameraTestSupport.h"

#include "Engine.h"
#include "Scene.h"
#include "component/CameraComponent.h"
#include "component/CameraShakerComponent.h"
#include "component/RigidbodyComponent.h"
#include "component/Transform.h"
#include "object/CameraFollow.h"
#include "manager/ObjectManager.h"
#include "manager/SceneManager.h"
#include "subsystem/CameraControlSystem.h"
#include "subsystem/PhysicsSystem.h"
#include "physics/PhysicsQueryDebug.h"
#include "registry/PhysicsLayers.h"
#include "subsystem/RenderSystem.h"
#include "script/LuaBinding.h"
#include "lua.hpp"
#include "LuaBridge.h"
#include "../ecs/EcsTestUtil.h"

#include <cmath>

namespace CameraFollowTest_cpp {

using namespace jasperengine;

namespace {

    constexpr float CAMERA_FOLLOW_DT = 1.0f / 60.0f;

    // Unity's Mathf.SmoothDamp, in double, written from its documented source
    double unitySmoothDamp(double current, double target, double& velocity, double smoothTime, double dt){
        smoothTime = std::max(0.0001, smoothTime);
        const double omega = 2.0 / smoothTime;
        const double x = omega * dt;
        const double e = 1.0 / (1.0 + x + 0.48 * x * x + 0.235 * x * x * x);
        double change = current - target;
        const double originalTo = target;
        target = current - change;
        const double temp = (velocity + omega * change) * dt;
        velocity = (velocity - omega * temp) * e;
        double output = target + (change + temp) * e;
        if ((originalTo - current > 0.0) == (output > originalTo)){
            output = originalTo;
            velocity = (output - originalTo) / dt;
        }
        return output;
    }

    class Follow : public ::testing::Test {
    protected:
        Entity object(Vector3 position, Entity parent = NULL_ENTITY){
            Entity entity = scene.createEntity();
            Transform transform;
            transform.position = position;
            scene.addComponent<Transform>(entity, transform);
            if (parent != NULL_ENTITY) scene.addEntityChild(parent, entity, false);
            return entity;
        }

        Entity camera(Vector3 position, CameraType type = CameraType::CAMERA_PERSPECTIVE, bool useTarget = false){
            Entity entity = object(position);
            CameraComponent component;
            component.type = type;
            component.useTarget = useTarget;
            scene.addComponent<CameraComponent>(entity, component);
            return entity;
        }

        CameraFollowComponent& follow(Entity entity, Entity target){
            scene.addComponent<CameraFollowComponent>(entity, {});
            CameraFollowComponent& f = scene.getComponent<CameraFollowComponent>(entity);
            f.target = target;
            return f;
        }

        void step(float dt = CAMERA_FOLLOW_DT, int count = 1){
            for (int i = 0; i < count; i++) scene.getSystem<CameraControlSystem>()->step(dt, dt);
        }

        Vector3& position(Entity entity){ return scene.getComponent<Transform>(entity).position; }

        Scene scene;
    };

}

TEST(FollowMath, SmoothDampMatchesUnity){
    float velocity = 0.0f;
    double reference = 0.0;
    double referenceVelocity = 0.0;
    float value = 0.0f;
    for (int i = 0; i < 12; i++){
        value = CameraControlSystem::smoothDamp(value, 1.0f, velocity, 0.2f, 0.0f, CAMERA_FOLLOW_DT);
        reference = unitySmoothDamp(reference, 1.0, referenceVelocity, 0.2, CAMERA_FOLLOW_DT);
    }
    EXPECT_NEAR(value, reference, 1e-4);
    EXPECT_NEAR(velocity, referenceVelocity, 1e-3);
    // a max speed caps the step
    float capped = 0.0f, cappedVelocity = 0.0f;
    capped = CameraControlSystem::smoothDamp(capped, 100.0f, cappedVelocity, 0.2f, 1.0f, CAMERA_FOLLOW_DT);
    EXPECT_LT(capped, 0.2f);
}

TEST_F(Follow, DampedFollowCoversTheSmoothDampFraction){
    Entity target = object(Vector3(0, 0, 0));
    Entity cam = camera(Vector3(0, 0, 0));
    CameraFollowComponent& f = follow(cam, target);
    f.offset = Vector3(0, 0, 0);
    f.lookAt = false;
    step();                         // placed rigidly on the first update
    EXPECT_EQ(position(cam), Vector3(0, 0, 0));
    position(target) = Vector3(1, 0, 0);
    double reference = 0.0, referenceVelocity = 0.0;
    for (int i = 0; i < 12; i++){
        step();
        reference = unitySmoothDamp(reference, 1.0, referenceVelocity, 0.2, CAMERA_FOLLOW_DT);
    }
    EXPECT_NEAR(position(cam).x, reference, 1e-4);
    EXPECT_GT(position(cam).x, 0.3f);
    EXPECT_LT(position(cam).x, 0.9f);
}

TEST_F(Follow, ZeroDampingSnapsAndTheCurrentFramePoseIsUsed){
    Entity root = object(Vector3(10, 0, 0));
    Entity target = object(Vector3(1, 0, 0), root);
    Entity cam = camera(Vector3(0, 0, 0));
    CameraFollowComponent& f = follow(cam, target);
    f.damping = Vector3(0, 0, 0);
    f.offset = Vector3(0, 2, -6);
    f.lookAt = false;
    step();
    EXPECT_EQ(position(cam), Vector3(11, 2, -6));
    // moved this frame (no render update since: the cached world position is stale)
    position(root) = Vector3(20, 0, 0);
    step();
    EXPECT_EQ(position(cam), Vector3(21, 2, -6));
}

TEST_F(Follow, DeadZoneOnAnOrthographicCamera){
    Entity target = object(Vector3(0, 0, 0));
    Entity cam = camera(Vector3(0, 0, 0), CameraType::CAMERA_ORTHO);
    CameraFollowComponent& f = follow(cam, target);
    f.damping = Vector3(0, 0, 0);
    f.offset = Vector3(0, 0, 0);
    f.deadZone = Vector2(2, 2);
    f.lookAt = false;
    step();
    position(target).x = 0.9f;
    step();
    EXPECT_FLOAT_EQ(position(cam).x, 0.0f);
    position(target).x = 1.5f;
    step();
    EXPECT_FLOAT_EQ(position(cam).x, 0.5f);
    // a perspective camera ignores it
    Entity other = object(Vector3(0, 0, 0));
    Entity perspective = camera(Vector3(0, 0, 0));
    CameraFollowComponent& g = follow(perspective, other);
    g.damping = Vector3(0, 0, 0);
    g.offset = Vector3(0, 0, 0);
    g.deadZone = Vector2(2, 2);
    g.lookAt = false;
    step();
    position(other).x = 0.9f;
    step();
    EXPECT_FLOAT_EQ(position(perspective).x, 0.9f);
}

TEST_F(Follow, BoundsClamp){
    Entity target = object(Vector3(0, 0, 0));
    Entity cam = camera(Vector3(0, 0, 0));
    CameraFollowComponent& f = follow(cam, target);
    f.damping = Vector3(0, 0, 0);
    f.offset = Vector3(0, 0, 0);
    f.lookAt = false;
    f.useBounds = true;
    f.boundsMin = Vector3(-5, -1, -5);
    f.boundsMax = Vector3(5, 1, 5);
    position(target) = Vector3(30, -7, 2);
    step();
    EXPECT_EQ(position(cam), Vector3(5, -1, 2));
}

TEST_F(Follow, UseTargetCamerasAimThroughTheirTarget){
    Entity target = object(Vector3(3, 0, 0));
    Entity cam = camera(Vector3(0, 0, 0), CameraType::CAMERA_PERSPECTIVE, true);
    CameraFollowComponent& f = follow(cam, target);
    f.damping = Vector3(0, 0, 0);
    f.lookAtOffset = Vector3(0, 1, 0);
    step();
    EXPECT_EQ(scene.getComponent<CameraComponent>(cam).target, Vector3(3, 1, 0));
    // no aim: the camera keeps its view direction, the target moves with it
    f.lookAt = false;
    position(target) = Vector3(5, 0, 0);
    step();
    const CameraComponent& component = scene.getComponent<CameraComponent>(cam);
    EXPECT_EQ(component.target - position(cam), Vector3(3, 1, 0) - Vector3(3, 2, -6));
}

TEST_F(Follow, LookAtTurnsTheCameraToTheTarget){
    Entity target = object(Vector3(0, 0, 0));
    Entity cam = camera(Vector3(0, 0, 10));
    CameraFollowComponent& f = follow(cam, target);
    f.damping = Vector3(0, 0, 0);
    f.offset = Vector3(10, 0, 0);
    f.lookAtOffset = Vector3(0, 0, 0);
    f.rotationDamping = 0.0f;
    step();
    // a camera looks down its -Z
    const Vector3 forward = scene.getComponent<Transform>(cam).rotation * Vector3(0, 0, -1);
    EXPECT_NEAR(forward.x, -1.0f, 1e-5f);
    EXPECT_NEAR(forward.y, 0.0f, 1e-5f);
    EXPECT_NEAR(forward.z, 0.0f, 1e-5f);
}

TEST_F(Follow, OffsetSpacesTurnWithTheTarget){
    Entity target = object(Vector3(0, 0, 0));
    // the target faces +X (90 degrees about Y)
    const float h = 3.14159265f / 4.0f;
    scene.getComponent<Transform>(target).rotation = Quaternion(std::cos(h), 0, std::sin(h), 0);
    Entity cam = camera(Vector3(0, 0, 0));
    CameraFollowComponent& f = follow(cam, target);
    f.damping = Vector3(0, 0, 0);
    f.offset = Vector3(0, 0, -6);
    f.lookAt = false;
    f.offsetSpace = FollowOffsetSpace::TargetYaw;
    step();
    EXPECT_NEAR(position(cam).x, -6.0f, 1e-4f);
    EXPECT_NEAR(position(cam).z, 0.0f, 1e-4f);
}

TEST_F(Follow, ForeignWritesAreOverwrittenWithAWarningOnce){
    Entity target = object(Vector3(0, 0, 0));
    Entity cam = camera(Vector3(0, 0, 0));
    CameraFollowComponent& f = follow(cam, target);
    f.damping = Vector3(0, 0, 0);
    f.lookAt = false;
    step();
    cameratest::takeWarnings();
    position(cam) = Vector3(50, 50, 50);
    step();
    EXPECT_EQ(position(cam), f.offset);
    EXPECT_TRUE(scene.getComponent<CameraFollowComponent>(cam).foreignWriteDetected);
    position(cam) = Vector3(50, 50, 50);
    step();
    EXPECT_EQ(cameratest::takeWarnings().size(), 1u);
}

TEST_F(Follow, MissingTargetHoldsAndSnapPlacesRigidly){
    Entity target = object(Vector3(0, 0, 0));
    Entity cam = camera(Vector3(0, 0, 0));
    CameraFollowComponent& f = follow(cam, target);
    f.lookAt = false;
    step();
    position(target) = Vector3(100, 0, 0);
    CameraFollow(&scene, cam).snap();
    step();
    const Vector3 snapped = position(cam);
    EXPECT_EQ(snapped, Vector3(100, 0, 0) + scene.getComponent<CameraFollowComponent>(cam).offset);
    scene.destroyEntity(target);
    cameratest::takeWarnings();
    step(CAMERA_FOLLOW_DT, 3);
    EXPECT_EQ(cameratest::takeWarnings().size(), 1u);
    EXPECT_EQ(position(cam), snapped);
}

// ---- a target in the persistent (DontDestroyOnLoad) scene (lead decision with persistence)

TEST_F(Follow, FollowsATargetOfThePersistentScene){
    Scene* persistent = SceneManager::ensurePersistentScene();
    ASSERT_TRUE(persistent);
    const Entity player = persistent->createEntity();
    Transform playerTransform;
    playerTransform.position = Vector3(4, 0, 0);
    persistent->addComponent<Transform>(player, playerTransform);

    Entity cam = camera(Vector3(0, 0, 0));
    scene.addComponent<CameraFollowComponent>(cam, {});
    CameraFollow follow(&scene, cam);
    ASSERT_TRUE(follow.setTarget(persistent, player));
    follow.setDamping(Vector3(0, 0, 0));
    follow.setLookAt(false);
    follow.setOffset(Vector3(0, 1, -5));
    step();
    EXPECT_EQ(position(cam), Vector3(4, 1, -5));
    EXPECT_EQ(follow.getTargetScene(), persistent);
    persistent->getComponent<Transform>(player).position = Vector3(9, 0, 0);
    step();
    EXPECT_EQ(position(cam), Vector3(9, 1, -5));

    // another scene's GameObject is refused with a warning
    Scene other;
    const Entity stranger = other.createEntity();
    other.addComponent<Transform>(stranger, {});
    cameratest::takeWarnings();
    EXPECT_FALSE(follow.setTarget(&other, stranger));
    EXPECT_EQ(cameratest::takeWarnings().size(), 1u);
    EXPECT_EQ(follow.getTarget(), player) << "the refused target changes nothing";

    // the persistent target destroyed: the follower holds
    persistent->destroyEntity(player);
    step();
    EXPECT_EQ(position(cam), Vector3(9, 1, -5));
    SceneManager::destroyPersistentScene();
}

TEST_F(Follow, ATargetMovedToThePersistentSceneIsFollowedThere){
    Scene* persistent = SceneManager::ensurePersistentScene();
    ASSERT_TRUE(persistent);
    Entity player = object(Vector3(2, 0, 0));
    Entity cam = camera(Vector3(0, 0, 0));
    CameraFollowComponent& f = follow(cam, player);
    f.damping = Vector3(0, 0, 0);
    f.lookAt = false;
    f.offset = Vector3(0, 0, -3);
    step();
    EXPECT_EQ(position(cam), Vector3(2, 0, -3));
    // DontDestroyOnLoad(player): it moves into the persistent scene with a new id there
    const std::vector<Entity> moved = ObjectManager::moveToScene(&scene, player, persistent);
    ASSERT_FALSE(moved.empty());
    const CameraFollowComponent& after = scene.getComponent<CameraFollowComponent>(cam);
    EXPECT_TRUE(after.targetPersistent);
    EXPECT_EQ(after.target, moved[0]);
    persistent->getComponent<Transform>(moved[0]).position = Vector3(7, 0, 0);
    step();
    EXPECT_EQ(position(cam), Vector3(7, 0, -3));
    SceneManager::destroyPersistentScene();
}

#ifdef JASPERENGINE_PHYSICS_3D
// Obstacle Avoidance (indicators-camera-avoidance-stick-response R14-R19, AC9, AC10): a wall
// between the target and a rigid follower pulls it in at once and lets it out over Recover Time;
// Min Distance, the target's hierarchy, the step-down, off untouched, the shaker after it, 2D ignored
namespace {

    class FollowAvoidance : public Follow {
    protected:
        Entity body(Vector3 position, Vector3 size, Entity parent = NULL_ENTITY){
            const Entity entity = object(position, parent);
            Collider3D collider;
            collider.type = Collider3DType::BOX;
            collider.width = size.x;
            collider.height = size.y;
            collider.depth = size.z;
            RigidbodyComponent rigidbody;
            rigidbody.type = BodyType::STATIC;
            rigidbody.colliders = {collider};
            scene.addComponent<RigidbodyComponent>(entity, rigidbody);
            return entity;
        }

        void SetUp() override{
            // only the physics runs in a fixed update (the follower is stepped by hand)
            test::disableSubSystems(scene);
            scene.getScheduler().setEnabled("PhysicsSystem", true);
        }

        // the bodies made where their Transforms are (a physics step)
        void build(){
            auto transforms = scene.getComponentArray<Transform>();
            for (size_t i = 0; i < transforms->size(); i++){
                Transform& transform = transforms->getComponentFromIndex(i);
                transform.needUpdate = true;
                scene.getSystem<RenderSystem>()->updateTransform(transform, transforms->getEntity(i));
            }
            scene.fixedUpdate(CAMERA_FOLLOW_DT);
        }

        // a rigid follower 6 m behind the target's pivot (target + (0, 1, 0)), level with it
        CameraFollowComponent& avoider(Entity cameraEntity, Entity target){
            CameraFollowComponent& f = follow(cameraEntity, target);
            f.offset = Vector3(0, 1, -6);
            f.damping = Vector3(0, 0, 0);
            f.rotationDamping = 0.0f;
            f.avoidObstacles = true;
            return f;
        }
    };

}

TEST_F(FollowAvoidance, PullsInAtOnceAndEasesOut){
    const Entity target = object(Vector3(0, 0, 0));
    const Entity eye = camera(Vector3(0, 1, -6));
    // its front face at z = -2.9: a 0.2 sphere from (0, 1, 0) stops at z = -2.7
    const Entity wall = body(Vector3(0, 1, -3), Vector3(10, 10, 0.2f));
    build();
    CameraFollowComponent& f = avoider(eye, target);
    // R22: the cast is a spatial query like any other: Physics.debugDrawQueries records it
    Physics::setDebugDrawQueries(true);
    step();
    Physics::setDebugDrawQueries(false);
    const PhysicsQueryDebug* debug = scene.getSystem<PhysicsSystem>()->findQueryDebug();
    ASSERT_NE(debug, nullptr);
    EXPECT_GE(debug->liveCount(Engine::getUnscaledTime()), 1u);
    EXPECT_NEAR(position(eye).z, -2.7f, 0.01f) << "in at once";
    EXPECT_TRUE(f.obstructed);
    EXPECT_EQ(f.obstructedBy, wall);
    EXPECT_NEAR(f.currentDistance, 2.7f, 0.01f);
    EXPECT_NEAR(f.desiredDistance, 6.0f, 1e-4f);

    // the wall goes: back out over Recover Time (0.3 s, 99%), never at once
    scene.destroyEntity(wall);
    build();
    step();
    EXPECT_FALSE(f.obstructed);
    EXPECT_NEAR(f.currentDistance, 6.0f - 3.3f * std::exp(-4.6f * CAMERA_FOLLOW_DT / 0.3f), 0.01f);
    float last = f.currentDistance;
    for (int i = 1; i < 18; i++){
        step();
        EXPECT_GT(f.currentDistance, last);
        last = f.currentDistance;
    }
    EXPECT_NEAR(position(eye).z, -6.0f, 0.04f) << "99% in Recover Time";
    step(CAMERA_FOLLOW_DT, 60);
    EXPECT_NEAR(position(eye).z, -6.0f, 1e-3f);
}

TEST_F(FollowAvoidance, MinDistanceTargetHierarchyAndOff){
    const Entity root = object(Vector3(0, 0, 0));
    const Entity target = object(Vector3(0, 0, 0), root);
    // the player's own back (a body of the target's root): never an obstacle
    body(Vector3(0, 1, -1), Vector3(1, 1, 1), root);
    const Entity eye = camera(Vector3(0, 1, -6));
    build();
    CameraFollowComponent& f = avoider(eye, target);
    step();
    EXPECT_FALSE(f.obstructed);
    EXPECT_NEAR(position(eye).z, -6.0f, 1e-4f);

    // a wall right behind the pivot: not closer than Min Distance
    body(Vector3(0, 1, -0.5f), Vector3(10, 10, 0.2f));
    build();
    step();
    EXPECT_TRUE(f.obstructed);
    EXPECT_NEAR(f.currentDistance, 0.5f, 1e-3f);

    // off: nothing runs, the follower is where the damping puts it
    f.avoidObstacles = false;
    step();
    EXPECT_FALSE(f.obstructed);
    EXPECT_NEAR(position(eye).z, -6.0f, 1e-4f);
}

TEST_F(FollowAvoidance, StepDownUnderALowCeilingAndShakeAfter){
    const Entity target = object(Vector3(0, 0, 0));
    const Entity eye = camera(Vector3(0, 3, -6));
    // its underside at y = 1.9: a 0.2 sphere going up from the pivot (y = 1) stops at y = 1.7
    body(Vector3(0, 2, 0), Vector3(10, 0.2f, 1));
    build();
    CameraFollowComponent& f = avoider(eye, target);
    f.offset = Vector3(0, 3, -6);
    // a shaker on the camera shakes its view, after the follow: the Transform is the follow's
    scene.addComponent<CameraShakerComponent>(eye, {});
    CameraControlSystem::addTrauma(scene.getComponent<CameraShakerComponent>(eye), 1.0f);
    step();
    EXPECT_NEAR(position(eye).y, 1.7f, 0.01f);
    EXPECT_NEAR(position(eye).z, -6.0f, 1e-3f);
    EXPECT_FALSE(f.obstructed) << "the line to the lowered camera is clear";
    // the shake runs after: a view offset on top of the lowered pose, the Transform the follow's
    const CameraComponent& view = scene.getComponent<CameraComponent>(eye);
    EXPECT_TRUE(view.hasViewOffset);
    EXPECT_GT(view.viewOffsetPosition.length() + std::fabs(view.viewOffsetRotation.w - 1.0f), 0.0f);
    step();
    EXPECT_NEAR(position(eye).y, 1.7f, 0.01f) << "the shake never moved the Transform the next step damps from";
}

TEST_F(FollowAvoidance, AWallTheCastStartsInBlocksAtOnce){
    // the target backed into a wall: the 0.2 sphere at the pivot (0, 1, 0) already overlaps it
    const Entity target = object(Vector3(0, 0, 0));
    const Entity eye = camera(Vector3(0, 1, -6));
    const Entity wall = body(Vector3(0, 1, -0.15f), Vector3(10, 10, 0.2f));
    build();
    CameraFollowComponent& f = avoider(eye, target);
    step();
    EXPECT_TRUE(f.obstructed);
    EXPECT_EQ(f.obstructedBy, wall);
    EXPECT_NEAR(f.currentDistance, f.obstacleMinDistance, 1e-3f) << "pulled all the way in";
}

TEST_F(FollowAvoidance, LuaReadsTheStateAndRefusesImpossibleValues){
    const Entity target = object(Vector3(0, 0, 0));
    const Entity eye = camera(Vector3(0, 1, -6));
    const Entity wall = body(Vector3(0, 1, -3), Vector3(10, 10, 0.2f));
    build();
    avoider(eye, target);
    step();
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    luabridge::setGlobal(L, &scene, "followScene");
    lua_pushinteger(L, eye);
    lua_setglobal(L, "EYE");
    lua_pushinteger(L, wall);
    lua_setglobal(L, "WALL");
    ASSERT_EQ(luaL_dostring(L, R"(
        local f = CameraFollow(followScene, EYE)
        assert(f.isObstructed and f.obstructedBy.entity == WALL)
        assert(math.abs(f.currentDistance - 2.7) < 0.01 and math.abs(f.desiredDistance - 6) < 0.01, tostring(f.currentDistance))
        local ok, message = pcall(function() f.obstacleMinDistance = 7 end)
        assert(not ok and message:find("pivot distance 6"), message)
        ok, message = pcall(function() f.obstacleLayers = 0 end)
        assert(not ok and message:find("turn avoidObstacles off first"), message)
        f.avoidObstacles = false
        f.obstacleLayers = 0
        ok, message = pcall(function() f.avoidObstacles = true end)
        assert(not ok and message:find("set the layers walls are on"), message)
        f.obstacleMinDistance = 1
        assert(f.obstacleMinDistance == 1)
        followScene = nil
    )"), LUA_OK) << lua_tostring(L, -1);
}

TEST_F(FollowAvoidance, TwoDFollowerIgnoresItWithOneWarning){
    const Entity target = object(Vector3(0, 0, 0));
    const Entity eye = camera(Vector3(0, 1, -6), CameraType::CAMERA_ORTHO);
    body(Vector3(0, 1, -3), Vector3(10, 10, 0.2f));
    build();
    CameraFollowComponent& f = avoider(eye, target);
    cameratest::takeWarnings();
    step(CAMERA_FOLLOW_DT, 3);
    EXPECT_NEAR(position(eye).z, -6.0f, 1e-4f);
    EXPECT_FALSE(f.obstructed);
    const std::vector<std::string> warnings = cameratest::takeWarnings();
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_NE(warnings[0].find("3D only"), std::string::npos) << warnings[0];
}
#endif

}  // namespace CameraFollowTest_cpp
