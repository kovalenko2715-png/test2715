// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Scene view gizmos of the Launch Pads and effectors (docs/specs/physics-gameplay-volumes.md
// R28): a pad's analytic arc to its target (red out of reach), an effector's push or belt direction.
// Shared by the 3D and 2D scene renderers, which give their own line batch.

#pragma once

#include "ecs/Entity.h"
#include "math/Vector3.h"
#include "math/Vector4.h"

#include <functional>

namespace jasperengine {
    class Scene;
}

namespace jasperengine::editor {

    using PhysicsGizmoLine = std::function<void(const Vector3&, const Vector3&, const Vector4&)>;

    // the gizmos of the GameObject's pads and effectors of that dimension (none: nothing)
    void physicsVolumeGizmos(Scene* scene, Entity entity, bool highlighted, bool is2D, const PhysicsGizmoLine& line);

}
