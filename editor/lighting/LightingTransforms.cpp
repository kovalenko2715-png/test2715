// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "lighting/LightingTransforms.h"

#include "Scene.h"
#include "component/Transform.h"
#include "subsystem/TransformPropagation.h"

namespace jasperengine::editor::lightingtransform {

    namespace {

        const Transform* lightingTransformOf(const Scene& scene, Entity entity){
            return scene.getComponentArray<Transform>()->findComponent(entity);
        }

    }

    bool worldPosition(const Scene& scene, Entity entity, Vector3& out){
        const Transform* transform = lightingTransformOf(scene, entity);
        if (transform) out = transform->worldPosition;
        return transform != nullptr;
    }

    bool worldRotation(const Scene& scene, Entity entity, Quaternion& out){
        const Transform* transform = lightingTransformOf(scene, entity);
        if (transform) out = transform->worldRotation;
        return transform != nullptr;
    }

    bool worldScale(const Scene& scene, Entity entity, Vector3& out){
        const Transform* transform = lightingTransformOf(scene, entity);
        if (transform) out = transform->worldScale;
        return transform != nullptr;
    }

    bool modelMatrix(const Scene& scene, Entity entity, Matrix4& out){
        const Transform* transform = lightingTransformOf(scene, entity);
        if (transform) out = transform->modelMatrix;
        return transform != nullptr;
    }

    Entity parentOf(const Scene& scene, Entity entity){
        const Transform* transform = lightingTransformOf(scene, entity);
        return transform ? transform->parent : NULL_ENTITY;
    }

    void updateWorldValues(Scene& scene){
        updateWorldTransforms(scene);
    }

    bool isVisible(const Scene& scene, Entity entity){
        const Transform* transform = lightingTransformOf(scene, entity);
        return transform && transform->visible;
    }

}
