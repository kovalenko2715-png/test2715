// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef EFFECTOR_COMPONENTS_H
#define EFFECTOR_COMPONENTS_H

// Unity's Area Effector and Surface Effector, 3D and 2D (docs/specs/physics-gameplay-volumes.md
// R11-R18): they act on the dynamic bodies touching their GameObject's own Rigidbody (2D)
// colliders, found through the contact tracker, before each fixed step, and on the Character
// Controllers that opt in with Affected By Effectors. Separate from the particle Force Field.

#include "Export.h"
#include "ecs/Entity.h"
#include "math/Vector3.h"

#include <cstdint>
#include <vector>

namespace jasperengine{

    // Where an Area Effector's force acts (Unity's Force Target; stored as an int: append only)
    enum class EffectorForceTarget{
        RIGIDBODY,  // the body's centre of mass: no turn
        COLLIDER    // the centre of the collider touching the effector: an off-centre one turns it
    };

    // What an effector acted on in the last step (PhysicsVolumes), not saved
    struct EffectorRuntime{
        std::vector<Entity> bodies;
    };

    struct JASPERENGINE_API AreaEffectorComponent{
        // component checkbox: its system skips a disabled component
        bool enabled = true;
        // only GameObjects on colliderMask's layers
        bool useColliderMask = false;
        uint32_t colliderMask = 0xFFFFFFFFu;
        // forceDirection in world axes, else in the effector's
        bool useGlobalDirection = false;
        Vector3 forceDirection = Vector3(0.0f, 1.0f, 0.0f);
        float forceMagnitude = 10.0f;   // N
        float forceVariation = 0.0f;    // N, +- at random each step
        float drag = 0.0f;              // 1/s on the linear velocity
        float angularDrag = 0.0f;       // 1/s on the angular velocity
        EffectorForceTarget forceTarget = EffectorForceTarget::RIGIDBODY;

        EffectorRuntime runtime;
    };

    struct JASPERENGINE_API AreaEffector2DComponent{
        bool enabled = true;
        bool useColliderMask = false;
        uint32_t colliderMask = 0xFFFFFFFFu;
        // forceAngle from world +X, else from the effector's
        bool useGlobalAngle = false;
        float forceAngle = 90.0f;       // degrees
        float forceMagnitude = 10.0f;   // N
        float forceVariation = 0.0f;
        float drag = 0.0f;
        float angularDrag = 0.0f;
        EffectorForceTarget forceTarget = EffectorForceTarget::RIGIDBODY;

        EffectorRuntime runtime;
    };

    struct JASPERENGINE_API SurfaceEffectorComponent{
        bool enabled = true;
        bool useColliderMask = false;
        uint32_t colliderMask = 0xFFFFFFFFu;
        float speed = 1.0f;             // m/s along direction
        float speedVariation = 0.0f;    // +- at random each step
        float forceScale = 0.1f;        // 0..1: the share of the speed difference made up each step
        // the belt's direction in the effector's local axes, laid on the contact plane
        Vector3 direction = Vector3(1.0f, 0.0f, 0.0f);

        EffectorRuntime runtime;
    };

    struct JASPERENGINE_API SurfaceEffector2DComponent{
        bool enabled = true;
        bool useColliderMask = false;
        uint32_t colliderMask = 0xFFFFFFFFu;
        // points/s along the surface: positive moves right along a floor (the contact normal
        // turned clockwise)
        float speed = 64.0f;
        float speedVariation = 0.0f;
        float forceScale = 0.1f;

        EffectorRuntime runtime;
    };

}

#endif //EFFECTOR_COMPONENTS_H
