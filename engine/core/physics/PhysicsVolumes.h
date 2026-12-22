// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/physics-gameplay-volumes.md R5-R18, D2)
// - The runtime of the Launch Pads and the Area and Surface Effectors of one scene, owned by its
//   PhysicsSystem. Before each fixed step of a world it reads the contact tracker's pairs of every
//   enabled pad and effector (their bodies carry the PhysicsCallbacks VOLUME bit, so the backend
//   records them without a script) and acts on the dynamic bodies touching them; then the
//   Character Controllers in reach (an overlap of their capsule).
// - Characters: it writes their runtime externalVelocity, isLaunched and effected; the character
//   systems move them by it after the world step (stepExternalVelocity, the rule of R17).
// - onLaunched events go out after the step (dispatchEvents), never inside it.
// - Nothing to do without pads and effectors: one component-array size test per world per step.
// - Main thread, between steps.

#ifndef PHYSICS_VOLUMES_H
#define PHYSICS_VOLUMES_H

#include "Export.h"
#include "ecs/Entity.h"
#include "math/Quaternion.h"
#include "math/Vector3.h"
#include "physics/ContactTracker.h"
#include "physics/LaunchSolver.h"

#include <cstdint>
#include <map>
#include <unordered_map>
#include <vector>

namespace jasperengine{

    class Scene;
    class PhysicsSystem;
    struct LaunchPadComponent;
    struct LaunchPad2DComponent;

    // Where a pad or effector stands, for the editor's notes and gizmos (they need no Transform)
    struct VolumePose{
        Vector3 position;
        Quaternion rotation;
        Vector3 scale;
        bool visible = true;
    };

    // How a body is integrated: what LaunchSolver needs to land it exactly
    struct LaunchBodyIntegration{
        float drag = 0.0f;
        float timeStep = 0.0f;
        int subSteps = 1;
        LaunchDamping damping = LaunchDamping::JOLT;

        void apply(LaunchSolveOptions& options) const{
            options.drag = drag;
            options.timeStep = timeStep;
            options.subSteps = subSteps;
            options.damping = damping;
        }
        void apply(TrajectoryOptions& options) const{
            options.drag = drag;
            options.timeStep = timeStep;
            options.subSteps = subSteps;
            options.damping = damping;
        }
    };

    class JASPERENGINE_API PhysicsVolumes{
    public:
        PhysicsVolumes(Scene* scene, PhysicsSystem* physics);

        // The listener bits (PhysicsCallbacks::VOLUME_3D / VOLUME_2D) a body needs for the
        // enabled pads and effectors on its GameObject or on the children attached to it
        uint16_t listenerBits3D(Entity bodyEntity) const;
        uint16_t listenerBits2D(Entity bodyEntity) const;

        // Before the world steps: pads launch, effectors push (bodies and opted-in controllers)
        void preStep3D(float dt);
        void preStep2D(float dt);
        // After the step's contact callbacks: the onLaunched events of the step
        void dispatchEvents();

        // processContacts3D: the a -> b normal of a pair touching a pad or effector this step
        void recordNormal3D(const ColliderPairKey& key, const Vector3& normalAB);

        // The effectors that acted on a body or controller in the last step
        std::vector<Entity> effectorsOn(Entity entity) const;
        // every world forgets its bodies (restartWorlds)
        void clear();

        // A body's gravity (the world's times its gravity factor or scale; 2D in points / s^2)
        // and its integration (linear damping, the fixed step, Jolt's collision steps or Box2D's
        // sub-steps). NULL_ENTITY: a default Rigidbody's, what the pad's own solve, the Inspector,
        // its Fix and query_physics promise
        static LaunchBodyIntegration bodyIntegration3D(Scene* scene, Entity body, Vector3& gravity);
        static LaunchBodyIntegration bodyIntegration2D(Scene* scene, Entity body, Vector3& gravity);
        // A pad's target point in world space (2D: points, z 0); false when it cannot be placed
        static bool targetPoint3D(Scene* scene, Entity pad, const LaunchPadComponent& component, Vector3& point);
        static bool targetPoint2D(Scene* scene, Entity pad, const LaunchPad2DComponent& component, Vector3& point);
        static LaunchSolveOptions padOptions(LaunchMode mode, float flightTime, float speed);
        // An entity's world pose; false without a Transform
        static bool worldPose(Scene* scene, Entity entity, VolumePose& pose);
        // A pad's throw from where it stands (2D: its Launch Pad 2D, in points), as the step solves
        // it for a body with no damping; false without the pad, its Transform or valid options
        static bool padThrow(Scene* scene, Entity pad, bool is2D, LaunchSolution& solution, Vector3& from, Vector3& target);

        // R17: a controller's externalVelocity over one step before it moves by it. gravity is the
        // world's; grounded is its state after the last move.
        static void stepExternalVelocity(Vector3& velocity, const Vector3& gravity, bool launched, bool effected, bool grounded, float dt);
        // After the move: the parts going into what stopped it are dropped (flags: CharacterCollision)
        static void collideExternalVelocity(Vector3& velocity, bool& launched, const Vector3& achieved, int flags, const Vector3& up);

        // a deterministic value in [-1, 1] for a step, a body and an effector (forceVariation)
        static float variation(uint32_t step, Entity body, Entity effector);

    private:
        struct LaunchEvent{
            Entity pad = NULL_ENTITY;
            Entity launched = NULL_ENTITY;
            Vector3 velocity;
            bool is2D = false;
        };

        Scene* scene;
        PhysicsSystem* physics;
        double clock3D = 0.0;
        double clock2D = 0.0;
        uint32_t steps3D = 0;
        uint32_t steps2D = 0;
        std::vector<LaunchEvent> pendingEvents;
        // the effectors acting on each body or controller in the last step, per world
        std::unordered_map<Entity, std::vector<Entity>> acting3D;
        std::unordered_map<Entity, std::vector<Entity>> acting2D;
        // a -> b normals of the pairs touching pads and effectors, from the last step's contacts
        std::map<ColliderPairKey, Vector3> normals3D;
        std::vector<Entity> scratch;

        void checkListenerBits3D();
        void checkListenerBits2D();
        void launchPads3D();
        void effectors3D(float dt);
        void characters3D(float dt);
        void launchPads2D();
        void effectors2D(float dt);
        void characters2D(float dt);
        bool findNormal3D(const ColliderPairKey& key, Vector3& normalAB) const;
    };

}

#endif //PHYSICS_VOLUMES_H
