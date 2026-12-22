// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef LAUNCH_PAD_COMPONENT_H
#define LAUNCH_PAD_COMPONENT_H

#include "Engine.h"
#include "ecs/Entity.h"
#include "math/Vector2.h"
#include "math/Vector3.h"
#include "physics/LaunchSolver.h"

#include <cstdint>
#include <unordered_map>

namespace jasperengine{

    // A Launch Pad's state between steps (PhysicsVolumes), not saved
    struct LaunchPadRuntime{
        // the time (the scene's physics clock, s) each body or controller was last launched
        std::unordered_map<Entity, double> launchedAt;
        // the last solve: what the Inspector and get_runtime_entity show
        bool solved = false;
        bool reachable = true;
        Vector3 targetPoint;
        Vector3 velocity;
        float flightTime = 0.0f;
        float minSpeed = 0.0f;
        Entity lastLaunched = NULL_ENTITY;
        uint32_t launches = 0;
        // the out-of-reach warning was logged
        bool warned = false;
    };

    // Throws the dynamic bodies and Character Controllers that touch its GameObject's colliders
    // at a target (docs/specs/physics-gameplay-volumes.md R5-R10): each lands on the target point,
    // after Flight Time (always reaches) or at Speed on a low or high arc.
    struct JASPERENGINE_API LaunchPadComponent{
        // component checkbox: its system skips a disabled component
        bool enabled = true;

        // with a target: its world position plus targetOffset (world axes); without: targetOffset
        // in the pad's local space
        Entity target = NULL_ENTITY;
        Vector3 targetOffset = Vector3(0.0f, 0.0f, 10.0f);
        LaunchMode mode = LaunchMode::FIXED_FLIGHT_TIME;
        float flightTime = 1.5f;        // s
        float speed = 15.0f;            // m/s
        float refireDelay = 0.5f;       // s before the same body is launched again
        uint32_t layers = 0xFFFFFFFFu;  // the GameObject layers it launches

        // (launched GameObject, its new velocity) after each launch
        FunctionSubscribe<void(Entity, Vector3)> onLaunched;

        LaunchPadRuntime runtime;

        template<typename F> void forEachEvent(F&& f) { f(onLaunched); }
    };

    // The 2D Launch Pad: the same in the 2D world, positions in points
    struct JASPERENGINE_API LaunchPad2DComponent{
        bool enabled = true;

        Entity target = NULL_ENTITY;
        Vector2 targetOffset = Vector2(256.0f, 0.0f);
        LaunchMode mode = LaunchMode::FIXED_FLIGHT_TIME;
        float flightTime = 1.5f;        // s
        float speed = 960.0f;           // points/s
        float refireDelay = 0.5f;
        uint32_t layers = 0xFFFFFFFFu;

        FunctionSubscribe<void(Entity, Vector2)> onLaunched;

        LaunchPadRuntime runtime;

        template<typename F> void forEachEvent(F&& f) { f(onLaunched); }
    };

}

#endif //LAUNCH_PAD_COMPONENT_H
