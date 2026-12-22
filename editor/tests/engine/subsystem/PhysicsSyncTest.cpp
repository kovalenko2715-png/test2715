// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The sync between physics bodies and their Transforms (PhysicsSystem): a frame running
// several fixed steps advances the bodies by all of them (the write-back sets the world pose
// too), interpolation draws the bodies between their last two steps without feeding the drawn
// pose back into the simulation, a kinematic body moved by its Transform is moved with a
// velocity (it carries what stands on it) whenever a script wrote it (onUpdate, onFixedUpdate,
// a coroutine: #614), and the 2D ray casts return the closest hit.

#include <gtest/gtest.h>

#include "ScriptTestHarness.h"
#include "Scene.h"
#include "component/MeshComponent.h"
#include "component/Rigidbody2DComponent.h"
#include "component/RigidbodyComponent.h"
#include "component/Transform.h"
#include "math/Ray.h"
#include "math/Sphere.h"
#include "object/physics/Rigidbody.h"
#include "object/physics/Rigidbody2D.h"
#include "subsystem/PhysicsSystem.h"
#include "subsystem/RenderSystem.h"
#include "util/Angle.h"

#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace PhysicsSyncTest_cpp {

using namespace jasperengine;

namespace {

    const float step = 1.0f / 60.0f;

    // what the variable update of a frame does to the Transforms: world poses from the local
    // ones, parents first (entities are created parents first here)
    void updateTransforms(Scene& scene, const std::vector<Entity>& entities) {
        for (Entity entity : entities) {
            Transform* transform = scene.findComponent<Transform>(entity);
            if (transform && transform->needUpdate) {
                scene.getSystem<RenderSystem>()->updateTransform(*transform, entity);
                transform->needUpdate = false;
            }
        }
    }

    // one frame: its fixed steps back to back (as Engine::systemDraw runs them), then the
    // interpolation and the transform update
    void frame(Scene& scene, const std::vector<Entity>& entities, int steps, double alpha = 1.0) {
        for (int i = 0; i < steps; i++) {
            scene.getSystem<PhysicsSystem>()->fixedUpdate(step);
        }
        scene.getSystem<PhysicsSystem>()->interpolate(alpha);
        updateTransforms(scene, entities);
    }

    Entity createEntity(Scene& scene, Vector3 position, Entity parent = NULL_ENTITY) {
        Entity entity = scene.createEntity();
        Transform transform;
        transform.position = position;
        transform.parent = parent;
        scene.addComponent<Transform>(entity, transform);
        return entity;
    }

    Entity createSphere(Scene& scene, Vector3 position, BodyType type, Entity parent = NULL_ENTITY) {
        Entity entity = createEntity(scene, position, parent);
        RigidbodyComponent body;
        body.type = type;
        scene.addComponent<RigidbodyComponent>(entity, body);
        Rigidbody(&scene, entity).createSphereCollider(0.5f);
        return entity;
    }

    Entity createBox(Scene& scene, Vector3 position, BodyType type, Vector3 size, float friction) {
        Entity entity = createEntity(scene, position);
        RigidbodyComponent body;
        body.type = type;
        body.friction = friction;
        scene.addComponent<RigidbodyComponent>(entity, body);
        Rigidbody(&scene, entity).createBoxCollider(size.x, size.y, size.z);
        return entity;
    }

    // a sphere of a weightless world moving at 1 m/s along x after the bodies are loaded
    struct MovingSphere {
        Scene scene;
        std::vector<Entity> entities;
        Entity sphere = NULL_ENTITY;

        explicit MovingSphere(bool interpolation = true, Vector3 parentPosition = Vector3::ZERO, bool parented = false) {
            scene.setGravity3D(Vector3::ZERO);
            scene.setPhysicsInterpolation(interpolation);
            Entity parent = NULL_ENTITY;
            if (parented) {
                parent = createEntity(scene, parentPosition);
                Transform& parentTransform = scene.getComponent<Transform>(parent);
                parentTransform.rotation = Quaternion(Angle::radToDefault((float)M_PI / 2), Vector3(0, 1, 0));
                entities.push_back(parent);
            }
            sphere = createSphere(scene, Vector3(0, 0, 0), BodyType::DYNAMIC, parent);
            entities.push_back(sphere);
            updateTransforms(scene, entities);
            scene.getSystem<PhysicsSystem>()->load();
            Rigidbody body(&scene, sphere);
            body.setLinearVelocity(Vector3(1, 0, 0));
        }

        Vector3 bodyPosition() { return Rigidbody(&scene, sphere).getPosition(); }
        Transform& transform() { return scene.getComponent<Transform>(sphere); }
    };

    void expectNear(const Vector3& a, const Vector3& b, float tolerance = 1e-4f) {
        EXPECT_NEAR(a.x, b.x, tolerance);
        EXPECT_NEAR(a.y, b.y, tolerance);
        EXPECT_NEAR(a.z, b.z, tolerance);
    }

}

TEST(PhysicsSync, SeveralStepsInOneFrameMoveAsFarAsOneStepPerFrame) {
    MovingSphere oneStepFrames(false);
    for (int i = 0; i < 4; i++) frame(oneStepFrames.scene, oneStepFrames.entities, 1);

    MovingSphere oneFrame(false);
    frame(oneFrame.scene, oneFrame.entities, 4);

    const Vector3 expected = oneStepFrames.bodyPosition();
    EXPECT_GT(expected.x, 3.5f * step);
    expectNear(oneFrame.bodyPosition(), expected);
    expectNear(oneFrame.transform().worldPosition, expected);
    expectNear(oneFrame.transform().position, expected);
}

TEST(PhysicsSync, SeveralStepsInOneFrameMoveAParentedBody) {
    const Vector3 parentPosition(10, 2, 0);
    MovingSphere oneStepFrames(false, parentPosition, true);
    for (int i = 0; i < 4; i++) frame(oneStepFrames.scene, oneStepFrames.entities, 1);

    MovingSphere oneFrame(false, parentPosition, true);
    frame(oneFrame.scene, oneFrame.entities, 4);

    const Vector3 expected = oneStepFrames.bodyPosition();
    EXPECT_GT(expected.x - parentPosition.x, 3.5f * step);
    expectNear(oneFrame.bodyPosition(), expected);
    expectNear(oneFrame.transform().worldPosition, expected);
    // the local pose is in the parent's frame (turned 90 degrees about y): x moves to z
    EXPECT_NEAR(oneFrame.transform().position.z, expected.x - parentPosition.x, 1e-4f);
}

TEST(PhysicsSync, InterpolationDrawsBetweenStepsAndLeavesTheSimulationAlone) {
    MovingSphere plain(false);
    MovingSphere interpolated(true);

    for (int i = 0; i < 3; i++) {
        frame(plain.scene, plain.entities, 1);
        const Vector3 before = interpolated.bodyPosition();
        frame(interpolated.scene, interpolated.entities, 1, 0.25);
        const Vector3 after = interpolated.bodyPosition();

        // drawn a quarter of the way from the pose before the step
        expectNear(interpolated.transform().worldPosition, before.lerp(after, 0.25f));
        // and the body goes on from where it really is
        expectNear(after, plain.bodyPosition());
    }

    // a frame with no step draws further along the same step
    const Vector3 current = interpolated.bodyPosition();
    frame(interpolated.scene, interpolated.entities, 0, 0.75);
    EXPECT_GT(interpolated.transform().worldPosition.x, current.x - step * 0.5f);
    EXPECT_LT(interpolated.transform().worldPosition.x, current.x);
    expectNear(interpolated.bodyPosition(), current);

    // off: the Transform shows the body's own pose
    interpolated.scene.setPhysicsInterpolation(false);
    frame(interpolated.scene, interpolated.entities, 1, 0.25);
    expectNear(interpolated.transform().worldPosition, interpolated.bodyPosition());
}

TEST(PhysicsSync, ATransformMovedAfterTheInterpolationMovesTheBody) {
    MovingSphere sphere(true);
    frame(sphere.scene, sphere.entities, 1, 0.5);
    // drawn half a step behind the body
    const float lag = sphere.bodyPosition().x - sphere.transform().worldPosition.x;
    EXPECT_GT(lag, 0.25f * step);

    // a script (or the editor) puts the GameObject somewhere else: the body moves as far,
    // from where it really is
    Transform& transform = sphere.transform();
    transform.position = Vector3(5, 0, 0);
    transform.needUpdate = true;
    updateTransforms(sphere.scene, sphere.entities);

    frame(sphere.scene, sphere.entities, 1, 1.0);
    EXPECT_NEAR(sphere.bodyPosition().x, 5.0f + lag + step, 1e-3f);
}

TEST(PhysicsSync2D, ATransformMovedBackWhereNothingWasSyncedMovesTheBody) {
    // a static Rigidbody 2D physics never writes back, created where its Transform is
    Scene scene;
    Entity entity = createEntity(scene, Vector3(0, 0, 0));
    Rigidbody2DComponent body;
    body.type = BodyType::STATIC;
    scene.addComponent<Rigidbody2DComponent>(entity, body);
    Rigidbody2D rigidbody(&scene, entity);
    rigidbody.createCircleCollider(Vector2(0, 0), 16);
    std::vector<Entity> entities{entity};
    updateTransforms(scene, entities);
    scene.getSystem<PhysicsSystem>()->load();
    frame(scene, entities, 1);

    for (float x : {100.0f, 0.0f}) {
        Transform& transform = scene.getComponent<Transform>(entity);
        transform.position = Vector3(x, 0, 0);
        transform.needUpdate = true;
        updateTransforms(scene, entities);
        frame(scene, entities, 1);
        EXPECT_NEAR(rigidbody.getPosition().x, x, 1e-3f);
    }
}

TEST(PhysicsSync, TeleportsThroughTheBodyAreNotInterpolated) {
    MovingSphere sphere(true);
    frame(sphere.scene, sphere.entities, 1, 0.5);

    Rigidbody(&sphere.scene, sphere.sphere).setPosition(Vector3(-4, 1, 0));
    expectNear(sphere.transform().worldPosition, Vector3(-4, 1, 0));

    frame(sphere.scene, sphere.entities, 0, 0.5);
    expectNear(sphere.transform().worldPosition, Vector3(-4, 1, 0));
}

TEST(PhysicsSync, AKinematicBodyMovedByItsTransformCarriesWhatStandsOnIt) {
    Scene scene;
    scene.setGravity3D(Vector3(0, -9.81f, 0));
    Entity platform = createBox(scene, Vector3(0, 0, 0), BodyType::KINEMATIC, Vector3(8, 0.5f, 8), 1.0f);
    Entity crate = createBox(scene, Vector3(0, 0.75f, 0), BodyType::DYNAMIC, Vector3(1, 1, 1), 1.0f);
    std::vector<Entity> entities{platform, crate};
    updateTransforms(scene, entities);
    scene.getSystem<PhysicsSystem>()->load();

    // the crate settles on the platform
    for (int i = 0; i < 30; i++) frame(scene, entities, 1);
    const float crateStart = Rigidbody(&scene, crate).getPosition().x;

    // the platform slides along x, moved by its Transform as an animation would
    for (int i = 1; i <= 30; i++) {
        Transform& transform = scene.getComponent<Transform>(platform);
        transform.position = Vector3(0.05f * i, 0, 0);
        transform.needUpdate = true;
        updateTransforms(scene, entities);
        frame(scene, entities, 1);

        // where its Transform is at the end of the frame, at its speed
        EXPECT_NEAR(Rigidbody(&scene, platform).getPosition().x, 0.05f * i, 1e-4f);
        EXPECT_NEAR(Rigidbody(&scene, platform).getLinearVelocity().x, 0.05f / step, 1e-3f);
        // and its Transform is left as the animation wrote it
        EXPECT_FLOAT_EQ(scene.getComponent<Transform>(platform).position.x, 0.05f * i);
    }

    // a teleported platform would slide out under the crate
    EXPECT_GT(Rigidbody(&scene, crate).getPosition().x - crateStart, 0.5f);

    // the animation stops: so does the platform, at the next step
    frame(scene, entities, 1);
    EXPECT_NEAR(Rigidbody(&scene, platform).getPosition().x, 1.5f, 1e-4f);
    EXPECT_NEAR(Rigidbody(&scene, platform).getLinearVelocity().x, 0.0f, 1e-4f);

    // put back where it started, a pose physics had written before the animation
    Transform& transform = scene.getComponent<Transform>(platform);
    transform.position = Vector3(0, 0, 0);
    transform.needUpdate = true;
    updateTransforms(scene, entities);
    frame(scene, entities, 1);
    EXPECT_NEAR(Rigidbody(&scene, platform).getPosition().x, 0.0f, 1e-4f);
    EXPECT_FLOAT_EQ(scene.getComponent<Transform>(platform).position.x, 0.0f);
}

namespace {

    // a dynamic sphere falling for 20 frames drawn halfway between steps; turned (or held at
    // x = 0) by a script after every frame's update when asked
    float fallDistance(bool turnEachFrame, bool clampX) {
        Scene scene;
        scene.setGravity3D(Vector3(0, -9.81f, 0));
        std::vector<Entity> entities{createSphere(scene, Vector3(0, 10, 0), BodyType::DYNAMIC)};
        updateTransforms(scene, entities);
        scene.getSystem<PhysicsSystem>()->load();
        Rigidbody body(&scene, entities[0]);
        body.setLinearVelocity(Vector3(clampX ? 1.0f : 0.0f, 0, 0));

        for (int i = 1; i <= 20; i++) {
            frame(scene, entities, 1, 0.5);
            Transform& transform = scene.getComponent<Transform>(entities[0]);
            if (turnEachFrame) {
                transform.rotation = Quaternion(Angle::radToDefault(0.05f * i), Vector3(0, 1, 0));
                transform.needUpdate = true;
            }
            if (clampX) {
                transform.position.x = 0;
                transform.needUpdate = true;
            }
            updateTransforms(scene, entities);
        }
        return 10.0f - body.getPosition().y;
    }

}

TEST(PhysicsSync, AScriptTurningADrawnBodyLeavesItsFallAlone) {
    const float free = fallDistance(false, false);
    EXPECT_GT(free, 0.4f);
    // the rotation written over an interpolated pose does not put the body back to that pose
    EXPECT_NEAR(fallDistance(true, false), free, 1e-4f);
    // nor does holding one axis: the others go on as physics has them
    EXPECT_NEAR(fallDistance(false, true), free, 1e-4f);
}

TEST(PhysicsSync, SettingHalfThePoseOfANewBodyKeepsTheOtherHalf) {
    for (int path = 0; path < 2; path++) {
        Scene scene;
        Entity entity = createSphere(scene, Vector3(3, 2, 1), BodyType::DYNAMIC);
        Transform& transform = scene.getComponent<Transform>(entity);
        const Quaternion turned(Angle::radToDefault(0.5f), Vector3(0, 0, 1));
        transform.rotation = turned;
        std::vector<Entity> entities{entity};
        updateTransforms(scene, entities);

        // as a Lua init() reaching its body before the scene steps, made on the spot or by load()
        Rigidbody body(&scene, entity);
        if (path == 1) body.load();
        body.setRotation(Quaternion(Angle::radToDefault(1.0f), Vector3(0, 0, 1)));
        expectNear(scene.getComponent<Transform>(entity).worldPosition, Vector3(3, 2, 1));
        body.setPosition(Vector3(-1, 5, 0));
        const Quaternion rotation = scene.getComponent<Transform>(entity).worldRotation;
        EXPECT_NEAR(std::fabs(rotation.dot(Quaternion(Angle::radToDefault(1.0f), Vector3(0, 0, 1)))), 1.0f, 1e-4f) << "path " << path;

        frame(scene, entities, 1);
        EXPECT_NEAR(body.getPosition().x, -1.0f, 1e-3f) << "path " << path;
    }
}

TEST(PhysicsSync2D, SettingHalfThePoseOfANewBodyKeepsTheOtherHalf) {
    Scene scene;
    Entity entity = createEntity(scene, Vector3(100, 50, 0));
    Rigidbody2DComponent component;
    component.type = BodyType::DYNAMIC;
    scene.addComponent<Rigidbody2DComponent>(entity, component);
    Rigidbody2D body(&scene, entity);
    body.createCircleCollider(Vector2(0, 0), 16);
    std::vector<Entity> entities{entity};
    updateTransforms(scene, entities);

    body.load();
    body.setAngle(Angle::radToDefault(1.0f));
    EXPECT_NEAR(scene.getComponent<Transform>(entity).worldPosition.x, 100.0f, 1e-3f);
    EXPECT_NEAR(scene.getComponent<Transform>(entity).worldPosition.y, 50.0f, 1e-3f);
}

TEST(PhysicsSync, AKinematicBodyKeepsItsVelocityWhenOnlyItsRotationIsAnimated) {
    Scene scene;
    scene.setGravity3D(Vector3::ZERO);
    Entity platform = createBox(scene, Vector3(0, 0, 0), BodyType::KINEMATIC, Vector3(1, 1, 1), 0.2f);
    std::vector<Entity> entities{platform};
    updateTransforms(scene, entities);
    scene.getSystem<PhysicsSystem>()->load();
    Rigidbody body(&scene, platform);
    body.setLinearVelocity(Vector3(2, 0, 0));

    for (int i = 1; i <= 10; i++) {
        frame(scene, entities, 1, 0.5);
        // a rotation Tween turning it
        Transform& transform = scene.getComponent<Transform>(platform);
        transform.rotation = Quaternion(Angle::radToDefault(0.02f * i), Vector3(0, 1, 0));
        transform.needUpdate = true;
        updateTransforms(scene, entities);
    }
    frame(scene, entities, 1, 0.5);

    EXPECT_NEAR(body.getLinearVelocity().x, 2.0f, 1e-3f);
    EXPECT_NEAR(body.getPosition().x, 2.0f * 11 * step, 1e-3f);
    // turned as the Tween has it
    EXPECT_NEAR(std::fabs(body.getRotation().dot(Quaternion(Angle::radToDefault(0.2f), Vector3(0, 1, 0)))), 1.0f, 1e-5f);
}

TEST(PhysicsSync, AKinematicBodyTurnedOnceByAScriptStaysTurned) {
    // #614: a door leaf with a kinematic body, under its frame, that a script turns once
    // (GameObject:setRotation): the body takes the Transform's pose, the Transform keeps it
    for (bool interpolation : {false, true}) {
        for (float degrees : {60.0f, 120.0f}) {
            SCOPED_TRACE(std::string(interpolation ? "interpolated, " : "") + std::to_string(degrees));
            Scene scene;
            scene.setGravity3D(Vector3::ZERO);
            scene.setPhysicsInterpolation(interpolation);
            const Quaternion frameRotation(Angle::radToDefault(0.3f), Vector3(0, 1, 0));
            const Entity doorFrame = createEntity(scene, Vector3(2, 0, 0));
            scene.getComponent<Transform>(doorFrame).rotation = frameRotation;
            const Entity leaf = createEntity(scene, Vector3(0.5f, 1, 0), doorFrame);
            RigidbodyComponent component;
            component.type = BodyType::KINEMATIC;
            scene.addComponent<RigidbodyComponent>(leaf, component);
            Rigidbody(&scene, leaf).createBoxCollider(1, 2, 0.1f);
            std::vector<Entity> entities{doorFrame, leaf};
            updateTransforms(scene, entities);
            scene.getSystem<PhysicsSystem>()->load();
            frame(scene, entities, 1, 0.5);

            const Quaternion open(Angle::degToDefault(degrees), Vector3(0, 1, 0));
            Transform& transform = scene.getComponent<Transform>(leaf);
            transform.rotation = open;
            transform.needUpdate = true;
            updateTransforms(scene, entities);
            for (int i = 0; i < 10; i++) frame(scene, entities, 1, 0.5);

            EXPECT_NEAR(std::fabs(scene.getComponent<Transform>(leaf).rotation.dot(open)), 1.0f, 1e-4f);
            EXPECT_NEAR(std::fabs(Rigidbody(&scene, leaf).getRotation().dot(frameRotation * open)), 1.0f, 1e-4f);
        }
    }
}

TEST(PhysicsSync, AKinematicBodyMovedFarByItsTransformIsTeleported) {
    Scene scene;
    scene.setGravity3D(Vector3::ZERO);
    Entity platform = createBox(scene, Vector3(0, 0, 0), BodyType::KINEMATIC, Vector3(1, 1, 1), 0.2f);
    std::vector<Entity> entities{platform};
    updateTransforms(scene, entities);
    scene.getSystem<PhysicsSystem>()->load();
    frame(scene, entities, 1);

    // a respawn
    Transform& transform = scene.getComponent<Transform>(platform);
    transform.position = Vector3(50, 0, 0);
    transform.needUpdate = true;
    updateTransforms(scene, entities);
    scene.getSystem<PhysicsSystem>()->fixedUpdate(step);

    Rigidbody body(&scene, platform);
    expectNear(body.getPosition(), Vector3(50, 0, 0));
    // not swept there at 3000 m/s
    EXPECT_NEAR(body.getLinearVelocity().length(), 0.0f, 1e-4f);
}

namespace {

    // a weightless kinematic box its Transform moved along x for a frame (followed)
    struct FollowingBox {
        Scene scene;
        std::vector<Entity> entities;
        Entity box = NULL_ENTITY;

        explicit FollowingBox(Vector3 colliderOffset = Vector3::ZERO, Quaternion rotation = Quaternion()) {
            scene.setGravity3D(Vector3::ZERO);
            box = createEntity(scene, Vector3(0, 0, 0));
            scene.getComponent<Transform>(box).rotation = rotation;
            RigidbodyComponent component;
            component.type = BodyType::KINEMATIC;
            scene.addComponent<RigidbodyComponent>(box, component);
            Rigidbody(&scene, box).createBoxCollider(colliderOffset, Quaternion(), 1, 1, 1);
            entities.push_back(box);
            updateTransforms(scene, entities);
            scene.getSystem<PhysicsSystem>()->load();
            frame(scene, entities, 1);
        }

        void moveTransform(float x) {
            Transform& transform = scene.getComponent<Transform>(box);
            transform.position = Vector3(x, transform.position.y, transform.position.z);
            transform.needUpdate = true;
            updateTransforms(scene, entities);
        }

        Rigidbody body() { return Rigidbody(&scene, box); }
    };

}

TEST(PhysicsSync, AReleasedKinematicBodyKeepsTheVelocityAScriptGaveIt) {
    FollowingBox carried;
    carried.moveTransform(0.1f);
    frame(carried.scene, carried.entities, 1);

    // released and thrown by a script after the frame
    Rigidbody body = carried.body();
    body.setType(BodyType::DYNAMIC);
    body.setLinearVelocity(Vector3(0, 4, 0));
    frame(carried.scene, carried.entities, 1);

    EXPECT_NEAR(body.getLinearVelocity().y, 4.0f, 0.01f);
    EXPECT_NEAR(body.getLinearVelocity().x, 0.0f, 1e-3f);
}

TEST(PhysicsSync, AKinematicBodyPlacedByAScriptAfterFollowingStaysThere) {
    FollowingBox respawned;
    respawned.moveTransform(0.1f);
    frame(respawned.scene, respawned.entities, 1);

    // the documented teleport, the frame after its Transform last moved it
    Rigidbody body = respawned.body();
    body.setPosition(Vector3(-3, 0, 0));
    expectNear(respawned.scene.getComponent<Transform>(respawned.box).worldPosition, Vector3(-3, 0, 0));
    frame(respawned.scene, respawned.entities, 1);
    frame(respawned.scene, respawned.entities, 1);

    expectNear(body.getPosition(), Vector3(-3, 0, 0));
    EXPECT_NEAR(body.getLinearVelocity().length(), 0.0f, 1e-5f);
}

TEST(PhysicsSync, AKinematicBodyWithItsCentreOfMassOffItsOriginStopsFollowing) {
    // the collider off the origin moves the centre of mass there; turned, its pose reads back rounded
    FollowingBox offset(Vector3(0.7f, 0.3f, 0), Quaternion(Angle::radToDefault(0.6f), Vector3(0, 1, 0)));
    for (int i = 1; i <= 3; i++) {
        offset.moveTransform(0.05f * i);
        frame(offset.scene, offset.entities, 1);
    }
    frame(offset.scene, offset.entities, 1);

    // and is driven by its velocity again
    Rigidbody body = offset.body();
    const float start = body.getPosition().x;
    body.setLinearVelocity(Vector3(1, 0, 0));
    for (int i = 0; i < 5; i++) frame(offset.scene, offset.entities, 1);
    EXPECT_NEAR(body.getPosition().x - start, 5 * step, 1e-4f);
    EXPECT_NEAR(body.getLinearVelocity().x, 1.0f, 1e-5f);
}

TEST(PhysicsSync, AKinematicBodyFollowsUpToItsSizeAStepAndJumpsBeyond) {
    // the box is 1 m wide
    FollowingBox box;
    box.moveTransform(0.9f);
    box.scene.getSystem<PhysicsSystem>()->fixedUpdate(step);
    EXPECT_NEAR(box.body().getLinearVelocity().x, 0.9f / step, 1e-2f);

    FollowingBox far;
    far.moveTransform(1.2f);
    far.scene.getSystem<PhysicsSystem>()->fixedUpdate(step);
    EXPECT_NEAR(far.body().getLinearVelocity().length(), 0.0f, 1e-5f);
    EXPECT_NEAR(far.body().getPosition().x, 1.2f, 1e-4f);
}

TEST(PhysicsSync2D, AKinematicBodyWithoutCollidersFollowsItsTransform) {
    // a joint anchor (a crane hook) animated by its Transform
    Scene scene;
    Entity hook = createEntity(scene, Vector3(0, 0, 0));
    Rigidbody2DComponent component;
    component.type = BodyType::KINEMATIC;
    scene.addComponent<Rigidbody2DComponent>(hook, component);
    std::vector<Entity> entities{hook};
    updateTransforms(scene, entities);
    scene.getSystem<PhysicsSystem>()->load();
    frame(scene, entities, 1);

    Rigidbody2D body(&scene, hook);
    for (int i = 1; i <= 3; i++) {
        Transform& transform = scene.getComponent<Transform>(hook);
        transform.position = Vector3(5.0f * i, 0, 0);
        transform.needUpdate = true;
        updateTransforms(scene, entities);
        frame(scene, entities, 1);
        // moved with a velocity, not teleported
        EXPECT_NEAR(body.getLinearVelocity().x, 5.0f / step, 1e-2f);
        EXPECT_NEAR(body.getPosition().x, 5.0f * i, 1e-3f);
    }
}

TEST(PhysicsSync2D, SeveralStepsInOneFrameMoveAsFarAsOneStepPerFrame) {
    auto run = [](int frames, int stepsPerFrame) {
        Scene scene;
        scene.setGravity2D(Vector2(0, 0));
        scene.setPhysicsInterpolation(false);
        Entity entity = createEntity(scene, Vector3(0, 0, 0));
        Rigidbody2DComponent body;
        body.type = BodyType::DYNAMIC;
        scene.addComponent<Rigidbody2DComponent>(entity, body);
        Rigidbody2D rigidbody(&scene, entity);
        rigidbody.createCircleCollider(Vector2(0, 0), 16);
        std::vector<Entity> entities{entity};
        updateTransforms(scene, entities);
        scene.getSystem<PhysicsSystem>()->load();
        rigidbody.setLinearVelocity(Vector2(64, 0));

        for (int i = 0; i < frames; i++) frame(scene, entities, stepsPerFrame);

        const Transform& transform = scene.getComponent<Transform>(entity);
        EXPECT_NEAR(transform.worldPosition.x, rigidbody.getPosition().x, 1e-3f);
        return rigidbody.getPosition().x;
    };

    const float oneStepFrames = run(4, 1);
    EXPECT_GT(oneStepFrames, 64 * 3.5f * step);
    EXPECT_NEAR(run(1, 4), oneStepFrames, 1e-3f);
}

TEST(PhysicsRay2D, ClosestColliderWhateverTheirOrder) {
    for (int order = 0; order < 2; order++) {
        Scene scene;
        Entity entity = createEntity(scene, Vector3(0, 0, 0));
        Rigidbody2DComponent body;
        body.type = BodyType::STATIC;
        scene.addComponent<Rigidbody2DComponent>(entity, body);
        Rigidbody2D rigidbody(&scene, entity);
        if (order == 0) {
            rigidbody.createCircleCollider(Vector2(100, 0), 10);
            rigidbody.createCircleCollider(Vector2(300, 0), 10);
        } else {
            rigidbody.createCircleCollider(Vector2(300, 0), 10);
            rigidbody.createCircleCollider(Vector2(100, 0), 10);
        }
        std::vector<Entity> entities{entity};
        updateTransforms(scene, entities);
        scene.getSystem<PhysicsSystem>()->load();

        RayReturn hit = Ray(Vector3(0, 0, 0), Vector3(400, 0, 0)).intersects(rigidbody);
        ASSERT_TRUE(hit.hit) << "order " << order;
        EXPECT_NEAR(hit.point.x, 90.0f, 0.5f) << "order " << order;
        EXPECT_EQ(hit.colliderIndex, order == 0 ? 0u : 1u) << "order " << order;

        // a collider index out of range misses
        EXPECT_FALSE(Ray(Vector3(0, 0, 0), Vector3(400, 0, 0)).intersects(rigidbody, 5).hit);
    }
}

TEST(PhysicsRay, FiniteRayMissesSpheresBehindOrBeyondIt) {
    const Ray ray(Vector3(0, 0, 0), Vector3(10, 0, 0));
    EXPECT_TRUE(ray.intersects(Sphere(Vector3(5, 0, 0), 1)).hit);
    EXPECT_FALSE(ray.intersects(Sphere(Vector3(-5, 0, 0), 1)).hit);
    EXPECT_FALSE(ray.intersects(Sphere(Vector3(15, 0, 0), 1)).hit);
    // from inside, it leaves through the far side
    RayReturn inside = ray.intersects(Sphere(Vector3(0, 0, 0), 1));
    ASSERT_TRUE(inside.hit);
    EXPECT_NEAR(inside.point.x, 1.0f, 1e-4f);
}


// ---- #614: a kinematic body follows its Transform, whenever a script writes it ----------------

namespace {

    // a weightless door leaf with a kinematic body (and a mesh, whose shadow caster revision
    // counts the updates of its Transform), stepped by hand
    struct KinematicLeaf {
        Scene scene;
        std::vector<Entity> entities;
        Entity leaf = NULL_ENTITY;
        bool twoD = false;

        KinematicLeaf(bool twoD, bool interpolation) : twoD(twoD) {
            scene.setGravity3D(Vector3::ZERO);
            scene.setPhysicsInterpolation(interpolation);
            leaf = createEntity(scene, Vector3(0, 0, 0));
            scene.addComponent<MeshComponent>(leaf, MeshComponent());
            if (twoD) {
                Rigidbody2DComponent component;
                component.type = BodyType::KINEMATIC;
                scene.addComponent<Rigidbody2DComponent>(leaf, component);
                Rigidbody2D(&scene, leaf).createCenteredBoxCollider(32, 64);
            } else {
                RigidbodyComponent component;
                component.type = BodyType::KINEMATIC;
                scene.addComponent<RigidbodyComponent>(leaf, component);
                Rigidbody(&scene, leaf).createBoxCollider(1, 2, 0.1f);
            }
            entities.push_back(leaf);
            updateTransforms(scene, entities);
            scene.getSystem<PhysicsSystem>()->load();
            frame(scene, entities, 1);
        }

        Transform& transform() { return scene.getComponent<Transform>(leaf); }

        // as GameObject:setRotation(0, yaw, 0) (2D: about z) writes it: the local value, to be
        // composed by the next transform pass
        Quaternion turn(float degrees) {
            const Quaternion rotation(Angle::degToDefault(degrees), twoD ? Vector3(0, 0, 1) : Vector3(0, 1, 0));
            transform().rotation = rotation;
            transform().needUpdate = true;
            return rotation;
        }

        // 1 - |cos| of the angle between the body's rotation and `rotation`
        float bodyOff(const Quaternion& rotation) {
            if (twoD) {
                const Quaternion body(Rigidbody2D(&scene, leaf).getAngle(), Vector3(0, 0, 1));
                return 1.0f - std::fabs(body.dot(rotation));
            }
            return 1.0f - std::fabs(Rigidbody(&scene, leaf).getRotation().dot(rotation));
        }

        uint32_t transformUpdates() { return scene.getComponent<MeshComponent>(leaf).shadowCasterRevision; }
    };

}

TEST(PhysicsSync, AKinematicBodyFollowsATransformWrittenInTheFixedStep) {
    for (bool twoD : {false, true}) {
        for (bool interpolation : {false, true}) {
            SCOPED_TRACE(std::string(twoD ? "2D" : "3D") + (interpolation ? ", interpolated" : ""));
            KinematicLeaf door(twoD, interpolation);
            for (int i = 1; i <= 15; i++) {
                // onFixedUpdate: written before the step, no transform pass in between
                const Quaternion written = door.turn(6.0f * i);
                frame(door.scene, door.entities, 1, 0.5);
                ASSERT_NEAR(std::fabs(door.transform().rotation.dot(written)), 1.0f, 1e-5f) << "step " << i << ": the write was undone";
                EXPECT_LT(door.bodyOff(written), 1e-5f) << "step " << i;
            }
        }
    }
}

TEST(PhysicsSync, TheInterpolationLeavesATransformWrittenAfterTheUpdateAlone) {
    for (bool twoD : {false, true}) {
        SCOPED_TRACE(twoD ? "2D" : "3D");
        KinematicLeaf door(twoD, true);
        // a coroutine after the update writes it, the next frame runs no fixed step
        const Quaternion written = door.turn(20.0f);
        door.scene.getSystem<PhysicsSystem>()->interpolate(0.5);
        EXPECT_NEAR(std::fabs(door.transform().rotation.dot(written)), 1.0f, 1e-5f);
        // and the next step takes it
        frame(door.scene, door.entities, 1);
        EXPECT_LT(door.bodyOff(written), 1e-5f);
    }
}

TEST(PhysicsSync, AnUnmovedKinematicBodyResolvesNoTransformBeforeItsSteps) {
    for (bool twoD : {false, true}) {
        SCOPED_TRACE(twoD ? "2D" : "3D");
        KinematicLeaf door(twoD, false);
        // one update a step from the write-back, none from following a Transform nobody moved
        const uint32_t before = door.transformUpdates();
        for (int i = 0; i < 4; i++) door.scene.getSystem<PhysicsSystem>()->fixedUpdate(step);
        EXPECT_EQ(door.transformUpdates() - before, 4u);
        // moved: its pose is composed once before the step that follows it
        door.turn(10.0f);
        const uint32_t moved = door.transformUpdates();
        door.scene.getSystem<PhysicsSystem>()->fixedUpdate(step);
        EXPECT_EQ(door.transformUpdates() - moved, 2u);
    }
}

TEST(PhysicsSync2D, AKinematicBodyTurnedFasterThanBox2DTurnsAStepIsTeleported) {
    // Box2D turns a body at most physics2DMaxRotation (45 degrees) a step: followed with a
    // velocity it would fall behind and keep turning with the capped velocity
    KinematicLeaf door(true, false);
    const Quaternion written = door.turn(60.0f);
    updateTransforms(door.scene, door.entities);
    for (int i = 0; i < 5; i++) frame(door.scene, door.entities, 1);
    EXPECT_LT(door.bodyOff(written), 1e-5f);
    EXPECT_NEAR(std::fabs(door.transform().rotation.dot(written)), 1.0f, 1e-5f);
    EXPECT_NEAR(Rigidbody2D(&door.scene, door.leaf).getAngularVelocity(), 0.0f, 1e-5f);
}

namespace {

    // A door's hinge: a kinematic body whose collider, the panel, is off its origin (its centre of
    // mass with it), optionally the child of a turned frame. A script turns it about its origin
    // (and with `slide` moves it) before each step, as onFixedUpdate or a coroutine writes it.
    struct OffsetHinge {
        Scene scene;
        std::vector<Entity> entities;
        Entity hinge = NULL_ENTITY;
        bool twoD = false;
        float unit = 1.0f;                  // 2D: points per metre
        Vector3 framePosition;
        Quaternion frameRotation;
        Vector3 start;                      // the hinge's local position

        OffsetHinge(bool twoD, bool parented, bool interpolation) : twoD(twoD), unit(twoD ? 32.0f : 1.0f) {
            scene.setGravity3D(Vector3::ZERO);
            scene.setPhysicsInterpolation(interpolation);
            Entity parent = NULL_ENTITY;
            if (parented) {
                framePosition = Vector3(2, 0, twoD ? 0 : 1) * unit;
                frameRotation = Quaternion(Angle::degToDefault(30.0f), axis());
                parent = createEntity(scene, framePosition);
                scene.getComponent<Transform>(parent).rotation = frameRotation;
                entities.push_back(parent);
            }
            start = Vector3(-0.72f, 0, 0) * unit;
            hinge = createEntity(scene, start, parent);
            // the panel from 0.12 to 1.32 m along the hinge's x
            if (twoD) {
                Rigidbody2DComponent component;
                component.type = BodyType::KINEMATIC;
                scene.addComponent<Rigidbody2DComponent>(hinge, component);
                Rigidbody2D(&scene, hinge).createCenteredBoxCollider(1.2f * unit, 0.1f * unit, Vector2(0.72f * unit, 0), 0);
            } else {
                RigidbodyComponent component;
                component.type = BodyType::KINEMATIC;
                scene.addComponent<RigidbodyComponent>(hinge, component);
                Rigidbody(&scene, hinge).createBoxCollider(Vector3(0.72f, 0, 0), Quaternion(), 1.2f, 2, 0.1f);
            }
            entities.push_back(hinge);
            updateTransforms(scene, entities);
            scene.getSystem<PhysicsSystem>()->load();
            frame(scene, entities, 1);
        }

        Vector3 axis() const { return twoD ? Vector3(0, 0, 1) : Vector3(0, 1, 0); }
        Transform& transform() { return scene.getComponent<Transform>(hinge); }

        void write(const Vector3& position, const Quaternion& rotation) {
            transform().position = position;
            transform().rotation = rotation;
            transform().needUpdate = true;
        }

        // a point of the hinge's frame in the world
        Vector3 world(const Vector3& local, const Vector3& position, const Quaternion& rotation) const {
            return framePosition + frameRotation * (position + rotation * local);
        }

        Vector3 bodyOrigin() {
            if (twoD) {
                const Vector2 p = Rigidbody2D(&scene, hinge).getPosition();
                return Vector3(p.x, p.y, 0);
            }
            return Rigidbody(&scene, hinge).getPosition();
        }

        // the body's pose against the written one, and which rays across the panel hit (a failure's message)
        std::string describe(const Vector3& position, const Quaternion& rotation) {
            std::string text = "body origin " + bodyOrigin().toString() + ", expected " + world(Vector3::ZERO, position, rotation).toString();
            if (twoD) {
                text += ", body angle " + std::to_string(Rigidbody2D(&scene, hinge).getAngle()) + " against roll " +
                        std::to_string((frameRotation * rotation).getRoll());
            } else {
                text += ", body rotation " + Rigidbody(&scene, hinge).getRotation().toString() + " against " + (frameRotation * rotation).toString();
            }
            for (float along : {0.3f, 0.72f, 1.25f}) {
                text += ", ray at " + std::to_string(along) + " m: " + (panelAt(position, rotation, along) ? "hit" : "miss");
            }
            return text;
        }

        // a ray across the panel near its far end, 1.25 m from the hinge
        bool panelAt(const Vector3& position, const Quaternion& rotation, float along = 1.25f) {
            const Vector3 tip = world(Vector3(along, 0, 0) * unit, position, rotation);
            if (twoD) {
                const Vector3 across = frameRotation * (rotation * Vector3(0, 1, 0)) * unit;
                return Ray(tip - across, across * 2.0f).intersects(Rigidbody2D(&scene, hinge)).hit;
            }
            // the world query (a Rigidbody's own ray test is in its shape's space)
            const RayReturn hit = Ray(tip + Vector3(0, 5, 0), Vector3(0, -10, 0)).intersects(&scene, RayFilter::BODY_3D);
            return hit.hit && hit.body == hinge;
        }
    };

}

TEST(PhysicsSync, AKinematicBodyTurnedByItsTransformTurnsAboutItsOrigin) {
    // a door's hinge, its panel off its origin, opened 100 degrees over a second by a script:
    // the body turns about the GameObject's origin, the Transform's position stays what was written
    for (bool twoD : {false, true}) {
        for (bool parented : {false, true}) {
            for (bool slide : {false, true}) {
                for (bool interpolation : {false, true}) {
                    SCOPED_TRACE(std::string(twoD ? "2D" : "3D") + (parented ? ", parented" : "") + (slide ? ", sliding" : "") +
                                 (interpolation ? ", interpolated" : ""));
                    OffsetHinge door(twoD, parented, interpolation);
                    for (int i = 1; i <= 60; i++) {
                        const Vector3 position = door.start + (slide ? Vector3(0.01f * i, 0, 0) * door.unit : Vector3::ZERO);
                        const Quaternion rotation(Angle::degToDefault(-100.0f * i / 60), door.axis());
                        door.write(position, rotation);
                        frame(door.scene, door.entities, 1, 0.5);
                        const Vector3 drift = door.transform().position - position;
                        ASSERT_LT(drift.length(), 1e-3f * door.unit) << "step " << i << ": the Transform's position moved by " << drift.toString();
                        ASSERT_LT((door.bodyOrigin() - door.world(Vector3::ZERO, position, rotation)).length(), 1e-3f * door.unit) << "step " << i;
                        ASSERT_TRUE(door.panelAt(position, rotation)) << "step " << i << ": the panel is not where the hinge turned it (" << door.describe(position, rotation) << ")";
                    }
                    // and it rests there
                    const Vector3 position = door.transform().position;
                    for (int i = 0; i < 10; i++) frame(door.scene, door.entities, 1, 0.5);
                    EXPECT_LT((door.transform().position - position).length(), 1e-3f * door.unit);
                }
            }
        }
    }
}

// ---- the same through Lua and the engine's frame (Engine::systemUpdate) -----------------------

namespace {

    // A door leaf script: yaws its GameObject 90 degrees over 0.5 s with setRotation (2D: about z),
    // or moves it 2 m (2D: 64 points) with `position`, from onUpdate, onFixedUpdate or a coroutine;
    // `once` writes 60 degrees on its third frame only. Before each write it checks the last one is
    // still what the GameObject reads (probe.bad counts the frames it is not).
    std::string doorScript(const std::string& mode, bool twoD) {
        return
            "local M = {}\n"
            "local MODE = '" + mode + "'\n"
            "local TWO_D = " + (twoD ? "true" : "false") + "\n"
            "function M:init()\n"
            "  self.go = GameObject(self.scene, self.entity); self.t = 0; self.n = 0\n"
            "  probe = { bad = 0, writes = 0 }\n"
            "  if MODE == 'fixed' then RegisterEngineEvent(self, 'onFixedUpdate') else RegisterEngineEvent(self, 'onUpdate') end\n"
            "end\n"
            "function M:start()\n"
            "  if MODE == 'coroutine' then\n"
            "    self:startCoroutine(function() while true do self:check(); self:write(Time.deltaTime); Coroutine.nextFrame() end end)\n"
            "  end\n"
            "end\n"
            "function M:check()\n"
            "  if self.expectRotation and math.abs(self.go.rotation:dot(self.expectRotation)) < 0.99999 then\n"
            "    probe.bad = probe.bad + 1; probe.last = tostring(self.go.rotation) .. ' vs ' .. tostring(self.expectRotation)\n"
            "  end\n"
            "  if self.expectPosition then\n"
            "    local d = self.go.position - self.expectPosition\n"
            "    if math.abs(d.x) + math.abs(d.y) + math.abs(d.z) > 1e-3 then\n"
            "      probe.bad = probe.bad + 1; probe.last = tostring(self.go.position) .. ' vs ' .. tostring(self.expectPosition)\n"
            "    end\n"
            "  end\n"
            "end\n"
            "function M:write(dt)\n"
            "  self.t = self.t + dt; self.n = self.n + 1\n"
            "  local k = math.min(self.t / 0.5, 1.0)\n"
            "  if MODE == 'once' then if self.n ~= 3 then return end; k = 2 / 3 end\n"
            "  if MODE == 'position' then\n"
            "    if TWO_D then self.go.position = Vector3(64 * k, 0, 0) else self.go.position = Vector3(2 * k, 0, 0) end\n"
            "    self.expectPosition = self.go.position\n"
            "  else\n"
            "    if TWO_D then self.go:setRotation(0, 0, 90 * k) else self.go:setRotation(0, 90 * k, 0) end\n"
            "    self.expectRotation = self.go.rotation\n"
            "  end\n"
            "  probe.writes = probe.writes + 1\n"
            "end\n"
            "function M:onUpdate() self:check(); if MODE ~= 'coroutine' then self:write(Time.deltaTime) end end\n"
            "function M:onFixedUpdate() self:check(); self:write(Time.fixedDeltaTime) end\n"
            "return M\n";
    }

    constexpr double DOOR_STEP = 1.0 / 64.0;

    class KinematicDoorScript : public scripttest::ScriptTest {
    protected:
        float previousUpdateTime = 0.0f;
        int scripts = 0;

        void SetUp() override {
            ScriptTest::SetUp();
            previousUpdateTime = Engine::getUpdateTime();
            Engine::setUpdateTime((float)DOOR_STEP);
        }

        void TearDown() override {
            lua("probe = nil");
            Engine::setUpdateTime(previousUpdateTime);
            ScriptTest::TearDown();
        }

        struct Outcome {
            int bad = 0;
            int writes = 0;
            float bodyOff = 0.0f;           // body against the Transform at the end
            float midSpeed = 0.0f;          // the body's speed (m/s or rad/s; 2D points/s) at 0.25 s
            Quaternion rotation;            // the Transform's at the end
            std::string summary;
        };

        // mode: update, fixed, coroutine, position, once; parent: the script on the leaf's
        // parent turns the parent, the leaf's kinematic body goes with it
        Outcome run(const std::string& mode, double frameDelta, int interpolation, bool twoD, bool parent = false) {
            Engine::removeAllScenes();
            Engine::restartGameClocks();
            Scene* scene = newScene();
            scene->setPhysicsInterpolation(interpolation != 0);
            scene->setGravity3D(Vector3::ZERO);
            const std::string className = "Door" + std::to_string(++scripts);
            writeScript(className, doorScript(mode, twoD));
            Entity frameEntity = NULL_ENTITY;
            if (parent) {
                frameEntity = entity(scene, "Frame");
                scene->getComponent<Transform>(frameEntity).position = Vector3(2, 0, 0);
            }
            const Entity leaf = entity(scene, "DoorLeaf", frameEntity);
            scene->getComponent<Transform>(leaf).position = twoD ? Vector3(16, 0, 0) : Vector3(0.5f, 1, 0);
            const RigidbodyInterpolation bodyInterpolation = interpolation == 2 ? RigidbodyInterpolation::EXTRAPOLATE : RigidbodyInterpolation::SCENE;
            if (twoD) {
                Rigidbody2DComponent body;
                body.type = BodyType::KINEMATIC;
                body.interpolation = bodyInterpolation;
                scene->addComponent<Rigidbody2DComponent>(leaf, body);
                Rigidbody2D(scene, leaf).createCenteredBoxCollider(32, 64);
            } else {
                RigidbodyComponent body;
                body.type = BodyType::KINEMATIC;
                body.interpolation = bodyInterpolation;
                Collider3D collider;
                collider.type = Collider3DType::BOX;
                collider.width = 1;
                collider.height = 2;
                collider.depth = 0.1f;
                body.colliders.push_back(collider);
                scene->addComponent<RigidbodyComponent>(leaf, body);
            }
            addScript(scene, parent ? frameEntity : leaf, className);
            LuaBinding::initializeLuaScripts(scene);
            Engine::setScene(scene);
            Engine::setFixedDeltatime(frameDelta);

            Outcome out;
            const int frames = (int)(0.8 / frameDelta);
            for (int i = 0; i < frames; i++) {
                frame();
                if (i == (int)(0.25 / frameDelta)) {
                    out.midSpeed = twoD ? std::fabs(Rigidbody2D(scene, leaf).getAngularVelocity()) : Rigidbody(scene, leaf).getAngularVelocity().length();
                    if (mode == "position") {
                        out.midSpeed = twoD ? Rigidbody2D(scene, leaf).getLinearVelocity().length() : Rigidbody(scene, leaf).getLinearVelocity().length();
                    }
                }
            }

            out.bad = std::atoi(lua("return probe.bad").c_str());
            out.writes = std::atoi(lua("return probe.writes").c_str());
            const Transform& transform = scene->getComponent<Transform>(leaf);
            out.rotation = transform.worldRotation;
            if (mode == "position") {
                const Vector3 body = twoD ? Vector3(Rigidbody2D(scene, leaf).getPosition().x, Rigidbody2D(scene, leaf).getPosition().y, 0)
                                          : Rigidbody(scene, leaf).getPosition();
                out.bodyOff = (body - transform.worldPosition).length();
            } else if (twoD) {
                out.bodyOff = 1.0f - std::fabs(Quaternion(Rigidbody2D(scene, leaf).getAngle(), Vector3(0, 0, 1)).dot(transform.worldRotation));
            } else {
                out.bodyOff = 1.0f - std::fabs(Rigidbody(scene, leaf).getRotation().dot(transform.worldRotation));
            }
            out.summary = std::string(twoD ? "2D " : "3D ") + (parent ? "parent " : "") + mode + " frame " + std::to_string(frameDelta) +
                          " interpolation " + std::to_string(interpolation) + ": " + std::to_string(out.bad) + " of " +
                          std::to_string(out.writes) + " writes undone (" + lua("return tostring(probe.last)") + ")";
            LuaBinding::cleanupLuaScripts(scene);
            Engine::removeAllScenes();
            return out;
        }
    };

}

TEST_F(KinematicDoorScript, FollowsWhatAScriptWritesFromAnyCallback) {
    // half a step, one, two steps and a 144 Hz display a frame; interpolation off, on, extrapolated
    for (bool twoD : {false, true}) {
        for (const char* mode : {"update", "fixed", "coroutine", "position", "once", "parent"}) {
            for (double delta : {DOOR_STEP, DOOR_STEP / 2, DOOR_STEP * 2, 1.0 / 144.0}) {
                for (int interpolation : {0, 1, 2}) {
                    const bool parent = std::string(mode) == "parent";
                    const Outcome out = run(parent ? "update" : mode, delta, interpolation, twoD, parent);
                    EXPECT_GT(out.writes, 0) << out.summary;
                    EXPECT_EQ(out.bad, 0) << out.summary;
                    EXPECT_LT(out.bodyOff, twoD && std::string(mode) == "position" ? 1e-2f : 1e-5f) << out.summary;
                }
            }
        }
    }
}

TEST_F(KinematicDoorScript, OnUpdateOnFixedUpdateAndACoroutineMoveItAlike) {
    // the same follow: a velocity (90 degrees in 0.5 s, pi rad/s), which pushes what it meets, and
    // the same pose at the end
    for (bool twoD : {false, true}) {
        const Outcome update = run("update", DOOR_STEP, 1, twoD);
        for (const char* mode : {"update", "fixed", "coroutine"}) {
            const Outcome out = run(mode, DOOR_STEP, 1, twoD);
            // Box2D's angles go through the Transform's roll in degrees: a little looser in 2D
            EXPECT_NEAR(out.midSpeed, (float)M_PI, twoD ? 5e-3f : 1e-3f) << out.summary;
            EXPECT_NEAR(std::fabs(out.rotation.dot(update.rotation)), 1.0f, 1e-6f) << out.summary;
        }
    }
}

}  // namespace PhysicsSyncTest_cpp
