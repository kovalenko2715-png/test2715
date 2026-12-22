// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef SPRINGBONES_COMPONENT_H
#define SPRINGBONES_COMPONENT_H

#include "Export.h"
#include "component/CapsuleShadowCasterComponent.h"
#include "ecs/Entity.h"
#include "math/Vector3.h"

#include <memory>
#include <string>
#include <vector>

namespace jasperengine{

    namespace anim{ struct SpringBonesRuntime; }

    enum class SpringColliderShape{
        SPHERE,
        CAPSULE
    };

    // One chain: its root bone (found by name under the GameObject) and every bone under it. The
    // root follows the animation; the bones below swing after it (Dynamic Bone's vocabulary).
    struct JASPERENGINE_API SpringBoneChain{
        std::string name;
        std::string rootBone;
        float stiffness = 0.1f;             // 0..1: the pull back to the animated pose per step
        float damping = 0.2f;               // 0..1: the velocity lost per step
        Vector3 gravity = Vector3(0.0f, -9.81f, 0.0f);   // m/s², world
        float drag = 0.4f;                  // 0..1: how much the bones trail when the character moves
        float angleLimit = 60.0f;           // degrees from the animated direction (180: none)
        float radius = 0.02f;               // the bones' collision radius, metres
        bool enabled = true;

        bool operator==(const SpringBoneChain& o) const{
            return name == o.name && rootBone == o.rootBone && stiffness == o.stiffness && damping == o.damping && gravity == o.gravity &&
                   drag == o.drag && angleLimit == o.angleLimit && radius == o.radius && enabled == o.enabled;
        }
        bool operator!=(const SpringBoneChain& o) const{ return !(*this == o); }
    };

    // A sphere or a capsule in the space of a bone (the GameObject when bone is empty), sized with
    // the bone's scale like a Unity collider. A capsule's length is between its caps' centres.
    struct JASPERENGINE_API SpringBoneCollider{
        SpringColliderShape shape = SpringColliderShape::SPHERE;
        std::string bone;
        Vector3 offset = Vector3(0.0f, 0.0f, 0.0f);
        float radius = 0.05f;
        float length = 0.2f;
        CapsuleDirection direction = CapsuleDirection::Y_AXIS;

        bool operator==(const SpringBoneCollider& o) const{
            return shape == o.shape && bone == o.bone && offset == o.offset && radius == o.radius && length == o.length && direction == o.direction;
        }
        bool operator!=(const SpringBoneCollider& o) const{ return !(*this == o); }
    };

    // Secondary motion for hair, tails and accessories (docs/specs/skeleton-sharing-spring-bones-
    // variations.md Part B): every chain swings after whatever else moved its bones this frame,
    // in one late pass (SpringBonesSystem), with fixed sub-steps.
    struct JASPERENGINE_API SpringBonesComponent{
        bool enabled = true;
        std::vector<SpringBoneChain> chains;
        std::vector<SpringBoneCollider> colliders;
        float teleportDistance = 1.0f;      // metres the chain root may move in a frame before a reset

        // runtime (not serialised): the bound chains and their state, a reset and an impulse asked
        // for by a script or a tool
        std::shared_ptr<anim::SpringBonesRuntime> runtime;
        bool resetRequested = false;
        Vector3 pendingImpulse = Vector3(0.0f, 0.0f, 0.0f);
    };

}

#endif //SPRINGBONES_COMPONENT_H
