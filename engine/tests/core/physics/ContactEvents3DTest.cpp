// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The 3D physics events reach their subscribers on the main thread: Jolt reports contacts and
// activations from its job threads, where a Lua subscriber would run Lua off the Lua thread
// (LuaBinding's thread check aborts; tools/ci/upgrade_from_main found a game crash there). The
// contact and activation events are queued during the step and delivered after it, in a fixed
// order (2D's contact events come after the step too); shouldCollide3D, which answers inside the
// step, runs it on the calling thread. A setting changed on a delivered Contact3D applies to that
// contact from the next step.

#include "Engine.h"
#include "Input.h"
#include "Scene.h"
#include "component/CharacterControllerComponent.h"
#include "component/Joint3DComponent.h"
#include "component/RigidbodyComponent.h"
#include "component/Transform.h"
#include "object/physics/CharacterController.h"
#include "object/physics/Contact3D.h"
#include "object/physics/Rigidbody.h"
#include "subsystem/PhysicsSystem.h"
#include "subsystem/RenderSystem.h"
#include "../ecs/EcsTestUtil.h"
#include "support/AllocationCounter.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace ContactEvents3DTest_cpp {

using namespace jasperengine;

namespace {

    constexpr float CONTACT_DT = 1.0f / 60.0f;

    class ContactEvents3DTest : public ::testing::Test {
    protected:
        std::unique_ptr<Scene> scene;
        PhysicsSystem* physics = nullptr;
        float updateTime = 0.0f;

        void SetUp() override{
            updateTime = Engine::getUpdateTime();
            Engine::setUpdateTime(CONTACT_DT);
            scene = std::make_unique<Scene>();
            test::disableSubSystems(*scene);
            scene->getScheduler().setEnabled("PhysicsSystem", true);
            physics = scene->getSystem<PhysicsSystem>().get();
            physics->setGravity3D(0.0f, -9.81f, 0.0f);
        }

        void TearDown() override{
            scene.reset();
            Engine::setUpdateTime(updateTime);
        }

        Entity box(Vector3 position, Vector3 size, BodyType type){
            const Entity entity = test::makeTransformEntity(*scene);
            Transform& transform = scene->getComponent<Transform>(entity);
            transform.position = position;
            transform.needUpdate = true;
            RigidbodyComponent rigidbody;
            rigidbody.type = type;
            rigidbody.colliders.resize(1);
            rigidbody.colliders[0].type = Collider3DType::BOX;
            rigidbody.colliders[0].width = size.x;
            rigidbody.colliders[0].height = size.y;
            rigidbody.colliders[0].depth = size.z;
            scene->addComponent<RigidbodyComponent>(entity, rigidbody);
            return entity;
        }

        // a floor and a pile of boxes falling on it: contacts in many pairs at once, so Jolt
        // spreads its collision work over its job threads
        std::vector<Entity> pile(int columns = 6, int rows = 4){
            box(Vector3(0.0f, -0.5f, 0.0f), Vector3(40.0f, 1.0f, 40.0f), BodyType::STATIC);
            std::vector<Entity> boxes;
            for (int y = 0; y < rows; y++){
                for (int x = 0; x < columns; x++){
                    for (int z = 0; z < columns; z++){
                        boxes.push_back(box(Vector3(x * 1.05f - 3.0f, 0.6f + y * 1.05f, z * 1.05f - 3.0f), Vector3(1.0f, 1.0f, 1.0f),
                                            BodyType::DYNAMIC));
                    }
                }
            }
            return boxes;
        }

        void resolveTransforms(){
            auto transforms = scene->getComponentArray<Transform>();
            for (size_t i = 0; i < transforms->size(); i++){
                Transform& transform = transforms->getComponentFromIndex(i);
                if (transform.needUpdate)
                    scene->getSystem<RenderSystem>()->updateTransform(transform, transforms->getEntity(i));
            }
        }

        // one engine fixed step, in the fixed phase: outside it a CharacterController moves by
        // Engine::getDeltatime() from whatever frame an earlier test of the process last ran
        // (and Jolt's CharacterVirtual skips MoveShape entirely when dt < mMinTimeRemaining = 1e-4)
        void step(const std::function<void()>& scripts = nullptr){
            resolveTransforms();
            Input::beginFixedStep();
            if (scripts)
                scripts();
            scene->fixedUpdate(CONTACT_DT);
            Input::endFixedStep();
            resolveTransforms();
        }

        void steps(int count, const std::function<void()>& scripts = nullptr){
            for (int i = 0; i < count; i++)
                step(scripts);
        }
    };

    struct Call {
        std::thread::id thread;
        bool inStep;
    };

}

TEST_F(ContactEvents3DTest, ContactAndActivationEventsArriveOnTheMainThreadAfterTheStep){
    pile();
    const std::thread::id mainThread = std::this_thread::get_id();
    std::vector<Call> calls;
    auto record = [&](){ calls.push_back({std::this_thread::get_id(), physics->isSteppingWorld3D()}); };
    physics->onContactAdded3D.add("test", std::function<void(Rigidbody, Rigidbody, Contact3D)>([&](Rigidbody, Rigidbody, Contact3D){ record(); }));
    physics->onContactPersisted3D.add("test", std::function<void(Rigidbody, Rigidbody, Contact3D)>([&](Rigidbody, Rigidbody, Contact3D){ record(); }));
    physics->onContactRemoved3D.add("test", std::function<void(Rigidbody, Rigidbody, unsigned long, unsigned long)>(
        [&](Rigidbody, Rigidbody, unsigned long, unsigned long){ record(); }));
    physics->onBodyActivated3D.add("test", std::function<void(Rigidbody)>([&](Rigidbody){ record(); }));
    physics->onBodyDeactivated3D.add("test", std::function<void(Rigidbody)>([&](Rigidbody){ record(); }));

    steps(120);

    ASSERT_GT(calls.size(), 100u);
    size_t inStep = 0;
    size_t offThread = 0;
    for (const Call& call : calls){
        if (call.inStep) inStep++;
        if (call.thread != mainThread) offThread++;
    }
    EXPECT_EQ(inStep, 0u) << "events delivered inside the step (on Jolt's threads)";
    EXPECT_EQ(offThread, 0u) << "events delivered off the main thread";
}

TEST_F(ContactEvents3DTest, ShouldCollideRunsOnTheMainThread){
    pile(4, 2);
    const std::thread::id mainThread = std::this_thread::get_id();
    size_t calls = 0;
    size_t offThread = 0;
    physics->shouldCollide3D.add("test", std::function<bool(Rigidbody, Rigidbody, Vector3, CollideShapeResult3D)>(
        [&](Rigidbody, Rigidbody, Vector3, CollideShapeResult3D){
            calls++;
            if (std::this_thread::get_id() != mainThread) offThread++;
            return true;
        }));
    steps(60);
    ASSERT_GT(calls, 0u);
    EXPECT_EQ(offThread, 0u) << "shouldCollide3D answered on Jolt's threads";
}

TEST_F(ContactEvents3DTest, DeliveryOrderIsTheSameEveryRun){
    auto run = [this](){
        TearDown();
        SetUp();
        pile(5, 3);
        std::vector<std::tuple<int, Entity, Entity>> order;
        physics->onContactAdded3D.add("test", std::function<void(Rigidbody, Rigidbody, Contact3D)>([&](Rigidbody a, Rigidbody b, Contact3D){
            order.emplace_back(0, a.getEntity(), b.getEntity());
        }));
        physics->onContactPersisted3D.add("test", std::function<void(Rigidbody, Rigidbody, Contact3D)>([&](Rigidbody a, Rigidbody b, Contact3D){
            order.emplace_back(1, a.getEntity(), b.getEntity());
        }));
        steps(60);
        return order;
    };
    const auto first = run();
    ASSERT_FALSE(first.empty());
    EXPECT_EQ(run(), first);
}

TEST_F(ContactEvents3DTest, SettingChangedOnADeliveredContactAppliesFromTheNextStep){
    const Entity floor = box(Vector3(0.0f, -0.5f, 0.0f), Vector3(40.0f, 1.0f, 40.0f), BodyType::STATIC);
    const Entity faller = box(Vector3(0.0f, 0.6f, 0.0f), Vector3(1.0f, 1.0f, 1.0f), BodyType::DYNAMIC);
    int touched = 0;
    physics->onContactAdded3D.add("test", std::function<void(Rigidbody, Rigidbody, Contact3D)>([&](Rigidbody a, Rigidbody b, Contact3D contact){
        if ((a.getEntity() == floor || b.getEntity() == floor) && (a.getEntity() == faller || b.getEntity() == faller)){
            touched++;
            // the floor lets this box through from now on
            contact.setIsSensor(true);
            EXPECT_TRUE(contact.isSensor());
        }
    }));
    steps(90);
    EXPECT_GE(touched, 1);
    EXPECT_LT(Rigidbody(scene.get(), faller).getPosition().y, -2.0f) << "the box went through the floor once the contact was a sensor";
}

TEST_F(ContactEvents3DTest, DeactivatingSeveralBodyRootsAtOnceKeepsStepping){
    // #432: a race scene's roots switched off in one go between two frames, then on, then a
    // section switched off from inside a contact callback: a road of static mesh colliders under
    // a root, cars resting on it (one held to a post by a fixed joint), a trigger across them, and a
    // subscriber that reads both bodies of every contact (as the cars' scripts do). The joint
    // going with its car woke the car after it left the world, and Jolt stepped it outside its
    // broad phase (a heap overflow in QuadTree::GetBodyLocation, a crash without ASan)
    const Entity road = test::makeTransformEntity(*scene);
    std::vector<Entity> bodies;
    for (int i = 0; i < 2; i++){
        const Entity piece = test::makeTransformEntity(*scene, road);
        Transform& transform = scene->getComponent<Transform>(piece);
        transform.position = Vector3(i * 8.0f - 4.0f, 0.0f, 0.0f);
        transform.needUpdate = true;
        RigidbodyComponent rigidbody;
        rigidbody.type = BodyType::STATIC;
        Collider3D quad;
        quad.type = Collider3DType::MESH;
        quad.source = Collider3DSource::RAW_MESH;
        quad.vertices = {Vector3(-4, 0, -4), Vector3(-4, 0, 4), Vector3(4, 0, 4), Vector3(4, 0, -4)};
        quad.indices = {0, 1, 2, 0, 2, 3};
        rigidbody.colliders = {quad};
        scene->addComponent<RigidbodyComponent>(piece, rigidbody);
        bodies.push_back(piece);
    }
    std::vector<Entity> roots{road};
    for (int i = 0; i < 4; i++){
        const Entity car = box(Vector3(i * 2.0f - 3.0f, 0.3f, 0.0f), Vector3(1.0f, 0.5f, 1.5f), BodyType::DYNAMIC);
        roots.push_back(car);
        bodies.push_back(car);
    }
    const Entity post = box(Vector3(3.0f, 0.3f, 2.0f), Vector3(0.3f, 0.5f, 0.3f), BodyType::KINEMATIC);
    bodies.push_back(post);
    const Entity finish = box(Vector3(0.0f, 0.5f, 0.0f), Vector3(1.0f, 1.0f, 6.0f), BodyType::STATIC);
    scene->getComponent<RigidbodyComponent>(finish).sensor = true;
    roots.push_back(finish);
    bodies.push_back(finish);
    const Entity joint = test::makeTransformEntity(*scene);
    Joint3DComponent fixed;
    fixed.type = Joint3DType::FIXED;
    fixed.bodyA = roots[4];
    fixed.bodyB = post;
    scene->addComponent<Joint3DComponent>(joint, fixed);
    roots.push_back(joint);

    int contacts = 0;
    bool switchRoadOff = false;
    const auto read = [&](Rigidbody a, Rigidbody b){
        if (a.isValid() && b.isValid() && std::isfinite(a.getPosition().y + b.getPosition().y))
            contacts++;
        if (switchRoadOff){
            switchRoadOff = false;
            scene->setEntityActive(road, false);
        }
    };
    physics->onContactAdded3D.add("test", std::function<void(Rigidbody, Rigidbody, Contact3D)>([&](Rigidbody a, Rigidbody b, Contact3D){ read(a, b); }));
    physics->onContactPersisted3D.add("test", std::function<void(Rigidbody, Rigidbody, Contact3D)>([&](Rigidbody a, Rigidbody b, Contact3D){ read(a, b); }));
    physics->onContactRemoved3D.add("test", std::function<void(Rigidbody, Rigidbody, unsigned long, unsigned long)>(
        [&](Rigidbody a, Rigidbody b, unsigned long, unsigned long){ read(a, b); }));

    const auto inWorld = [&](Entity entity){
        const RigidbodyComponent& rigidbody = scene->getComponent<RigidbodyComponent>(entity);
        return !rigidbody.body.IsInvalid() && physics->getBodyInterface3D().IsAdded(rigidbody.body);
    };
    steps(60);
    ASSERT_GT(contacts, 0);
    for (Entity entity : bodies) ASSERT_TRUE(inWorld(entity));
    ASSERT_NE(scene->getComponent<Joint3DComponent>(joint).joint, nullptr);

    for (Entity entity : roots) scene->setEntityActive(entity, false);
    steps(30);
    for (Entity entity : bodies){
        if (entity != post){
            EXPECT_FALSE(inWorld(entity));
        }
    }
    EXPECT_EQ(scene->getComponent<Joint3DComponent>(joint).joint, nullptr);

    for (Entity entity : roots) scene->setEntityActive(entity, true);
    steps(30);
    for (Entity entity : bodies) EXPECT_TRUE(inWorld(entity));
    EXPECT_NE(scene->getComponent<Joint3DComponent>(joint).joint, nullptr);
    for (int i = 1; i <= 4; i++) EXPECT_GT(scene->getComponent<Transform>(roots[i]).worldPosition.y, 0.0f) << "a car fell through the road";

    switchRoadOff = true;
    steps(60);
    EXPECT_FALSE(switchRoadOff);
    EXPECT_FALSE(inWorld(bodies[0]));
    EXPECT_LT(scene->getComponent<Transform>(roots[1]).worldPosition.y, -1.0f) << "the cars fall once the road is gone";
    physics->onContactAdded3D.remove("test");
    physics->onContactPersisted3D.remove("test");
    physics->onContactRemoved3D.remove("test");
}

TEST_F(ContactEvents3DTest, BodiesOfSwitchedOffRootsStayAsleepWhateverDrivesThem){
    // #432 as the kart race has it: five kart roots (a dynamic capsule, a trigger child) on a road
    // of static mesh pieces, driven by a race script on another GameObject that sets every kart's
    // velocities each fixed step, switched-off karts included. A velocity, force, impulse or pose
    // set on a body out of the world woke it, and Jolt stepped it outside its broad phase
    // (QuadTree::NotifyBodiesAABBChanged from CheckSleepAndUpdateBounds on a job thread)
    const Entity road = test::makeTransformEntity(*scene);
    std::vector<Entity> pieces;
    for (int i = 0; i < 3; i++){
        const Entity piece = test::makeTransformEntity(*scene, road);
        Transform& transform = scene->getComponent<Transform>(piece);
        transform.position = Vector3(i * 16.0f - 16.0f, 0.0f, 0.0f);
        transform.needUpdate = true;
        RigidbodyComponent rigidbody;
        rigidbody.type = BodyType::STATIC;
        Collider3D quad;
        quad.type = Collider3DType::MESH;
        quad.source = Collider3DSource::RAW_MESH;
        quad.vertices = {Vector3(-8, 0, -8), Vector3(-8, 0, 8), Vector3(8, 0, 8), Vector3(8, 0, -8)};
        quad.indices = {0, 1, 2, 0, 2, 3};
        rigidbody.colliders = {quad};
        scene->addComponent<RigidbodyComponent>(piece, rigidbody);
        pieces.push_back(piece);
    }
    std::vector<Entity> karts;
    std::vector<Entity> triggers;
    for (int i = 0; i < 5; i++){
        const Entity kart = test::makeTransformEntity(*scene);
        Transform& transform = scene->getComponent<Transform>(kart);
        transform.position = Vector3(i * 1.6f - 3.2f, 0.45f, 0.0f);
        transform.needUpdate = true;
        RigidbodyComponent rigidbody;
        // CCar's init: rotation about X and Z locked, no gravity, no friction
        rigidbody.type = BodyType::DYNAMIC;
        rigidbody.friction = 0.0f;
        rigidbody.gravityFactor = 0.0f;
        rigidbody.allowedDOFs = static_cast<uint8_t>(RigidbodyAllowedDOF_TranslationX | RigidbodyAllowedDOF_TranslationY |
                                                     RigidbodyAllowedDOF_TranslationZ | RigidbodyAllowedDOF_RotationY);
        rigidbody.colliders.resize(1);
        rigidbody.colliders[0].type = Collider3DType::CAPSULE;
        rigidbody.colliders[0].radius = 0.4f;
        rigidbody.colliders[0].halfHeight = 0.3f;
        rigidbody.colliders[0].rotation = Quaternion(0.70710677f, 0.70710677f, 0.0f, 0.0f);
        scene->addComponent<RigidbodyComponent>(kart, rigidbody);
        karts.push_back(kart);

        const Entity trigger = test::makeTransformEntity(*scene, kart);
        RigidbodyComponent area;
        area.type = BodyType::KINEMATIC;
        area.sensor = true;
        area.colliders.resize(1);
        area.colliders[0].type = Collider3DType::BOX;
        area.colliders[0].width = 2.0f;
        area.colliders[0].height = 1.0f;
        area.colliders[0].depth = 2.0f;
        scene->addComponent<RigidbodyComponent>(trigger, area);
        triggers.push_back(trigger);
    }

    // the race script: every kart, whether its GameObject is active or not (CRace:onFixedUpdate)
    int frame = 0;
    const auto drive = [&](){
        for (size_t i = 0; i < karts.size(); i++){
            if (!scene->isEntityCreated(karts[i])) continue;
            Rigidbody rb(scene.get(), karts[i]);
            const float angle = frame * 0.05f + (float)i;
            const Vector3 position = rb.getPosition();
            rb.getRotation();
            rb.getCenterOfMassPosition();
            rb.setLinearVelocity(Vector3(std::cos(angle) * 4.0f, -0.5f, std::sin(angle) * 4.0f));
            rb.setAngularVelocity(Vector3(0.0f, 1.5f, 0.0f));
            ASSERT_TRUE(std::isfinite(position.x + position.y + position.z));
        }
    };
    // every other call a script can make on a body
    const auto poke = [&](Entity kart){
        Rigidbody rb(scene.get(), kart);
        rb.applyForce(Vector3(1.0e6f, 0.0f, 0.0f));
        rb.applyForce(Vector3(10.0f, 0.0f, 0.0f), rb.getPosition() + Vector3(0.0f, 0.3f, 0.0f));
        rb.applyTorque(Vector3(0.0f, 5.0f, 0.0f));
        rb.applyImpulse(Vector3(0.0f, 0.0f, 2.0f));
        rb.applyImpulse(Vector3(0.0f, 0.0f, 2.0f), rb.getPosition());
        rb.applyAngularImpulse(Vector3(0.0f, 1.0f, 0.0f));
        rb.setLinearVelocityClamped(Vector3(1.0f, 0.0f, 0.0f));
        rb.setAngularVelocityClamped(Vector3(0.0f, 1.0f, 0.0f));
        rb.setPosition(rb.getPosition() + Vector3(0.0f, 0.0f, 0.01f));
        rb.setRotation(rb.getRotation());
        rb.movePosition(rb.getPosition() + Vector3(0.05f, 0.0f, 0.0f));
        rb.wakeUp();
        rb.activate();
    };

    bool switchFromCallback = false;
    bool destroyFromCallback = false;
    int roadContacts = 0;
    const auto onContact = [&](Rigidbody a, Rigidbody b){
        const bool onRoad = std::find(pieces.begin(), pieces.end(), a.getEntity()) != pieces.end() ||
                            std::find(pieces.begin(), pieces.end(), b.getEntity()) != pieces.end();
        if (onRoad) roadContacts++;
        if (switchFromCallback){
            switchFromCallback = false;
            for (Entity kart : karts){
                scene->setEntityActive(kart, false);
                poke(kart);
            }
        }
        if (destroyFromCallback){
            destroyFromCallback = false;
            scene->destroyEntity(triggers.back());
            scene->destroyEntity(karts.back());
        }
    };
    physics->onContactAdded3D.add("test", std::function<void(Rigidbody, Rigidbody, Contact3D)>([&](Rigidbody a, Rigidbody b, Contact3D){ onContact(a, b); }));
    physics->onContactPersisted3D.add("test", std::function<void(Rigidbody, Rigidbody, Contact3D)>([&](Rigidbody a, Rigidbody b, Contact3D){ onContact(a, b); }));

    JPH::BodyInterface& bodies = physics->getBodyInterface3D();
    const auto bodyOf = [&](Entity entity){ return scene->getComponent<RigidbodyComponent>(entity).body; };
    const auto race = [&](int count, const std::function<void()>& check){
        for (int i = 0; i < count; i++, frame++){
            drive();
            resolveTransforms();
            scene->fixedUpdate(CONTACT_DT);
            resolveTransforms();
            check();
        }
    };
    const auto allOut = [&](){
        for (Entity entity : karts){
            if (!scene->isEntityCreated(entity)) continue;
            const JPH::BodyID id = bodyOf(entity);
            ASSERT_FALSE(bodies.IsAdded(id));
            ASSERT_FALSE(bodies.IsActive(id)) << "a body out of the world was woken";
        }
        for (Entity entity : triggers){
            if (!scene->isEntityCreated(entity)) continue;
            ASSERT_FALSE(bodies.IsAdded(bodyOf(entity)));
            ASSERT_FALSE(bodies.IsActive(bodyOf(entity)));
        }
    };
    const auto allIn = [&](){
        for (Entity entity : karts){
            if (!scene->isEntityCreated(entity)) continue;
            ASSERT_TRUE(bodies.IsAdded(bodyOf(entity)));
            ASSERT_TRUE(bodies.IsActive(bodyOf(entity)));
        }
        for (Entity entity : triggers){
            if (!scene->isEntityCreated(entity)) continue;
            ASSERT_TRUE(bodies.IsAdded(bodyOf(entity)));
        }
    };

    race(60, allIn);
    ASSERT_GT(roadContacts, 0);

    // switched off from script time, between two frames, then driven on and poked
    for (Entity kart : karts) scene->setEntityActive(kart, false);
    race(1, allOut);
    for (Entity kart : karts) poke(kart);
    allOut();
    race(30, allOut);

    // back on: bodies, contacts and motion as before
    std::vector<Vector3> before;
    for (Entity kart : karts) before.push_back(Rigidbody(scene.get(), kart).getPosition());
    for (Entity kart : karts) scene->setEntityActive(kart, true);
    roadContacts = 0;
    race(1, allIn);
    for (size_t i = 0; i < karts.size(); i++){
        EXPECT_LT(Rigidbody(scene.get(), karts[i]).getLinearVelocity().length(), 10.0f) << "kart " << i << " got the forces of while it was off";
    }
    race(29, allIn);
    EXPECT_GT(roadContacts, 0) << "the karts touch the road again";
    for (size_t i = 0; i < karts.size(); i++){
        const Vector3 now = Rigidbody(scene.get(), karts[i]).getPosition();
        EXPECT_GT((now - before[i]).length(), 0.5f) << "kart " << i << " drives again";
        EXPECT_GT(now.y, 0.0f) << "kart " << i << " fell through the road";
    }

    // switched off from inside a contact callback, poked there and driven on; one kart destroyed
    // from a callback while the others are off
    switchFromCallback = true;
    race(2, [](){});
    EXPECT_FALSE(switchFromCallback);
    race(30, allOut);
    destroyFromCallback = true;
    for (Entity kart : karts) scene->setEntityActive(kart, true);
    race(10, allIn);
    EXPECT_FALSE(destroyFromCallback);
    EXPECT_FALSE(scene->isEntityCreated(karts.back()));
    race(30, allIn);
    physics->onContactAdded3D.remove("test");
    physics->onContactPersisted3D.remove("test");
}

TEST_F(ContactEvents3DTest, ALevelSectionSwitchesOffAndOnUnderRestingBodies){
    // #433: a level section is switched with setActive on its root: 400 road pieces (static mesh
    // colliders) and 200 props (static boxes) leave the world and come back together, as often as
    // a game swaps circuits, while dynamic bodies rest on it. They fall to the ground below while it
    // is off, and rest on it again when put back. A switch costs one batch in the next step, not a
    // broad phase insert per body
    box(Vector3(0.0f, -3.5f, 0.0f), Vector3(100.0f, 1.0f, 100.0f), BodyType::STATIC);
    const Entity section = test::makeTransformEntity(*scene);
    std::vector<Entity> parts;
    for (int x = 0; x < 20; x++){
        for (int z = 0; z < 20; z++){
            const Entity piece = test::makeTransformEntity(*scene, section);
            Transform& transform = scene->getComponent<Transform>(piece);
            transform.position = Vector3(x * 2.0f - 19.0f, 0.0f, z * 2.0f - 19.0f);
            transform.needUpdate = true;
            RigidbodyComponent rigidbody;
            rigidbody.type = BodyType::STATIC;
            Collider3D quad;
            quad.type = Collider3DType::MESH;
            quad.source = Collider3DSource::RAW_MESH;
            quad.vertices = {Vector3(-1, 0, -1), Vector3(-1, 0, 1), Vector3(1, 0, 1), Vector3(1, 0, -1)};
            quad.indices = {0, 1, 2, 0, 2, 3};
            rigidbody.colliders = {quad};
            scene->addComponent<RigidbodyComponent>(piece, rigidbody);
            parts.push_back(piece);
        }
    }
    for (int i = 0; i < 200; i++){
        const Entity prop = box(Vector3((i % 20) * 2.0f - 19.0f, 0.25f, i < 100 ? -19.5f : 19.5f), Vector3(0.5f, 0.5f, 0.5f), BodyType::STATIC);
        scene->addEntityChild(section, prop, false);
        parts.push_back(prop);
    }
    std::vector<Entity> crates;
    for (int i = 0; i < 16; i++){
        crates.push_back(box(Vector3((i % 4) * 4.0f - 5.0f, 0.5f, (i / 4) * 4.0f - 5.0f), Vector3(1.0f, 1.0f, 1.0f), BodyType::DYNAMIC));
    }

    JPH::BodyInterface& bodies = physics->getBodyInterface3D();
    const auto partsIn = [&](){
        size_t in = 0;
        for (Entity part : parts){
            if (bodies.IsAdded(scene->getComponent<RigidbodyComponent>(part).body)) in++;
        }
        return in;
    };
    const auto height = [&](size_t i){ return Rigidbody(scene.get(), crates[i]).getPosition().y; };
    using Clock = std::chrono::steady_clock;
    const auto timedStep = [&](){
        resolveTransforms();
        const auto start = Clock::now();
        scene->fixedUpdate(CONTACT_DT);
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        resolveTransforms();
        return ms;
    };

    // the contact events a script sees with the section's parts: (added 0 / removed 1, body, body)
    const std::set<Entity> partSet(parts.begin(), parts.end());
    std::vector<std::tuple<int, Entity, Entity>> events;
    const auto record = [&](int kind, Rigidbody a, Rigidbody b){
        if (partSet.count(a.getEntity()) || partSet.count(b.getEntity()))
            events.emplace_back(kind, a.getEntity(), b.getEntity());
    };
    physics->onContactAdded3D.add("section", std::function<void(Rigidbody, Rigidbody, Contact3D)>([&](Rigidbody a, Rigidbody b, Contact3D){ record(0, a, b); }));
    physics->onContactRemoved3D.add("section", std::function<void(Rigidbody, Rigidbody, unsigned long, unsigned long)>(
        [&](Rigidbody a, Rigidbody b, unsigned long, unsigned long){ record(1, a, b); }));

    steps(60);
    ASSERT_EQ(partsIn(), parts.size());
    double steadyMs = 1e9, offMs = 0.0, onMs = 0.0;
    for (int cycle = 0; cycle < 6; cycle++){
        for (size_t i = 0; i < crates.size(); i++){
            EXPECT_GT(height(i), 0.3f) << "cycle " << cycle << ": crate " << i << " rests on the section";
        }
        steadyMs = std::min(steadyMs, timedStep());

        // off: out of the world in the next step (the scripts' Exits: PhysicsContactsTest), no
        // contact with it after that
        scene->setEntityActive(section, false);
        offMs = std::max(offMs, timedStep());
        EXPECT_EQ(partsIn(), 0u);
        events.clear();
        steps(60);
        EXPECT_TRUE(events.empty()) << "cycle " << cycle << ": events with the section after it went";
        for (size_t i = 0; i < crates.size(); i++){
            EXPECT_LT(height(i), -2.0f) << "cycle " << cycle << ": crate " << i << " falls to the ground once the section is off";
        }

        // on: back in the next step, and the crates put back on it touch it
        scene->setEntityActive(section, true);
        onMs = std::max(onMs, timedStep());
        EXPECT_EQ(partsIn(), parts.size());
        for (size_t i = 0; i < crates.size(); i++){
            Rigidbody crate(scene.get(), crates[i]);
            crate.setPosition(Vector3((i % 4) * 4.0f - 5.0f, 0.5f, (i / 4) * 4.0f - 5.0f));
            crate.setRotation(Quaternion());
            crate.setLinearVelocity(Vector3(0.0f, 0.0f, 0.0f));
            crate.setAngularVelocity(Vector3(0.0f, 0.0f, 0.0f));
        }
        events.clear();
        steps(60);
        EXPECT_NE(std::find_if(events.begin(), events.end(), [](const auto& event){ return std::get<0>(event) == 0; }), events.end())
            << "cycle " << cycle << ": the crates touch the section again";
    }
    physics->onContactAdded3D.remove("section");
    physics->onContactRemoved3D.remove("section");

    // a switch may cost a few steady steps, never a stall: printed always, enforced with perfSlack()
    const double limit = std::max(8.0, steadyMs * 4.0);
    std::printf("[bench] level section of %zu static bodies: steady step %.3f ms, switch off %.3f ms, switch on %.3f ms (budget %.3f)\n",
                parts.size(), steadyMs, offMs, onMs, limit);
    const double slack = testsupport::perfSlack();
    if (slack > 0.0){
        EXPECT_LE(offMs, limit * slack);
        EXPECT_LE(onMs, limit * slack);
    }
}

TEST_F(ContactEvents3DTest, BodiesSwitchedOffAndOnComeBackAtRest){
    // what main does with a body switched off and on with nothing called in between, pinned: Jolt
    // stops a body it removes, so a moving one comes back at rest, where it was, awake; the same for
    // setActive(false) and Rigidbody.enabled = false, dynamic and kinematic
    physics->setGravity3D(0.0f, 0.0f, 0.0f);
    std::vector<Entity> movers;
    for (int i = 0; i < 4; i++){
        const Entity entity = box(Vector3(i * 3.0f, 2.0f, 0.0f), Vector3(1.0f, 1.0f, 1.0f), i < 2 ? BodyType::DYNAMIC : BodyType::KINEMATIC);
        RigidbodyComponent& rigidbody = scene->getComponent<RigidbodyComponent>(entity);
        rigidbody.linearDamping = 0.0f;
        rigidbody.angularDamping = 0.0f;
        movers.push_back(entity);
    }
    const Entity sleeper = box(Vector3(20.0f, 2.0f, 0.0f), Vector3(1.0f, 1.0f, 1.0f), BodyType::DYNAMIC);
    steps(1);
    for (Entity entity : movers){
        Rigidbody rb(scene.get(), entity);
        rb.setLinearVelocity(Vector3(0.0f, 0.0f, 3.0f));
        rb.setAngularVelocity(Vector3(0.0f, 1.0f, 0.0f));
    }
    Rigidbody(scene.get(), sleeper).sleep();
    steps(5);
    JPH::BodyInterface& bodies = physics->getBodyInterface3D();
    const auto off = [&](Entity entity, bool on){
        if (entity == movers[1] || entity == movers[3]) Rigidbody(scene.get(), entity).setEnabled(on);
        else scene->setEntityActive(entity, on);
    };
    std::vector<Vector3> left;
    for (Entity entity : movers){
        EXPECT_GT(Rigidbody(scene.get(), entity).getLinearVelocity().length(), 2.9f);
        left.push_back(Rigidbody(scene.get(), entity).getPosition());
        off(entity, false);
    }
    scene->setEntityActive(sleeper, false);
    steps(10);
    for (size_t i = 0; i < movers.size(); i++){
        EXPECT_FALSE(bodies.IsAdded(scene->getComponent<RigidbodyComponent>(movers[i]).body));
        const Vector3 now = Rigidbody(scene.get(), movers[i]).getPosition();
        EXPECT_LT((now - left[i]).length(), 0.06f) << "body " << i << " moved one step at most before it left";
        left[i] = now;
        off(movers[i], true);
    }
    scene->setEntityActive(sleeper, true);
    steps(1);
    for (size_t i = 0; i < movers.size(); i++){
        Rigidbody rb(scene.get(), movers[i]);
        EXPECT_TRUE(bodies.IsAdded(scene->getComponent<RigidbodyComponent>(movers[i]).body));
        EXPECT_EQ(rb.getLinearVelocity().length(), 0.0f) << "body " << i << " comes back at rest";
        EXPECT_EQ(rb.getAngularVelocity().length(), 0.0f) << "body " << i << " comes back at rest";
        EXPECT_LT((rb.getPosition() - left[i]).length(), 1e-4f) << "body " << i << " comes back where it was";
    }
    EXPECT_TRUE(bodies.IsActive(scene->getComponent<RigidbodyComponent>(movers[0]).body)) << "a dynamic body comes back awake";
    EXPECT_TRUE(bodies.IsActive(scene->getComponent<RigidbodyComponent>(sleeper).body)) << "a sleeping body comes back awake";
}

TEST_F(ContactEvents3DTest, ScriptCallsOnBodiesOutOfTheSimulationAreIgnored){
    // #432's rule for a script that keeps driving a body out of the simulation (an inactive
    // GameObject, a disabled Rigidbody, a pooled object, a trigger, a kinematic body, a
    // CharacterController): every velocity, force, impulse, move and wake is ignored: nothing
    // crashes, nothing wakes, nothing is kept for later, and the body comes back at rest
    box(Vector3(0.0f, -0.5f, 0.0f), Vector3(60.0f, 1.0f, 60.0f), BodyType::STATIC);
    const Entity root = box(Vector3(-6.0f, 0.5f, 0.0f), Vector3(1.0f, 1.0f, 1.0f), BodyType::DYNAMIC);
    const Entity trigger = test::makeTransformEntity(*scene, root);
    {
        RigidbodyComponent area;
        area.type = BodyType::DYNAMIC;
        area.sensor = true;
        area.gravityFactor = 0.0f;
        area.colliders.resize(1);
        area.colliders[0].type = Collider3DType::SPHERE;
        area.colliders[0].radius = 1.0f;
        scene->addComponent<RigidbodyComponent>(trigger, area);
    }
    const Entity disabled = box(Vector3(-3.0f, 0.5f, 0.0f), Vector3(1.0f, 1.0f, 1.0f), BodyType::DYNAMIC);
    const Entity kinematic = box(Vector3(0.0f, 0.5f, 0.0f), Vector3(1.0f, 1.0f, 1.0f), BodyType::KINEMATIC);
    const Entity pooled = box(Vector3(3.0f, 0.5f, 0.0f), Vector3(1.0f, 1.0f, 1.0f), BodyType::DYNAMIC);
    const Entity walker = test::makeTransformEntity(*scene);
    {
        Transform& transform = scene->getComponent<Transform>(walker);
        transform.position = Vector3(6.0f, 1.1f, 0.0f);
        transform.needUpdate = true;
        scene->addComponent<CharacterControllerComponent>(walker, CharacterControllerComponent());
    }
    const std::vector<Entity> bodiesOut{root, trigger, disabled, kinematic, pooled};

    const auto poke = [&](Entity entity){
        Rigidbody rb(scene.get(), entity);
        rb.setLinearVelocity(Vector3(5.0f, 3.0f, 0.0f));
        rb.setAngularVelocity(Vector3(0.0f, 4.0f, 0.0f));
        rb.setLinearVelocityClamped(Vector3(5.0f, 3.0f, 0.0f));
        rb.setAngularVelocityClamped(Vector3(0.0f, 4.0f, 0.0f));
        rb.applyForce(Vector3(1.0e5f, 0.0f, 0.0f));
        rb.applyForce(Vector3(1.0e5f, 0.0f, 0.0f), rb.getPosition());
        rb.applyTorque(Vector3(0.0f, 1.0e4f, 0.0f));
        rb.applyImpulse(Vector3(0.0f, 100.0f, 0.0f));
        rb.applyImpulse(Vector3(0.0f, 100.0f, 0.0f), rb.getPosition());
        rb.applyAngularImpulse(Vector3(0.0f, 50.0f, 0.0f));
        rb.movePosition(rb.getPosition() + Vector3(0.0f, 1.0f, 0.0f));
        rb.moveRotation(Quaternion(0.70710677f, 0.0f, 0.70710677f, 0.0f));
        rb.wakeUp();
        rb.activate();
    };
    steps(30);
    JPH::BodyInterface& bodies = physics->getBodyInterface3D();
    const auto idOf = [&](Entity entity){ return scene->getComponent<RigidbodyComponent>(entity).body; };

    for (int cycle = 0; cycle < 3; cycle++){
        scene->setEntityActive(root, false);
        Rigidbody(scene.get(), disabled).setEnabled(false);
        scene->setEntityActive(kinematic, false);
        scene->setEntityActive(pooled, false);
        scene->setEntityActive(walker, false);
        // from the frame it was switched off, before the step takes it out, and on
        std::vector<Vector3> left;
        for (Entity entity : bodiesOut) left.push_back(Rigidbody(scene.get(), entity).getPosition());
        for (int i = 0; i < 20; i++){
            for (Entity entity : bodiesOut) poke(entity);
            // what reaches Jolt without Rigidbody (constraints, vehicles, the engine's own calls)
            if (i > 0){
                bodies.SetLinearVelocity(idOf(root), JPH::Vec3(0.0f, 0.0f, 5.0f));
                bodies.AddImpulse(idOf(pooled), JPH::Vec3(0.0f, 100.0f, 0.0f));
                bodies.ActivateBody(idOf(kinematic));
            }
            steps(1, [&]{ CharacterController(scene.get(), walker).move(Vector3(0.2f, 0.0f, 0.0f)); });
            for (size_t b = 0; b < bodiesOut.size(); b++){
                ASSERT_FALSE(bodies.IsAdded(idOf(bodiesOut[b]))) << "cycle " << cycle << ": body " << b;
                ASSERT_FALSE(bodies.IsActive(idOf(bodiesOut[b]))) << "cycle " << cycle << ": body " << b << " was woken";
                EXPECT_EQ(Rigidbody(scene.get(), bodiesOut[b]).getPosition(), left[b]) << "cycle " << cycle << ": body " << b << " moved";
            }
        }
        EXPECT_EQ(scene->getComponent<Transform>(walker).position.x, 6.0f) << "an inactive controller moved";

        scene->setEntityActive(root, true);
        Rigidbody(scene.get(), disabled).setEnabled(true);
        scene->setEntityActive(kinematic, true);
        scene->setEntityActive(pooled, true);
        scene->setEntityActive(walker, true);
        steps(1);
        for (size_t b = 0; b < bodiesOut.size(); b++){
            Rigidbody rb(scene.get(), bodiesOut[b]);
            EXPECT_TRUE(bodies.IsAdded(idOf(bodiesOut[b]))) << "cycle " << cycle << ": body " << b;
            EXPECT_LT(rb.getLinearVelocity().length(), 0.5f) << "cycle " << cycle << ": body " << b << " kept what it was given while off";
            EXPECT_LT(rb.getAngularVelocity().length(), 0.5f) << "cycle " << cycle << ": body " << b << " kept what it was given while off";
            EXPECT_LT((rb.getPosition() - left[b]).length(), 0.05f) << "cycle " << cycle << ": body " << b << " jumped";
        }
        // and switched on, a script drives it again
        Rigidbody(scene.get(), pooled).setLinearVelocity(Vector3(0.0f, 0.0f, 2.0f));
        steps(1);
        EXPECT_GT(Rigidbody(scene.get(), pooled).getLinearVelocity().z, 1.5f) << "cycle " << cycle;
        Input::beginFixedStep();
        CharacterController(scene.get(), walker).move(Vector3(0.2f, 0.0f, 0.0f));
        Input::endFixedStep();
        EXPECT_GT(scene->getComponent<Transform>(walker).position.x, 6.1f) << "cycle " << cycle << ": the controller moves again";
        Transform& transform = scene->getComponent<Transform>(walker);
        transform.position = Vector3(6.0f, 1.1f, 0.0f);
        transform.needUpdate = true;
        steps(10);
    }
}

}  // namespace ContactEvents3DTest_cpp
