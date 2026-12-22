// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The effector pass (docs/specs/physics-gameplay-volumes.md R36, AC5): 64 dynamic bodies inside
// one Area Effector, the pass before a step timed alone; and a 600-step trajectory sweep. Printed; enforced with
// JASPER_TEST_PERF_SLACK (the benchmark run), failing at 1.5x the 0.05 ms budget.

#include "Engine.h"
#include "Scene.h"
#include "component/EffectorComponents.h"
#include "component/RigidbodyComponent.h"
#include "component/Transform.h"
#include "physics/PhysicsQueries3D.h"
#include "physics/PhysicsVolumes.h"
#include "subsystem/PhysicsSystem.h"
#include "subsystem/RenderSystem.h"
#include "support/AllocationCounter.h"
#include "../ecs/EcsTestUtil.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <memory>
#include <vector>

namespace EffectorsBenchTest_cpp {

using namespace jasperengine;

TEST(EffectorsBench, SixtyFourBodiesInOneArea){
    constexpr float DT = 1.0f / 60.0f;
    const float updateTime = Engine::getUpdateTime();
    Engine::setUpdateTime(DT);
    {
        auto scene = std::make_unique<Scene>();
        test::disableSubSystems(*scene);
        scene->getScheduler().setEnabled("PhysicsSystem", true);
        PhysicsSystem* physics = scene->getSystem<PhysicsSystem>().get();
        physics->setGravity3D(0.0f, 0.0f, 0.0f);

        const Entity effector = test::makeTransformEntity(*scene);
        RigidbodyComponent zone;
        zone.type = BodyType::STATIC;
        zone.colliders.resize(1);
        zone.colliders[0].type = Collider3DType::BOX;
        zone.colliders[0].width = zone.colliders[0].height = zone.colliders[0].depth = 200.0f;
        zone.colliders[0].isTrigger = true;
        scene->addComponent<RigidbodyComponent>(effector, zone);
        AreaEffectorComponent area;
        area.forceMagnitude = 1.0f;
        area.drag = 0.1f;
        scene->addComponent<AreaEffectorComponent>(effector, area);

        for (int i = 0; i < 64; i++){
            const Entity entity = test::makeTransformEntity(*scene);
            Transform& transform = scene->getComponent<Transform>(entity);
            transform.position = Vector3(-28.0f + 8.0f * (float)(i % 8), 0.0f, -28.0f + 8.0f * (float)(i / 8));
            transform.needUpdate = true;
            RigidbodyComponent rigidbody;
            rigidbody.type = BodyType::DYNAMIC;
            rigidbody.allowSleeping = false;
            rigidbody.colliders.resize(1);
            rigidbody.colliders[0].type = Collider3DType::BOX;
            scene->addComponent<RigidbodyComponent>(entity, rigidbody);
        }
        auto resolve = [&](){
            auto transforms = scene->getComponentArray<Transform>();
            for (size_t t = 0; t < transforms->size(); t++){
                Transform& transform = transforms->getComponentFromIndex(t);
                if (transform.needUpdate)
                    scene->getSystem<RenderSystem>()->updateTransform(transform, transforms->getEntity(t));
            }
        };
        for (int i = 0; i < 10; i++){
            resolve();
            scene->fixedUpdate(DT);
        }
        ASSERT_EQ(scene->getComponent<AreaEffectorComponent>(effector).runtime.bodies.size(), 64u) << "every body in the area";

        constexpr int steps = 300;
        double total = 0.0;
        for (int i = 0; i < steps; i++){
            const auto start = std::chrono::steady_clock::now();
            physics->getVolumes().preStep3D(DT);
            total += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            resolve();
            scene->fixedUpdate(DT);
        }
        const double ms = total / steps;
        std::printf("[bench] Area Effector, 64 bodies %.4f ms a step (budget 0.05 ms desktop)\n", ms);
        if (testsupport::perfSlack() > 0.0){
            EXPECT_LE(ms, 0.05 * 1.5 * testsupport::perfSlack());
        }

        // R36: a 600-step arc swept with a sphere through the same world
        TrajectoryOptions options;
        options.timeStep = DT;
        options.maxTime = 10.0f;
        std::vector<Vector3> points;
        float time = 0.0f;
        const auto start = std::chrono::steady_clock::now();
        PhysicsQueries3D::predictTrajectory(scene.get(), Vector3(-90, 50, -90), Vector3(1, 0, 1), Vector3(0, 0, 0), 0.25f, options, points, time);
        const double sweep = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        EXPECT_EQ(points.size(), 601u);
        std::printf("[bench] predictTrajectory, 600 steps with a sphere %.4f ms (budget 1 ms desktop)\n", sweep);
        if (testsupport::perfSlack() > 0.0){
            EXPECT_LE(sweep, 1.0 * 1.5 * testsupport::perfSlack());
        }
    }
    Engine::setUpdateTime(updateTime);
}

}  // namespace EffectorsBenchTest_cpp
