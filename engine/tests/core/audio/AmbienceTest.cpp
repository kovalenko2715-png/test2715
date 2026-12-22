// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The ambience pass (docs/specs/ambience-zones.md R13, R15): no allocation a frame while the listener
// stays in its zones, a zone whose event is missing included.

#include <gtest/gtest.h>

#include "Engine.h"
#include "Scene.h"
#include "audio/Ambience.h"
#include "component/AmbienceZoneComponent.h"
#include "component/CameraComponent.h"
#include "component/Transform.h"
#include "support/AllocationCounter.h"

namespace AmbienceTest_cpp {

using namespace jasperengine;

TEST(Ambience, NoAllocationAFrameInSteadyState) {
    if (!testsupport::countsAllocations()) GTEST_SKIP() << "this binary cannot count allocations";
    Ambience::reset();
    Scene scene;
    Engine::setScene(&scene);
    const Entity camera = scene.createEntity();
    scene.addComponent<Transform>(camera, Transform());
    CameraComponent component;
    component.type = CameraType::CAMERA_PERSPECTIVE;
    component.worldTarget = Vector3(0, 0, -1);
    component.steadyWorldUp = Vector3(0, 1, 0);
    scene.addComponent<CameraComponent>(camera, component);
    scene.setCamera(camera);
    for (int i = 0; i < 16; i++) {
        const Entity entity = scene.createEntity();
        Transform transform;
        transform.worldPosition = Vector3((float)i, 0.0f, 0.0f);
        scene.addComponent<Transform>(entity, transform);
        AmbienceZoneComponent zone;
        zone.radius = 100.0f;
        zone.priority = i;
        zone.shape = i % 2 ? AmbienceZoneShape::BOX : AmbienceZoneShape::SPHERE;
        zone.size = Vector3(300.0f, 300.0f, 300.0f);
        // the best zone names an event that does not resolve: looked up once, reported missing
        if (i == 15) zone.events = {AssetRef("gone.soundevent")};
        scene.addComponent<AmbienceZoneComponent>(entity, zone);
    }
    for (int i = 0; i < 10; i++) Ambience::update(&scene, 0.02);
    ASSERT_EQ(Ambience::status().events.size(), 1u);
    testsupport::ThreadAllocationCount count;
    for (int i = 0; i < 200; i++) Ambience::update(&scene, 0.02);
    EXPECT_EQ(count.count(), 0u);
    Ambience::reset();
    Engine::removeScene(&scene);
}

}  // namespace AmbienceTest_cpp
