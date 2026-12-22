// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A billboard faces the camera through RenderSystem's MVP pass, which runs only for a moved
// Transform or a moved view. So the GameObject billboard setters mark the Transform for update:
// a billboard turned on, or a flag changed, on a still object under a still camera takes effect
// on the next frame, not after the object's next move (#1370).

#include "Scene.h"
#include "component/CameraComponent.h"
#include "component/Transform.h"
#include "object/GameObject.h"
#include "subsystem/RenderSystem.h"

#include <gtest/gtest.h>

#include <cmath>

namespace BillboardTest_cpp {

using namespace jasperengine;

namespace {

    constexpr double kFrame = 1.0 / 60.0;

    // a still object at the origin and a still camera off its +Z axis, both settled
    struct BillboardScene {
        Scene scene;
        Entity object = NULL_ENTITY;
        Entity camera = NULL_ENTITY;

        BillboardScene(){
            object = scene.createEntity();
            scene.addComponent<Transform>(object, {});

            camera = scene.createEntity();
            scene.addComponent<Transform>(camera, {});
            scene.getComponent<Transform>(camera).position = Vector3(8.0f, 3.0f, 1.0f);
            // turned, so its view is not the identity a fake billboard's model-view keeps
            scene.getComponent<Transform>(camera).rotation = Quaternion(0.0f, 40.0f, 0.0f);
            CameraComponent cameraComponent;
            cameraComponent.type = CameraType::CAMERA_PERSPECTIVE;
            cameraComponent.useTarget = false;
            scene.addComponent<CameraComponent>(camera, cameraComponent);
            scene.setCamera(camera);

            frames(3);
        }

        void frames(int count){
            for (int i = 0; i < count; i++)
                scene.getSystem<RenderSystem>()->update(kFrame);
        }

        // a spherical billboard already facing the camera, set without the setters, so a test
        // sees only the setter it calls
        void billboardSettled(){
            objectTransform().billboard = true;
            objectTransform().needUpdate = true;
            frames(1);
        }

        Transform& objectTransform(){ return scene.getComponent<Transform>(object); }

        // the object's world +Z, the side a billboard turns to the camera
        Vector3 facing(){ return objectTransform().worldRotation * Vector3(0.0f, 0.0f, 1.0f); }

        Vector3 toCamera(bool cylindrical){
            Vector3 eye = scene.getComponent<Transform>(camera).worldPosition;
            if (cylindrical)
                eye.y = objectTransform().worldPosition.y;
            return (eye - objectTransform().worldPosition).normalized();
        }
    };

}

TEST(Billboard, SetOnAStillObjectFacesTheCameraNextFrame){
    // both overloads: the flag alone, and the flag with fake and cylindrical
    for (int overload = 0; overload < 2; overload++){
        SCOPED_TRACE(overload == 0 ? "setBillboard(bool)" : "setBillboard(bool, bool, bool)");
        BillboardScene b;
        ASSERT_LT(b.facing().dotProduct(b.toCamera(false)), 0.5f);

        GameObject gameObject(&b.scene, b.object);
        if (overload == 0)
            gameObject.setBillboard(true);
        else
            gameObject.setBillboard(true, false, false);
        b.frames(1);

        EXPECT_GT(b.facing().dotProduct(b.toCamera(false)), 0.999f)
            << "facing (" << b.facing().x << ", " << b.facing().y << ", " << b.facing().z << ")";
    }
}

TEST(Billboard, CylindricalSetOnAStillObjectTurnsNextFrame){
    BillboardScene b;
    b.billboardSettled();
    // the spherical facing tilts up to the camera: the cylindrical one does not
    ASSERT_GT(b.facing().dotProduct(b.toCamera(false)), 0.999f);
    ASSERT_LT(b.facing().dotProduct(b.toCamera(true)), 0.99f);

    GameObject(&b.scene, b.object).setCylindricalBillboard(true);
    b.frames(1);

    EXPECT_GT(b.facing().dotProduct(b.toCamera(true)), 0.999f)
        << "facing (" << b.facing().x << ", " << b.facing().y << ", " << b.facing().z << ")";
    EXPECT_NEAR(b.facing().y, 0.0f, 1e-3f);
}

TEST(Billboard, FakeSetOnAStillObjectDropsItsRotationNextFrame){
    BillboardScene b;
    b.billboardSettled();

    GameObject(&b.scene, b.object).setFakeBillboard(true);
    b.frames(1);

    // a fake billboard's model-view keeps the scale only: its X and Z columns stay on the axes
    // (the Y column may carry the render flip)
    const CameraComponent& camera = b.scene.getComponent<CameraComponent>(b.camera);
    const Matrix4 modelView = camera.projectionMatrix.inverse() * b.objectTransform().modelViewProjectionMatrix;
    EXPECT_NEAR(modelView.get(0, 0), 1.0f, 1e-3f);
    EXPECT_NEAR(modelView.get(0, 1), 0.0f, 1e-3f);
    EXPECT_NEAR(modelView.get(0, 2), 0.0f, 1e-3f);
    EXPECT_NEAR(modelView.get(2, 0), 0.0f, 1e-3f);
    EXPECT_NEAR(modelView.get(2, 1), 0.0f, 1e-3f);
    EXPECT_NEAR(modelView.get(2, 2), 1.0f, 1e-3f);
}

}
