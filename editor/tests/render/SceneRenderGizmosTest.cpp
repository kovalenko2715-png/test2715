// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Scene view's gizmos share their renderers per kind (docs/specs/S98-editor-tooling-gaps.md
// REQ-30, AC24 (a)): a gizmo object per GameObject took a system entity each (light 2, camera 2,
// sound 1, body 1), and the system range is 1..1000, so a large scene logged "No free system
// entity slot" and lost its gizmos. A kind takes a fixed number of system entities now, whatever
// the number of objects.//
// The zone gizmos (docs/specs/ambience-zones.md R20, AC13): where the handles of a selected Ambience Zone
// (sphere, turned and scaled box) and Audio Reverb Zone sit, what a drag along a handle's axis sets, the 2D
// view's handles in XY, and nothing gathered without a selected zone.

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"
#include "support/PosixCompat.h"
#include "LogCapture.h"

#include "AppSettings.h"
#include "Engine.h"
#include "Project.h"
#include "object/Camera.h"
#include "render/SceneRender.h"
#include "component/LightComponent.h"
#include "component/RigidbodyComponent.h"
#include "component/SpringBonesComponent.h"
#include "component/Transform.h"
#include "render/gizmo/ZoneGizmos.h"
#include "math/Ray.h"
#include "component/AudioReverbZoneComponent.h"
#include "component/AmbienceZoneComponent.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace SceneRenderGizmosTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    Project* gizmoProject() {
        static std::unique_ptr<Project> project = []() {
            const fs::path root = fs::temp_directory_path() / ("jasper-gizmo-entities-" + std::to_string(::getpid()));
            fs::remove_all(root);
            fs::create_directories(root / "config");
            setenv("XDG_CONFIG_HOME", (root / "config").c_str(), 1);
            const fs::path dir = root / "project";
            fs::create_directories(dir / ".jasperengine");
            std::ofstream(dir / "project.yaml") << "name: gizmos\n";
            AppSettings::initialize();
            std::unique_ptr<Project> out(new Project());
            editor::test::useProjectPaths(out.get());
            Engine::pauseGameEvents(true);
            Engine::setAsyncLoading(false);
            if (!out->loadProject(dir, false)) throw std::runtime_error("the gizmo test project did not load");
            return out;
        }();
        editor::test::useProjectPaths(project.get());
        return project.get();
    }

    // a GameObject of the scene with a Transform at `position` (the Scene view's entities)
    Entity addObject(SceneProject* sceneProject, const Vector3& position) {
        Scene* scene = sceneProject->scene;
        const Entity entity = scene->createEntity();
        Transform transform;
        transform.position = position;
        scene->addComponent<Transform>(entity, transform);
        sceneProject->entities.push_back(entity);
        return entity;
    }

}

TEST(SceneRenderGizmos, SystemEntitiesPerKind) {
    Project* project = gizmoProject();
    project->createNewScene("Gizmos", SceneType::SCENE_3D);
    const uint32_t sceneId = project->getSelectedSceneId();
    SceneProject* sceneProject = project->getScene(sceneId);
    ASSERT_TRUE(sceneProject && sceneProject->scene && sceneProject->sceneRender);
    Scene* scene = sceneProject->scene;
    // every body's wire is drawn, not only a selected one's
    sceneProject->displaySettings.showAllBodies = true;

    project->updateSceneRender(sceneId);
    const size_t before = scene->getSystemEntityCount();

    const ::jasperengine::test::LogCapture capture;
    Entity lastLight = NULL_ENTITY;
    for (int i = 0; i < 500; i++) {
        lastLight = addObject(sceneProject, Vector3((float)(i % 25) * 2.0f, 0.0f, (float)(i / 25) * 2.0f));
        LightComponent light;
        light.type = LightType::POINT;
        scene->addComponent<LightComponent>(lastLight, light);

        const Entity body = addObject(sceneProject, Vector3((float)(i % 25) * 2.0f, 5.0f, (float)(i / 25) * 2.0f));
        RigidbodyComponent rigidbody;
        rigidbody.colliders.push_back(Collider3D());
        scene->addComponent<RigidbodyComponent>(body, rigidbody);
    }
    // a selected light shows its shape too
    sceneProject->selectedEntities = {lastLight};
    project->updateSceneRender(sceneId);
    project->updateSceneRender(sceneId);

    const size_t gizmoEntities = scene->getSystemEntityCount() - before;
    // the icons, the light shapes and the body wires: one renderer each
    EXPECT_LE(gizmoEntities, 3u) << "1,000 GameObjects with gizmos took " << gizmoEntities << " system entities";
    EXPECT_EQ(capture.count(D_LOG_ERROR, "No free system entity slot"), 0u);

    sceneProject->selectedEntities.clear();
    sceneProject->isModified = false;
}

// A Spring Bones collider's handles are picked only while Gizmos > Animation > Spring Bones draws them
// (R35): with the gizmo off, a click on the collider selects through it instead of starting a drag.
TEST(SceneRenderGizmos, SpringHandlesArePickedOnlyWithTheGizmoOn) {
    Project* project = gizmoProject();
    project->createNewScene("SpringHandles", SceneType::SCENE_3D);
    const uint32_t sceneId = project->getSelectedSceneId();
    SceneProject* sceneProject = project->getScene(sceneId);
    ASSERT_TRUE(sceneProject && sceneProject->scene && sceneProject->sceneRender);
    SceneRender* render = sceneProject->sceneRender;
    project->updateSceneRender(sceneId);

    const Vector3 centre = render->getCamera()->getWorldTarget();
    const Entity owner = addObject(sceneProject, centre);
    SpringBonesComponent springs;
    SpringBoneCollider collider;
    collider.radius = 0.5f;
    springs.colliders.push_back(collider);
    sceneProject->scene->addComponent<SpringBonesComponent>(owner, springs);
    sceneProject->selectedEntities = {owner};

    sceneProject->displaySettings.showSpringBones = true;
    project->updateSceneRender(sceneId);
    project->updateSceneRender(sceneId);
    Vector3 handle;
    ASSERT_TRUE(render->getSpringHandleWorld(owner, 0, handle));
    Vector2 screen;
    ASSERT_TRUE(render->worldToScreen(handle, screen));
    EXPECT_EQ(render->hitTestSpringHandle(owner, screen.x, screen.y), 0) << "the centre handle under the mouse, the gizmo on";

    sceneProject->displaySettings.showSpringBones = false;
    project->updateSceneRender(sceneId);
    EXPECT_EQ(render->hitTestSpringHandle(owner, screen.x, screen.y), -1) << "no handle with the gizmo off";

    sceneProject->selectedEntities.clear();
    sceneProject->isModified = false;
}

namespace {

    Entity zoneGizmoEntity(Scene& scene, const Vector3& position, const Quaternion& rotation = Quaternion(), const Vector3& scale = Vector3(1, 1, 1)) {
        const Entity entity = scene.createEntity();
        Transform transform;
        transform.position = position;
        transform.worldPosition = position;
        transform.worldRotation = rotation;
        transform.worldScale = scale;
        scene.addComponent<Transform>(entity, transform);
        return entity;
    }

    const ZoneGizmoHandle* zoneGizmoFind(const ZoneGizmoSet& set, const std::string& name) {
        for (const ZoneGizmoHandle& handle : set.handles) {
            if (handle.name() == name) return &handle;
        }
        return nullptr;
    }

    float zoneGizmoGap(const Vector3& a, const Vector3& b) {
        return (a - b).length();
    }

}

TEST(ZoneGizmos, NothingWithoutASelectedZone) {
    Scene scene;
    const Entity zone = zoneGizmoEntity(scene, Vector3(0, 0, 0));
    scene.addComponent<AmbienceZoneComponent>(zone, AmbienceZoneComponent());
    const Entity plain = zoneGizmoEntity(scene, Vector3(1, 0, 0));
    ZoneGizmoSet set;
    ZoneGizmos::gather(&scene, {}, false, set);
    EXPECT_TRUE(set.shapes.empty());
    ZoneGizmos::gather(&scene, {plain}, false, set);
    EXPECT_TRUE(set.shapes.empty());
    EXPECT_TRUE(set.handles.empty());
}

TEST(ZoneGizmos, ASphereHasSixRadiusHandlesAtTheScaledRadius) {
    Scene scene;
    const Entity entity = zoneGizmoEntity(scene, Vector3(1, 2, 3), Quaternion(), Vector3(1, 3, 2));
    AmbienceZoneComponent zone;
    zone.radius = 4.0f;
    scene.addComponent<AmbienceZoneComponent>(entity, zone);
    ZoneGizmoSet set;
    ZoneGizmos::gather(&scene, {entity}, false, set);
    ASSERT_EQ(set.shapes.size(), 1u);
    EXPECT_FLOAT_EQ(set.shapes[0].half.x, 12.0f) << "the largest scale";
    ASSERT_EQ(set.handles.size(), 6u);
    const ZoneGizmoHandle* up = zoneGizmoFind(set, "radius.y+");
    ASSERT_NE(up, nullptr);
    EXPECT_LT(zoneGizmoGap(up->position, Vector3(1, 14, 3)), 1e-4f);
    EXPECT_EQ(up->component(), ComponentType::AmbienceZoneComponent);
    EXPECT_STREQ(up->property(), "radius");
    ASSERT_NE(zoneGizmoFind(set, "radius.z-"), nullptr);
    EXPECT_LT(zoneGizmoGap(zoneGizmoFind(set, "radius.z-")->position, Vector3(1, 2, -9)), 1e-4f);

    // the pointer's ray crossing the +X line at 9 world units out: radius 3 before the scale
    const ZoneGizmoHandle* right = zoneGizmoFind(set, "radius.x+");
    ASSERT_NE(right, nullptr);
    const Ray ray(Vector3(10, 2, 20), Vector3(0, 0, -1));
    EXPECT_NEAR(ZoneGizmos::distanceAlong(*right, ray), 9.0f, 1e-4f);
    EXPECT_NEAR(ZoneGizmos::valueFor(*right, 9.0f), 3.0f, 1e-5f);
    // past the centre it stops at 0
    EXPECT_FLOAT_EQ(ZoneGizmos::distanceAlong(*right, Ray(Vector3(-5, 2, 20), Vector3(0, 0, -1))), 0.0f);

    std::vector<Vector3> segments;
    ZoneGizmos::outline(set.shapes[0], segments);
    ASSERT_EQ(segments.size() % 2, 0u);
    for (const Vector3& point : segments) EXPECT_NEAR(zoneGizmoGap(point, Vector3(1, 2, 3)), 12.0f, 1e-3f);
}

TEST(ZoneGizmos, ATurnedScaledBoxHasAHandleOnEachFace) {
    Scene scene;
    const Entity entity = zoneGizmoEntity(scene, Vector3(0, 0, 0), Quaternion(90.0f, Vector3(0, 1, 0)), Vector3(2, 1, 1));
    AmbienceZoneComponent zone;
    zone.shape = AmbienceZoneShape::BOX;
    zone.size = Vector3(4, 6, 8);
    scene.addComponent<AmbienceZoneComponent>(entity, zone);
    ZoneGizmoSet set;
    ZoneGizmos::gather(&scene, {entity}, false, set);
    ASSERT_EQ(set.shapes.size(), 1u);
    ASSERT_EQ(set.handles.size(), 6u);
    const ZoneGizmoHandle* x = zoneGizmoFind(set, "size.x+");
    ASSERT_NE(x, nullptr);
    // local +x (4 x 2 = 8 wide) turned 90 degrees about Y lies along world z
    EXPECT_NEAR(std::fabs(x->position.z), 4.0f, 1e-4f);
    EXPECT_NEAR(x->position.x, 0.0f, 1e-4f);
    EXPECT_STREQ(x->property(), "size");
    const ZoneGizmoHandle* y = zoneGizmoFind(set, "size.y-");
    ASSERT_NE(y, nullptr);
    EXPECT_LT(zoneGizmoGap(y->position, Vector3(0, -3, 0)), 1e-4f);
    // dragged to 6 world units from the centre: a face at 6, so 12 wide, 6 before the x scale of 2
    EXPECT_NEAR(ZoneGizmos::valueFor(*x, 6.0f), 6.0f, 1e-5f);
    EXPECT_NEAR(ZoneGizmos::valueFor(*y, 5.0f), 10.0f, 1e-5f);

    std::vector<Vector3> segments;
    ZoneGizmos::outline(set.shapes[0], segments);
    EXPECT_EQ(segments.size(), 24u) << "12 edges";
}

TEST(ZoneGizmos, AReverbZoneHasItsMinAndMaxSpheres) {
    Scene scene;
    const Entity entity = zoneGizmoEntity(scene, Vector3(0, 0, 0), Quaternion(), Vector3(5, 5, 5));
    AudioReverbZoneComponent reverb;
    reverb.minDistance = 2.0f;
    reverb.maxDistance = 6.0f;
    scene.addComponent<AudioReverbZoneComponent>(entity, reverb);
    ZoneGizmoSet set;
    ZoneGizmos::gather(&scene, {entity}, false, set);
    ASSERT_EQ(set.shapes.size(), 2u);
    ASSERT_EQ(set.handles.size(), 12u);
    const ZoneGizmoHandle* inner = zoneGizmoFind(set, "minDistance.x+");
    const ZoneGizmoHandle* outer = zoneGizmoFind(set, "maxDistance.x+");
    ASSERT_NE(inner, nullptr);
    ASSERT_NE(outer, nullptr);
    EXPECT_EQ(inner->component(), ComponentType::AudioReverbZoneComponent);
    EXPECT_LT(zoneGizmoGap(inner->position, Vector3(2, 0, 0)), 1e-4f) << "world distances: no scale";
    EXPECT_LT(zoneGizmoGap(outer->position, Vector3(6, 0, 0)), 1e-4f);
    EXPECT_NEAR(ZoneGizmos::valueFor(*outer, 7.5f), 7.5f, 1e-5f);
}

TEST(ZoneGizmos, A2DViewHasHandlesInXYOnly) {
    Scene scene;
    const Entity entity = zoneGizmoEntity(scene, Vector3(10, 20, 0), Quaternion(), Vector3(2, 3, 9));
    AmbienceZoneComponent zone;
    zone.radius = 5.0f;
    scene.addComponent<AmbienceZoneComponent>(entity, zone);
    ZoneGizmoSet set;
    ZoneGizmos::gather(&scene, {entity}, true, set);
    ASSERT_EQ(set.handles.size(), 4u);
    EXPECT_EQ(zoneGizmoFind(set, "radius.z+"), nullptr);
    EXPECT_FLOAT_EQ(set.shapes[0].half.x, 15.0f) << "the largest of the x and y scales, as the 2D test";
}

}  // namespace SceneRenderGizmosTest_cpp
