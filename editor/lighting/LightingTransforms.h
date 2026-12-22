// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// What the lighting editor reads of a Transform (world position, rotation, scale and matrix, the parent),
// in one translation unit: the lighting sources stay out of Transform.h's rebuild fan-out
// (tools/check_fanout.py, docs/testing.md "Build speed"). World values are as the last transform
// update left them.

#include "ecs/Entity.h"
#include "math/Matrix4.h"
#include "math/Quaternion.h"
#include "math/Vector3.h"

namespace jasperengine {
    class Scene;
}

namespace jasperengine::editor::lightingtransform {

    // false when the entity has no Transform (the out value is left as it was)
    bool worldPosition(const Scene& scene, Entity entity, Vector3& out);
    bool worldRotation(const Scene& scene, Entity entity, Quaternion& out);
    bool worldScale(const Scene& scene, Entity entity, Vector3& out);
    bool modelMatrix(const Scene& scene, Entity entity, Matrix4& out);
    // NULL_ENTITY at the root or without a Transform
    Entity parentOf(const Scene& scene, Entity entity);
    // its Transform's visible flag (false without a Transform)
    bool isVisible(const Scene& scene, Entity entity);
    // the world values of every Transform that needs an update (updateWorldTransforms): what a
    // check made before the next frame reads
    void updateWorldValues(Scene& scene);

}
