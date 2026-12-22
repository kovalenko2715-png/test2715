// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "PhysicsVolumes.h"

#include "Engine.h"
#include "Log.h"
#include "Scene.h"
#include "component/CharacterCollision.h"
#include "component/CharacterController2DComponent.h"
#include "component/CharacterControllerComponent.h"
#include "component/EffectorComponents.h"
#include "component/LaunchPadComponent.h"
#include "component/Rigidbody2DComponent.h"
#include "component/RigidbodyComponent.h"
#include "component/Transform.h"
#include "physics/AttachedColliders.h"
#include "subsystem/PhysicsSystem.h"

#ifdef JASPERENGINE_PHYSICS_3D
#include "subsystem/CharacterControllerSystem.h"
#include "Jolt/Physics/Body/BodyLock.h"
#endif
#ifdef JASPERENGINE_PHYSICS_2D
#include "subsystem/CharacterController2DSystem.h"
#endif

#include <algorithm>
#include <cmath>

using namespace jasperengine;

namespace {

#ifdef JASPERENGINE_PHYSICS_2D
    // the 2D effectors' angles only (a 3D-only player has no user of it)
    constexpr float VOLUME_DEGREES_TO_RADIANS = 0.017453292519943295f;
#endif

    // a GameObject's world pose up to date (its Transform may have been written since the last frame)
    const Transform* physicsVolumeTransform(Scene* scene, PhysicsSystem* physics, Entity entity){
        if (!scene->isEntityCreated(entity)){
            return nullptr;
        }
        if (physics){
            physics->resolveTransformWorldPose(entity);
        }
        return scene->findComponent<Transform>(entity);
    }

    template<typename Array>
    bool anyVolumeEnabled(Array& components){
        for (size_t i = 0; i < components.size(); i++){
            if (components.getComponentFromIndex(i).enabled) return true;
        }
        return false;
    }

    template<typename T>
    bool volumeActive(Scene* scene, Entity entity, const T& component){
        return component.enabled && scene->isEntityActiveInHierarchy(entity);
    }

    inline bool layerIn(uint32_t mask, int layer){
        return layer >= 0 && layer < 32 && (mask & (1u << (uint32_t)layer)) != 0;
    }

    template<typename V>
    void addActing(std::unordered_map<Entity, std::vector<Entity>>& acting, Entity body, Entity effector, V& runtime){
        std::vector<Entity>& list = acting[body];
        if (std::find(list.begin(), list.end(), effector) == list.end()){
            list.push_back(effector);
        }
        if (std::find(runtime.bodies.begin(), runtime.bodies.end(), body) == runtime.bodies.end()){
            runtime.bodies.push_back(body);
        }
    }

    // One collider pair of a pad or an effector: the other side's body and collider, and the
    // effector's own collider key
    struct VolumeTouch{
        Entity body = NULL_ENTITY;
        int collider = -1;
        int selfCollider = -1;
        bool trigger = false;
        ColliderPairKey key;
        bool selfIsA = true;
    };

#ifdef JASPERENGINE_PHYSICS_3D
    JPH::Vec3 volumeToJolt(const Vector3& v){
        return JPH::Vec3(v.x, v.y, v.z);
    }

    Vector3 volumeFromJolt(JPH::Vec3Arg v){
        return Vector3(v.GetX(), v.GetY(), v.GetZ());
    }

    // the body of a GameObject's colliders: its own, or the ancestor's it is attached to
    Entity ownerBody3D(Scene* scene, Entity entity){
        const RigidbodyComponent* body = scene->findComponent<RigidbodyComponent>(entity);
        if (!body){
            return NULL_ENTITY;
        }
        return (body->attachedTo != NULL_ENTITY && scene->isEntityCreated(body->attachedTo)) ? body->attachedTo : entity;
    }

    // the GameObject a combined collider index of a body belongs to
    Entity colliderOwner3D(Scene* scene, Entity body, int collider){
        Entity owner = body;
        int index = 0;
        if (collider >= 0 && AttachedColliders::resolve3D(scene, body, collider, owner, index)){
            return owner;
        }
        return body;
    }

    void touching3D(Scene* scene, const ContactTracker& tracker, Entity volume, std::vector<VolumeTouch>& out){
        out.clear();
        const Entity body = ownerBody3D(scene, volume);
        if (body == NULL_ENTITY){
            return;
        }
        for (const ContactTracker::Pair& pair : tracker.getPairsOf(body)){
            const bool selfIsA = pair.a.entity == body;
            const ColliderKey self = selfIsA ? pair.a : pair.b;
            const ColliderKey other = selfIsA ? pair.b : pair.a;
            if (other.entity == body || (body != volume && colliderOwner3D(scene, body, self.collider) != volume)){
                continue;
            }
            VolumeTouch touch;
            touch.body = other.entity;
            touch.collider = other.collider;
            touch.selfCollider = self.collider;
            touch.trigger = pair.trigger;
            touch.key = ColliderPairKey::make(pair.a, pair.b);
            touch.selfIsA = touch.key.a == self;
            out.push_back(touch);
        }
    }

    // a dynamic body in the world (the one effectors and pads act on)
    const RigidbodyComponent* dynamicBody3D(Scene* scene, PhysicsSystem* physics, Entity entity){
        const RigidbodyComponent* body = scene->isEntityCreated(entity) ? scene->findComponent<RigidbodyComponent>(entity) : nullptr;
        if (!body || body->body.IsInvalid() || body->simulationFrozen){
            return nullptr;
        }
        JPH::BodyInterface& bodies = physics->getBodyInterface3D();
        if (!bodies.IsAdded(body->body) || bodies.GetMotionType(body->body) != JPH::EMotionType::Dynamic){
            return nullptr;
        }
        return body;
    }

    float mass3D(PhysicsSystem* physics, const JPH::BodyID& id){
        JPH::BodyLockRead lock(physics->getBodyLockInterface3D(), id);
        if (!lock.Succeeded() || !lock.GetBody().GetMotionPropertiesUnchecked()){
            return 0.0f;
        }
        const float inverse = lock.GetBody().GetMotionPropertiesUnchecked()->GetInverseMass();
        return inverse > 0.0f ? 1.0f / inverse : 0.0f;
    }

    // the world centre of a collider (of the GameObject it belongs to)
    Vector3 colliderCenter3D(Scene* scene, PhysicsSystem* physics, Entity body, int collider, const Vector3& fallback){
        Entity owner = body;
        int index = collider;
        if (collider >= 0){
            AttachedColliders::resolve3D(scene, body, collider, owner, index);
        }
        const RigidbodyComponent* component = scene->findComponent<RigidbodyComponent>(owner);
        const Transform* transform = physicsVolumeTransform(scene, physics, owner);
        if (!component || !transform || index < 0 || (size_t)index >= component->colliders.size()){
            return fallback;
        }
        return transform->modelMatrix * component->colliders[(size_t)index].position;
    }
#endif

#ifdef JASPERENGINE_PHYSICS_2D
    bool wakeOverlapped2D(b2ShapeId shape, void* context){
        (void)context;
        b2Body_SetAwake(b2Shape_GetBody(shape), true);
        return true;
    }

    Entity ownerBody2D(Scene* scene, Entity entity){
        const Rigidbody2DComponent* body = scene->findComponent<Rigidbody2DComponent>(entity);
        if (!body){
            return NULL_ENTITY;
        }
        return (body->attachedTo != NULL_ENTITY && scene->isEntityCreated(body->attachedTo)) ? body->attachedTo : entity;
    }

    Entity colliderOwner2D(Scene* scene, Entity body, int key){
        Entity owner = body;
        int index = 0;
        if (key >= 0 && isAttachedCollider2DKey(key) && AttachedColliders::resolve2D(scene, body, key, owner, index)){
            return owner;
        }
        return body;
    }

    void touching2D(Scene* scene, const ContactTracker& tracker, Entity volume, std::vector<VolumeTouch>& out){
        out.clear();
        const Entity body = ownerBody2D(scene, volume);
        if (body == NULL_ENTITY){
            return;
        }
        for (const ContactTracker::Pair& pair : tracker.getPairsOf(body)){
            const bool selfIsA = pair.a.entity == body;
            const ColliderKey self = selfIsA ? pair.a : pair.b;
            const ColliderKey other = selfIsA ? pair.b : pair.a;
            if (other.entity == body || (body != volume && colliderOwner2D(scene, body, self.collider) != volume)){
                continue;
            }
            VolumeTouch touch;
            touch.body = other.entity;
            touch.collider = other.collider;
            touch.selfCollider = self.collider;
            touch.trigger = pair.trigger;
            touch.key = ColliderPairKey::make(pair.a, pair.b);
            touch.selfIsA = touch.key.a == self;
            out.push_back(touch);
        }
    }

    const Rigidbody2DComponent* dynamicBody2D(Scene* scene, Entity entity){
        const Rigidbody2DComponent* body = scene->isEntityCreated(entity) ? scene->findComponent<Rigidbody2DComponent>(entity) : nullptr;
        if (!body || !b2Body_IsValid(body->body) || body->simulationFrozen || !b2Body_IsEnabled(body->body) ||
                b2Body_GetType(body->body) != b2_dynamicBody){
            return nullptr;
        }
        return body;
    }

    // the contact normal (metres, out of the effector's collider) between it and a body
    bool contactNormal2D(Rigidbody2DComponent& effector, int selfKey, b2BodyId other, b2Vec2& normal){
        const Collider2D* collider = findCollider2D(effector, selfKey);
        if (!collider){
            return false;
        }
        // kept between calls: no allocation per body per step once it has grown (main thread)
        static std::vector<b2ContactData> contacts;
        for (const b2ShapeId& shape : collider->shapes){
            if (!b2Shape_IsValid(shape)){
                continue;
            }
            const int capacity = b2Shape_GetContactCapacity(shape);
            if (capacity <= 0){
                continue;
            }
            if (contacts.size() < (size_t)capacity) contacts.resize((size_t)capacity);
            const int count = b2Shape_GetContactData(shape, contacts.data(), capacity);
            for (int i = 0; i < count; i++){
                const b2ContactData& data = contacts[(size_t)i];
                if (data.manifold.pointCount <= 0){
                    continue;
                }
                const bool selfIsA = B2_ID_EQUALS(data.shapeIdA, shape);
                const b2ShapeId otherShape = selfIsA ? data.shapeIdB : data.shapeIdA;
                if (!B2_ID_EQUALS(b2Shape_GetBody(otherShape), other)){
                    continue;
                }
                // Box2D's normal points from shape A to shape B
                normal = selfIsA ? data.manifold.normal : b2Neg(data.manifold.normal);
                return true;
            }
        }
        return false;
    }
#endif

}

PhysicsVolumes::PhysicsVolumes(Scene* scene, PhysicsSystem* physics): scene(scene), physics(physics){
}

float PhysicsVolumes::variation(uint32_t step, Entity body, Entity effector){
    // splitmix64 of the three: the same each run, uncorrelated between bodies
    uint64_t x = (uint64_t)step * 0x9E3779B97F4A7C15ull ^ (uint64_t)body * 0xBF58476D1CE4E5B9ull ^ (uint64_t)effector * 0x94D049BB133111EBull;
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    x ^= x >> 31;
    return (float)((double)(x >> 11) * (1.0 / 9007199254740992.0) * 2.0 - 1.0);
}

LaunchSolveOptions PhysicsVolumes::padOptions(LaunchMode mode, float flightTime, float speed){
    LaunchSolveOptions options;
    options.mode = mode;
    options.flightTime = flightTime;
    options.speed = speed;
    return options;
}

void PhysicsVolumes::stepExternalVelocity(Vector3& velocity, const Vector3& gravity, bool launched, bool effected, bool grounded, float dt){
    if (launched){
        velocity += gravity * dt;
        return;
    }
    const float g = gravity.length();
    const Vector3 down = g > 0.0f ? gravity * (1.0f / g) : Vector3(0.0f, -1.0f, 0.0f);
    const float along = velocity.dotProduct(down);
    if (effected){
        // the ground holds it: no push into it
        if (grounded && along > 0.0f){
            velocity -= down * along;
        }
        return;
    }
    if (grounded){
        // landed, outside every effector: the ground stops the push
        velocity = Vector3(0.0f, 0.0f, 0.0f);
        return;
    }
    if (along > 0.0f){
        // falling is the script's gravity's
        velocity -= down * along;
    }else{
        // an upward push dies away under gravity
        const float up = -along;
        const float left = std::max(0.0f, up - g * dt);
        velocity += down * (up - left);
    }
}

void PhysicsVolumes::collideExternalVelocity(Vector3& velocity, bool& launched, const Vector3& achieved, int flags, const Vector3& up){
    float vertical = velocity.dotProduct(up);
    if ((flags & CharacterCollision_Below) && vertical <= 0.0f){
        velocity -= up * vertical;
        vertical = 0.0f;
        launched = false;
    }
    if ((flags & CharacterCollision_Above) && vertical > 0.0f){
        velocity -= up * vertical;
        vertical = 0.0f;
    }
    if (flags & CharacterCollision_Sides){
        // along the wall as far as the slide went
        const Vector3 slid = achieved - up * achieved.dotProduct(up);
        velocity = slid + up * vertical;
    }
}

LaunchBodyIntegration PhysicsVolumes::bodyIntegration3D(Scene* scene, Entity body, Vector3& gravity){
    LaunchBodyIntegration integration;
    integration.timeStep = Engine::getUpdateTime() > 0.0f ? Engine::getUpdateTime() : 1.0f / 60.0f;
    integration.damping = LaunchDamping::JOLT;
    std::shared_ptr<PhysicsSystem> physics = scene ? scene->getSystem<PhysicsSystem>() : nullptr;
    gravity = physics ? physics->getGravity3D() : Vector3(0.0f, -9.81f, 0.0f);
    if (physics){
        // Jolt integrates gravity and damping once per collision step
        integration.subSteps = std::max(1, physics->getWorldSettings3D().collisionSteps);
    }
    static const RigidbodyComponent defaults;
    const RigidbodyComponent* found = (scene && body != NULL_ENTITY) ? scene->findComponent<RigidbodyComponent>(body) : nullptr;
    const RigidbodyComponent& component = found ? *found : defaults;
    gravity = gravity * component.gravityFactor;
    integration.drag = std::max(0.0f, component.linearDamping);
    return integration;
}

LaunchBodyIntegration PhysicsVolumes::bodyIntegration2D(Scene* scene, Entity body, Vector3& gravity){
    LaunchBodyIntegration integration;
    integration.timeStep = Engine::getUpdateTime() > 0.0f ? Engine::getUpdateTime() : 1.0f / 60.0f;
    integration.damping = LaunchDamping::BOX2D;
    std::shared_ptr<PhysicsSystem> physics = scene ? scene->getSystem<PhysicsSystem>() : nullptr;
    float pointsPerMeter = 64.0f;
    Vector2 gravity2D(0.0f, -9.81f);
    if (physics){
        gravity2D = physics->getGravity2D();
#ifdef JASPERENGINE_PHYSICS_2D
        pointsPerMeter = physics->getPointsToMeterScale2D();
        integration.subSteps = std::max(1, physics->getSubSteps2D());
#endif
    }
    static const Rigidbody2DComponent defaults;
    const Rigidbody2DComponent* found = (scene && body != NULL_ENTITY) ? scene->findComponent<Rigidbody2DComponent>(body) : nullptr;
    const Rigidbody2DComponent& component = found ? *found : defaults;
    const float scale = component.gravityScale;
    integration.drag = std::max(0.0f, component.linearDamping);
    gravity = Vector3(gravity2D.x * pointsPerMeter * scale, gravity2D.y * pointsPerMeter * scale, 0.0f);
    return integration;
}

bool PhysicsVolumes::worldPose(Scene* scene, Entity entity, VolumePose& pose){
    std::shared_ptr<PhysicsSystem> physics = scene->getSystem<PhysicsSystem>();
    const Transform* transform = physicsVolumeTransform(scene, physics.get(), entity);
    if (!transform){
        return false;
    }
    pose.position = transform->worldPosition;
    pose.rotation = transform->worldRotation;
    pose.scale = transform->worldScale;
    pose.visible = transform->visible;
    return true;
}

bool PhysicsVolumes::padThrow(Scene* scene, Entity pad, bool is2D, LaunchSolution& solution, Vector3& from, Vector3& target){
    VolumePose pose;
    if (!worldPose(scene, pad, pose)){
        return false;
    }
    Vector3 gravity;
    LaunchSolveOptions options;
    if (!is2D){
        const LaunchPadComponent* component = scene->findComponent<LaunchPadComponent>(pad);
        if (!component || !targetPoint3D(scene, pad, *component, target)){
            return false;
        }
        options = padOptions(component->mode, component->flightTime, component->speed);
        bodyIntegration3D(scene, NULL_ENTITY, gravity).apply(options);
        from = pose.position;
    }else{
        const LaunchPad2DComponent* component = scene->findComponent<LaunchPad2DComponent>(pad);
        if (!component || !targetPoint2D(scene, pad, *component, target)){
            return false;
        }
        options = padOptions(component->mode, component->flightTime, component->speed);
        bodyIntegration2D(scene, NULL_ENTITY, gravity).apply(options);
        from = Vector3(pose.position.x, pose.position.y, 0.0f);
    }
    if (LaunchSolver::invalidOptions(options)){
        return false;
    }
    solution = LaunchSolver::solve(from, target, gravity, options);
    return true;
}

bool PhysicsVolumes::targetPoint3D(Scene* scene, Entity pad, const LaunchPadComponent& component, Vector3& point){
    std::shared_ptr<PhysicsSystem> physics = scene->getSystem<PhysicsSystem>();
    if (component.target != NULL_ENTITY && component.target != pad && scene->isEntityCreated(component.target)){
        if (const Transform* target = physicsVolumeTransform(scene, physics.get(), component.target)){
            point = target->worldPosition + component.targetOffset;
            return true;
        }
    }
    const Transform* transform = physicsVolumeTransform(scene, physics.get(), pad);
    if (!transform){
        return false;
    }
    point = transform->modelMatrix * component.targetOffset;
    return true;
}

bool PhysicsVolumes::targetPoint2D(Scene* scene, Entity pad, const LaunchPad2DComponent& component, Vector3& point){
    std::shared_ptr<PhysicsSystem> physics = scene->getSystem<PhysicsSystem>();
    if (component.target != NULL_ENTITY && component.target != pad && scene->isEntityCreated(component.target)){
        if (const Transform* target = physicsVolumeTransform(scene, physics.get(), component.target)){
            point = Vector3(target->worldPosition.x + component.targetOffset.x, target->worldPosition.y + component.targetOffset.y, 0.0f);
            return true;
        }
    }
    const Transform* transform = physicsVolumeTransform(scene, physics.get(), pad);
    if (!transform){
        return false;
    }
    const Vector3 world = transform->modelMatrix * Vector3(component.targetOffset.x, component.targetOffset.y, 0.0f);
    point = Vector3(world.x, world.y, 0.0f);
    return true;
}

uint16_t PhysicsVolumes::listenerBits3D(Entity bodyEntity) const{
    auto wants = [this](Entity entity){
        if (!scene->isEntityCreated(entity) || !scene->isEntityActiveInHierarchy(entity)){
            return false;
        }
        const LaunchPadComponent* pad = scene->findComponent<LaunchPadComponent>(entity);
        const AreaEffectorComponent* area = scene->findComponent<AreaEffectorComponent>(entity);
        const SurfaceEffectorComponent* surface = scene->findComponent<SurfaceEffectorComponent>(entity);
        return (pad && pad->enabled) || (area && area->enabled) || (surface && surface->enabled);
    };
    if (wants(bodyEntity)){
        return PhysicsCallbacks::VOLUME_3D;
    }
    const RigidbodyComponent* body = scene->findComponent<RigidbodyComponent>(bodyEntity);
    if (body){
        for (const AttachedCollider3D& attached : body->attachedColliders){
            if (wants(attached.child)){
                return PhysicsCallbacks::VOLUME_3D;
            }
        }
    }
    return 0;
}

uint16_t PhysicsVolumes::listenerBits2D(Entity bodyEntity) const{
    auto wants = [this](Entity entity){
        if (!scene->isEntityCreated(entity) || !scene->isEntityActiveInHierarchy(entity)){
            return false;
        }
        const LaunchPad2DComponent* pad = scene->findComponent<LaunchPad2DComponent>(entity);
        const AreaEffector2DComponent* area = scene->findComponent<AreaEffector2DComponent>(entity);
        const SurfaceEffector2DComponent* surface = scene->findComponent<SurfaceEffector2DComponent>(entity);
        return (pad && pad->enabled) || (area && area->enabled) || (surface && surface->enabled);
    };
    if (wants(bodyEntity)){
        return PhysicsCallbacks::VOLUME_2D;
    }
    const Rigidbody2DComponent* body = scene->findComponent<Rigidbody2DComponent>(bodyEntity);
    if (body){
        for (const AttachedCollider2D& attached : body->attachedColliders){
            if (wants(attached.child)){
                return PhysicsCallbacks::VOLUME_2D;
            }
        }
    }
    return 0;
}

void PhysicsVolumes::recordNormal3D(const ColliderPairKey& key, const Vector3& normalAB){
    normals3D[key] = normalAB;
}

bool PhysicsVolumes::findNormal3D(const ColliderPairKey& key, Vector3& normalAB) const{
    const auto found = normals3D.find(key);
    if (found == normals3D.end()){
        return false;
    }
    normalAB = found->second;
    return true;
}

std::vector<Entity> PhysicsVolumes::effectorsOn(Entity entity) const{
    std::vector<Entity> result;
    for (const auto* acting : {&acting3D, &acting2D}){
        const auto found = acting->find(entity);
        if (found != acting->end()){
            result.insert(result.end(), found->second.begin(), found->second.end());
        }
    }
    return result;
}

void PhysicsVolumes::clear(){
    acting3D.clear();
    acting2D.clear();
    normals3D.clear();
    pendingEvents.clear();
    clock3D = clock2D = 0.0;
    steps3D = steps2D = 0;
    auto pads = scene->getComponentArray<LaunchPadComponent>();
    for (size_t i = 0; i < pads->size(); i++) pads->getComponentFromIndex(i).runtime = LaunchPadRuntime();
    auto pads2D = scene->getComponentArray<LaunchPad2DComponent>();
    for (size_t i = 0; i < pads2D->size(); i++) pads2D->getComponentFromIndex(i).runtime = LaunchPadRuntime();
    auto controllers = scene->getComponentArray<CharacterControllerComponent>();
    for (size_t i = 0; i < controllers->size(); i++){
        CharacterControllerComponent& controller = controllers->getComponentFromIndex(i);
        controller.externalVelocity = Vector3(0.0f, 0.0f, 0.0f);
        controller.isLaunched = controller.effected = false;
    }
    auto controllers2D = scene->getComponentArray<CharacterController2DComponent>();
    for (size_t i = 0; i < controllers2D->size(); i++){
        CharacterController2DComponent& controller = controllers2D->getComponentFromIndex(i);
        controller.externalVelocity = Vector2(0.0f, 0.0f);
        controller.isLaunched = controller.effected = false;
    }
}

void PhysicsVolumes::dispatchEvents(){
    if (pendingEvents.empty()){
        return;
    }
    // copies: a handler may launch, add or remove pads
    const std::vector<LaunchEvent> events = std::move(pendingEvents);
    pendingEvents.clear();
    for (const LaunchEvent& event : events){
        if (!scene->isEntityCreated(event.pad)){
            continue;
        }
        if (event.is2D){
            if (LaunchPad2DComponent* pad = scene->findComponent<LaunchPad2DComponent>(event.pad)){
                if (pad->onLaunched.hasSubscribers()){
                    pad->onLaunched.call(event.launched, Vector2(event.velocity.x, event.velocity.y));
                }
            }
        }else if (LaunchPadComponent* pad = scene->findComponent<LaunchPadComponent>(event.pad)){
            if (pad->onLaunched.hasSubscribers()){
                pad->onLaunched.call(event.launched, event.velocity);
            }
        }
    }
}

// ============================================================================================ 3D

void PhysicsVolumes::preStep3D(float dt){
#ifdef JASPERENGINE_PHYSICS_3D
    auto pads = scene->getComponentArray<LaunchPadComponent>();
    auto areas = scene->getComponentArray<AreaEffectorComponent>();
    auto surfaces = scene->getComponentArray<SurfaceEffectorComponent>();
    acting3D.clear();
    if (pads->size() == 0 && areas->size() == 0 && surfaces->size() == 0){
        normals3D.clear();
        return;
    }
    clock3D += dt;
    steps3D++;
    checkListenerBits3D();
    launchPads3D();
    effectors3D(dt);
    characters3D(dt);
    // the next step's contacts bring their own
    normals3D.clear();
#else
    (void)dt;
#endif
}

void PhysicsVolumes::checkListenerBits3D(){
#ifdef JASPERENGINE_PHYSICS_3D
    auto check = [this](Entity entity){
        const Entity owner = ownerBody3D(scene, entity);
        const RigidbodyComponent* body = owner != NULL_ENTITY ? scene->findComponent<RigidbodyComponent>(owner) : nullptr;
        if (!body){
            return;
        }
        const uint16_t wanted = listenerBits3D(owner);
        if ((body->listenerMask ^ wanted) & PhysicsCallbacks::VOLUME_3D){
            physics->markListenerMasksDirty();
            // switched on: what sleeps in it wakes, so the backend reports its pair (a sleeping body
            // makes no contact)
            JPH::BodyInterface& bodies = physics->getBodyInterface3D();
            if ((wanted & PhysicsCallbacks::VOLUME_3D) && !body->body.IsInvalid() && bodies.IsAdded(body->body)){
                bodies.ActivateBodiesInAABox(bodies.GetTransformedShape(body->body).GetWorldSpaceBounds(), {}, {});
            }
        }
    };
    auto pads = scene->getComponentArray<LaunchPadComponent>();
    for (size_t i = 0; i < pads->size(); i++) check(pads->getEntity(i));
    auto areas = scene->getComponentArray<AreaEffectorComponent>();
    for (size_t i = 0; i < areas->size(); i++) check(areas->getEntity(i));
    auto surfaces = scene->getComponentArray<SurfaceEffectorComponent>();
    for (size_t i = 0; i < surfaces->size(); i++) check(surfaces->getEntity(i));
#endif
}

void PhysicsVolumes::launchPads3D(){
#ifdef JASPERENGINE_PHYSICS_3D
    auto pads = scene->getComponentArray<LaunchPadComponent>();
    JPH::BodyInterface& bodies = physics->getBodyInterface3D();
    std::vector<VolumeTouch> touches;
    for (size_t i = 0; i < pads->size(); i++){
        LaunchPadComponent& pad = pads->getComponentFromIndex(i);
        const Entity entity = pads->getEntity(i);
        if (!volumeActive(scene, entity, pad)){
            continue;
        }
        Vector3 target;
        if (!targetPoint3D(scene, entity, pad, target)){
            continue;
        }
        // the pad's own solve, from where it stands: what the Inspector and the readout show
        const Transform* transform = scene->findComponent<Transform>(entity);
        {
            Vector3 gravity;
            LaunchSolveOptions options = padOptions(pad.mode, pad.flightTime, pad.speed);
            bodyIntegration3D(scene, NULL_ENTITY, gravity).apply(options);
            const LaunchSolution solution = LaunchSolver::solve(transform ? transform->worldPosition : target, target, gravity, options);
            pad.runtime.solved = true;
            pad.runtime.targetPoint = target;
            pad.runtime.velocity = solution.velocity;
            pad.runtime.flightTime = solution.flightTime;
            // once it threw something, reach is what the last body got (its own damping)
            if (pad.runtime.launches == 0){
                pad.runtime.reachable = solution.reachable;
                pad.runtime.minSpeed = solution.minSpeed;
            }
        }

        touching3D(scene, physics->getContactTracker3D(), entity, touches);
        scratch.clear();
        for (const VolumeTouch& touch : touches){
            if (std::find(scratch.begin(), scratch.end(), touch.body) != scratch.end()){
                continue;
            }
            scratch.push_back(touch.body);
            if (!layerIn(pad.layers, scene->getEntityLayer(colliderOwner3D(scene, touch.body, touch.collider)))){
                continue;
            }
            const RigidbodyComponent* body = dynamicBody3D(scene, physics, touch.body);
            if (!body){
                continue;
            }
            const auto last = pad.runtime.launchedAt.find(touch.body);
            if (last != pad.runtime.launchedAt.end() && clock3D - last->second < (double)pad.refireDelay){
                continue;
            }
            Vector3 gravity;
            LaunchSolveOptions options = padOptions(pad.mode, pad.flightTime, pad.speed);
            bodyIntegration3D(scene, touch.body, gravity).apply(options);
            const Vector3 from = volumeFromJolt(JPH::Vec3(bodies.GetCenterOfMassPosition(body->body)));
            const LaunchSolution solution = LaunchSolver::solve(from, target, gravity, options);
            bodies.SetLinearVelocity(body->body, volumeToJolt(solution.velocity));
            bodies.ActivateBody(body->body);
            pad.runtime.launchedAt[touch.body] = clock3D;
            pad.runtime.lastLaunched = touch.body;
            pad.runtime.launches++;
            // the readout says what this body got (its own damping), not the default body's
            pad.runtime.reachable = solution.reachable;
            pad.runtime.minSpeed = solution.minSpeed;
            if (!solution.reachable && !pad.runtime.warned){
                pad.runtime.warned = true;
                Log::warn("Launch Pad '%s': the target is out of reach at speed %g, needs at least %g", scene->getEntityName(entity).c_str(),
                          (double)pad.speed, (double)solution.minSpeed);
            }
            pendingEvents.push_back({entity, touch.body, solution.velocity, false});
        }
    }
#endif
}

void PhysicsVolumes::effectors3D(float dt){
#ifdef JASPERENGINE_PHYSICS_3D
    JPH::BodyInterface& bodies = physics->getBodyInterface3D();
    std::vector<VolumeTouch> touches;

    auto areas = scene->getComponentArray<AreaEffectorComponent>();
    for (size_t i = 0; i < areas->size(); i++){
        AreaEffectorComponent& area = areas->getComponentFromIndex(i);
        const Entity entity = areas->getEntity(i);
        area.runtime.bodies.clear();
        if (!volumeActive(scene, entity, area)){
            continue;
        }
        const Transform* transform = physicsVolumeTransform(scene, physics, entity);
        Vector3 direction = area.useGlobalDirection || !transform ? area.forceDirection : transform->worldRotation * area.forceDirection;
        const float length = direction.length();
        direction = length > 0.0f ? direction * (1.0f / length) : Vector3(0.0f, 0.0f, 0.0f);

        touching3D(scene, physics->getContactTracker3D(), entity, touches);
        scratch.clear();
        for (const VolumeTouch& touch : touches){
            if (std::find(scratch.begin(), scratch.end(), touch.body) != scratch.end()){
                continue;
            }
            if (area.useColliderMask && !layerIn(area.colliderMask, scene->getEntityLayer(colliderOwner3D(scene, touch.body, touch.collider)))){
                continue;
            }
            const RigidbodyComponent* body = dynamicBody3D(scene, physics, touch.body);
            if (!body){
                continue;
            }
            scratch.push_back(touch.body);
            const float magnitude = area.forceMagnitude + area.forceVariation * variation(steps3D, touch.body, entity);
            const Vector3 force = direction * magnitude;
            if (area.forceTarget == EffectorForceTarget::COLLIDER){
                // at the mean centre of the body's colliders in the effector: one inside turns it
                const Vector3 center = volumeFromJolt(JPH::Vec3(bodies.GetCenterOfMassPosition(body->body)));
                Vector3 point(0.0f, 0.0f, 0.0f);
                int counted = 0;
                for (const VolumeTouch& other : touches){
                    if (other.body == touch.body){
                        point += colliderCenter3D(scene, physics, other.body, other.collider, center);
                        counted++;
                    }
                }
                point = point * (1.0f / (float)counted);
                bodies.AddForce(body->body, volumeToJolt(force), JPH::RVec3(point.x, point.y, point.z));
            }else{
                bodies.AddForce(body->body, volumeToJolt(force));
            }
            if (area.drag > 0.0f || area.angularDrag > 0.0f){
                const JPH::Vec3 linear = bodies.GetLinearVelocity(body->body) * (1.0f / (1.0f + std::max(0.0f, area.drag) * dt));
                const JPH::Vec3 angular = bodies.GetAngularVelocity(body->body) * (1.0f / (1.0f + std::max(0.0f, area.angularDrag) * dt));
                bodies.SetLinearAndAngularVelocity(body->body, linear, angular);
            }
            addActing(acting3D, touch.body, entity, area.runtime);
        }
    }

    auto surfaces = scene->getComponentArray<SurfaceEffectorComponent>();
    for (size_t i = 0; i < surfaces->size(); i++){
        SurfaceEffectorComponent& surface = surfaces->getComponentFromIndex(i);
        const Entity entity = surfaces->getEntity(i);
        surface.runtime.bodies.clear();
        if (!volumeActive(scene, entity, surface)){
            continue;
        }
        const Transform* transform = physicsVolumeTransform(scene, physics, entity);
        const Vector3 belt = transform ? transform->worldRotation * surface.direction : surface.direction;
        // the belt's own motion (a moving conveyor)
        Vector3 beltVelocity(0.0f, 0.0f, 0.0f);
        const Entity beltBody = ownerBody3D(scene, entity);
        if (const RigidbodyComponent* own = beltBody != NULL_ENTITY ? scene->findComponent<RigidbodyComponent>(beltBody) : nullptr){
            if (!own->body.IsInvalid() && bodies.IsAdded(own->body)){
                beltVelocity = volumeFromJolt(bodies.GetLinearVelocity(own->body));
            }
        }

        touching3D(scene, physics->getContactTracker3D(), entity, touches);
        scratch.clear();
        for (const VolumeTouch& touch : touches){
            if (touch.trigger || std::find(scratch.begin(), scratch.end(), touch.body) != scratch.end()){
                continue;
            }
            if (surface.useColliderMask && !layerIn(surface.colliderMask, scene->getEntityLayer(colliderOwner3D(scene, touch.body, touch.collider)))){
                continue;
            }
            const RigidbodyComponent* body = dynamicBody3D(scene, physics, touch.body);
            Vector3 normalAB;
            if (!body || !findNormal3D(touch.key, normalAB)){
                continue;
            }
            scratch.push_back(touch.body);
            // out of the belt, toward the body
            const Vector3 normal = touch.selfIsA ? normalAB : normalAB * -1.0f;
            Vector3 tangent = belt - normal * belt.dotProduct(normal);
            const float length = tangent.length();
            if (!(length > 1.0e-4f)){
                continue;
            }
            tangent = tangent * (1.0f / length);
            const Vector3 velocity = volumeFromJolt(bodies.GetLinearVelocity(body->body)) - beltVelocity;
            const float target = surface.speed + surface.speedVariation * variation(steps3D, touch.body, entity);
            const float change = (target - velocity.dotProduct(tangent)) * std::clamp(surface.forceScale, 0.0f, 1.0f);
            const float mass = mass3D(physics, body->body);
            if (mass > 0.0f && change != 0.0f){
                bodies.AddImpulse(body->body, volumeToJolt(tangent * (change * mass)));
                bodies.ActivateBody(body->body);
            }
            addActing(acting3D, touch.body, entity, surface.runtime);
        }
    }
#else
    (void)dt;
#endif
}

void PhysicsVolumes::characters3D(float dt){
#ifdef JASPERENGINE_PHYSICS_3D
    auto controllers = scene->getComponentArray<CharacterControllerComponent>();
    if (controllers->size() == 0 || !physics->characters3D){
        return;
    }
    // enabled ones only: a switched-off pad or effector costs the characters no overlap
    const bool anyPads = anyVolumeEnabled(*scene->getComponentArray<LaunchPadComponent>());
    const bool anyEffectors = anyVolumeEnabled(*scene->getComponentArray<AreaEffectorComponent>()) ||
                              anyVolumeEnabled(*scene->getComponentArray<SurfaceEffectorComponent>());
    std::vector<std::pair<Entity, int>> hits;
    std::vector<Entity> owners;
    for (size_t i = 0; i < controllers->size(); i++){
        CharacterControllerComponent& controller = controllers->getComponentFromIndex(i);
        const Entity entity = controllers->getEntity(i);
        controller.effected = false;
        const bool effectors = controller.affectedByEffectors && anyEffectors;
        if (!controller.enabled || !scene->isEntityActiveInHierarchy(entity) || (!effectors && !anyPads)){
            continue;
        }
        if (!physics->characters3D->overlaps(entity, std::max(0.0f, controller.skinWidth) + 0.05f, hits)){
            continue;
        }
        owners.clear();
        for (const auto& [body, collider] : hits){
            const Entity owner = colliderOwner3D(scene, body, collider);
            if (std::find(owners.begin(), owners.end(), owner) == owners.end()){
                owners.push_back(owner);
            }
        }
        const int layer = scene->getEntityLayer(entity);
        const float mass = controller.mass > 0.0f ? controller.mass : 70.0f;
        for (const Entity owner : owners){
            if (effectors){
                AreaEffectorComponent* area = scene->findComponent<AreaEffectorComponent>(owner);
                if (area && volumeActive(scene, owner, *area) && (!area->useColliderMask || layerIn(area->colliderMask, layer))){
                    const Transform* transform = physicsVolumeTransform(scene, physics, owner);
                    Vector3 direction = area->useGlobalDirection || !transform ? area->forceDirection : transform->worldRotation * area->forceDirection;
                    const float length = direction.length();
                    if (length > 0.0f){
                        const float magnitude = area->forceMagnitude + area->forceVariation * variation(steps3D, entity, owner);
                        controller.externalVelocity += direction * (magnitude / length / mass * dt);
                    }
                    controller.externalVelocity = controller.externalVelocity * (1.0f / (1.0f + std::max(0.0f, area->drag) * dt));
                    controller.effected = true;
                    addActing(acting3D, entity, owner, area->runtime);
                }
            }
            LaunchPadComponent* pad = scene->findComponent<LaunchPadComponent>(owner);
            if (pad && volumeActive(scene, owner, *pad) && layerIn(pad->layers, layer)){
                const auto last = pad->runtime.launchedAt.find(entity);
                Vector3 target;
                const Transform* transform = physicsVolumeTransform(scene, physics, entity);
                if ((last == pad->runtime.launchedAt.end() || clock3D - last->second >= (double)pad->refireDelay) && transform &&
                        targetPoint3D(scene, owner, *pad, target)){
                    // the capsule's centre: the Transform's position plus center
                    const Vector3 from = transform->worldPosition + controller.center * transform->worldScale;
                    LaunchSolveOptions options = padOptions(pad->mode, pad->flightTime, pad->speed);
                    options.timeStep = Engine::getUpdateTime() > 0.0f ? Engine::getUpdateTime() : 1.0f / 60.0f;
                    const LaunchSolution solution = LaunchSolver::solve(from, target, physics->getGravity3D(), options);
                    controller.externalVelocity = solution.velocity;
                    controller.isLaunched = true;
                    pad->runtime.launchedAt[entity] = clock3D;
                    pad->runtime.lastLaunched = entity;
                    pad->runtime.launches++;
                    if (!solution.reachable && !pad->runtime.warned){
                        pad->runtime.warned = true;
                        Log::warn("Launch Pad '%s': the target is out of reach at speed %g, needs at least %g", scene->getEntityName(owner).c_str(),
                                  (double)pad->speed, (double)solution.minSpeed);
                    }
                    pendingEvents.push_back({owner, entity, solution.velocity, false});
                }
            }
        }
        // a belt under it
        // (on the ground body, or on a GameObject whose collider is attached to it and touches the capsule)
        Entity beltEntity = controller.groundEntity;
        if (effectors && beltEntity != NULL_ENTITY && !scene->findComponent<SurfaceEffectorComponent>(beltEntity)){
            for (const Entity owner : owners){
                if (scene->findComponent<SurfaceEffectorComponent>(owner) && ownerBody3D(scene, owner) == controller.groundEntity){
                    beltEntity = owner;
                    break;
                }
            }
        }
        if (effectors && controller.isGrounded && beltEntity != NULL_ENTITY && scene->isEntityCreated(beltEntity)){
            SurfaceEffectorComponent* surface = scene->findComponent<SurfaceEffectorComponent>(beltEntity);
            if (surface && volumeActive(scene, beltEntity, *surface) && (!surface->useColliderMask || layerIn(surface->colliderMask, layer))){
                const Transform* transform = physicsVolumeTransform(scene, physics, beltEntity);
                const Vector3 belt = transform ? transform->worldRotation * surface->direction : surface->direction;
                const Vector3 normal = controller.groundNormal.length() > 0.0f ? controller.groundNormal.normalized() : Vector3(0.0f, 1.0f, 0.0f);
                Vector3 tangent = belt - normal * belt.dotProduct(normal);
                const float length = tangent.length();
                if (length > 1.0e-4f){
                    tangent = tangent * (1.0f / length);
                    const float target = surface->speed + surface->speedVariation * variation(steps3D, entity, beltEntity);
                    const float change = (target - controller.externalVelocity.dotProduct(tangent)) * std::clamp(surface->forceScale, 0.0f, 1.0f);
                    controller.externalVelocity += tangent * change;
                    controller.effected = true;
                    addActing(acting3D, entity, beltEntity, surface->runtime);
                }
            }
        }
    }
#else
    (void)dt;
#endif
}

// ============================================================================================ 2D

void PhysicsVolumes::preStep2D(float dt){
#ifdef JASPERENGINE_PHYSICS_2D
    auto pads = scene->getComponentArray<LaunchPad2DComponent>();
    auto areas = scene->getComponentArray<AreaEffector2DComponent>();
    auto surfaces = scene->getComponentArray<SurfaceEffector2DComponent>();
    acting2D.clear();
    if (pads->size() == 0 && areas->size() == 0 && surfaces->size() == 0){
        return;
    }
    clock2D += dt;
    steps2D++;
    checkListenerBits2D();
    launchPads2D();
    effectors2D(dt);
    characters2D(dt);
#else
    (void)dt;
#endif
}

void PhysicsVolumes::checkListenerBits2D(){
#ifdef JASPERENGINE_PHYSICS_2D
    auto check = [this](Entity entity){
        const Entity owner = ownerBody2D(scene, entity);
        const Rigidbody2DComponent* body = owner != NULL_ENTITY ? scene->findComponent<Rigidbody2DComponent>(owner) : nullptr;
        if (!body){
            return;
        }
        const uint16_t wanted = listenerBits2D(owner);
        if ((body->listenerMask ^ wanted) & PhysicsCallbacks::VOLUME_2D){
            physics->markListenerMasksDirty();
            // switched on: what sleeps in it wakes (as in 3D)
            if ((wanted & PhysicsCallbacks::VOLUME_2D) && b2Body_IsValid(body->body)){
                const b2AABB box = b2Body_ComputeAABB(body->body);
                b2World_OverlapAABB(physics->world2D, box, b2DefaultQueryFilter(), wakeOverlapped2D, nullptr);
            }
        }
    };
    auto pads = scene->getComponentArray<LaunchPad2DComponent>();
    for (size_t i = 0; i < pads->size(); i++) check(pads->getEntity(i));
    auto areas = scene->getComponentArray<AreaEffector2DComponent>();
    for (size_t i = 0; i < areas->size(); i++) check(areas->getEntity(i));
    auto surfaces = scene->getComponentArray<SurfaceEffector2DComponent>();
    for (size_t i = 0; i < surfaces->size(); i++) check(surfaces->getEntity(i));
#endif
}

void PhysicsVolumes::launchPads2D(){
#ifdef JASPERENGINE_PHYSICS_2D
    auto pads = scene->getComponentArray<LaunchPad2DComponent>();
    const float pointsPerMeter = physics->getPointsToMeterScale2D();
    std::vector<VolumeTouch> touches;
    for (size_t i = 0; i < pads->size(); i++){
        LaunchPad2DComponent& pad = pads->getComponentFromIndex(i);
        const Entity entity = pads->getEntity(i);
        if (!volumeActive(scene, entity, pad)){
            continue;
        }
        Vector3 target;
        if (!targetPoint2D(scene, entity, pad, target)){
            continue;
        }
        {
            Vector3 gravity;
            LaunchSolveOptions options = padOptions(pad.mode, pad.flightTime, pad.speed);
            bodyIntegration2D(scene, NULL_ENTITY, gravity).apply(options);
            const Transform* transform = scene->findComponent<Transform>(entity);
            const Vector3 from = transform ? Vector3(transform->worldPosition.x, transform->worldPosition.y, 0.0f) : target;
            const LaunchSolution solution = LaunchSolver::solve(from, target, gravity, options);
            pad.runtime.solved = true;
            pad.runtime.targetPoint = target;
            pad.runtime.velocity = solution.velocity;
            pad.runtime.flightTime = solution.flightTime;
            // once it threw something, reach is what the last body got (its own damping)
            if (pad.runtime.launches == 0){
                pad.runtime.reachable = solution.reachable;
                pad.runtime.minSpeed = solution.minSpeed;
            }
        }

        touching2D(scene, physics->getContactTracker2D(), entity, touches);
        scratch.clear();
        for (const VolumeTouch& touch : touches){
            if (std::find(scratch.begin(), scratch.end(), touch.body) != scratch.end()){
                continue;
            }
            scratch.push_back(touch.body);
            if (!layerIn(pad.layers, scene->getEntityLayer(colliderOwner2D(scene, touch.body, touch.collider)))){
                continue;
            }
            const Rigidbody2DComponent* body = dynamicBody2D(scene, touch.body);
            if (!body){
                continue;
            }
            const auto last = pad.runtime.launchedAt.find(touch.body);
            if (last != pad.runtime.launchedAt.end() && clock2D - last->second < (double)pad.refireDelay){
                continue;
            }
            Vector3 gravity;
            LaunchSolveOptions options = padOptions(pad.mode, pad.flightTime, pad.speed);
            bodyIntegration2D(scene, touch.body, gravity).apply(options);
            const b2Vec2 center = b2Body_GetWorldCenterOfMass(body->body);
            const Vector3 from(center.x * pointsPerMeter, center.y * pointsPerMeter, 0.0f);
            const LaunchSolution solution = LaunchSolver::solve(from, target, gravity, options);
            b2Body_SetLinearVelocity(body->body, {solution.velocity.x / pointsPerMeter, solution.velocity.y / pointsPerMeter});
            b2Body_SetAwake(body->body, true);
            pad.runtime.launchedAt[touch.body] = clock2D;
            pad.runtime.lastLaunched = touch.body;
            pad.runtime.launches++;
            pad.runtime.reachable = solution.reachable;
            pad.runtime.minSpeed = solution.minSpeed;
            if (!solution.reachable && !pad.runtime.warned){
                pad.runtime.warned = true;
                Log::warn("Launch Pad 2D '%s': the target is out of reach at speed %g, needs at least %g", scene->getEntityName(entity).c_str(),
                          (double)pad.speed, (double)solution.minSpeed);
            }
            pendingEvents.push_back({entity, touch.body, solution.velocity, true});
        }
    }
#endif
}

void PhysicsVolumes::effectors2D(float dt){
#ifdef JASPERENGINE_PHYSICS_2D
    const float pointsPerMeter = physics->getPointsToMeterScale2D();
    std::vector<VolumeTouch> touches;

    auto areas = scene->getComponentArray<AreaEffector2DComponent>();
    for (size_t i = 0; i < areas->size(); i++){
        AreaEffector2DComponent& area = areas->getComponentFromIndex(i);
        const Entity entity = areas->getEntity(i);
        area.runtime.bodies.clear();
        if (!volumeActive(scene, entity, area)){
            continue;
        }
        const Transform* transform = physicsVolumeTransform(scene, physics, entity);
        const float angle = area.forceAngle * VOLUME_DEGREES_TO_RADIANS;
        Vector3 direction(std::cos(angle), std::sin(angle), 0.0f);
        if (!area.useGlobalAngle && transform){
            direction = transform->worldRotation * direction;
            direction.z = 0.0f;
            const float length = direction.length();
            direction = length > 0.0f ? direction * (1.0f / length) : Vector3(0.0f, 0.0f, 0.0f);
        }

        touching2D(scene, physics->getContactTracker2D(), entity, touches);
        scratch.clear();
        for (const VolumeTouch& touch : touches){
            if (std::find(scratch.begin(), scratch.end(), touch.body) != scratch.end()){
                continue;
            }
            if (area.useColliderMask && !layerIn(area.colliderMask, scene->getEntityLayer(colliderOwner2D(scene, touch.body, touch.collider)))){
                continue;
            }
            const Rigidbody2DComponent* body = dynamicBody2D(scene, touch.body);
            if (!body){
                continue;
            }
            scratch.push_back(touch.body);
            const float magnitude = area.forceMagnitude + area.forceVariation * variation(steps2D, touch.body, entity);
            const b2Vec2 force = {direction.x * magnitude, direction.y * magnitude};
            bool applied = false;
            if (area.forceTarget == EffectorForceTarget::COLLIDER){
                // at the mean centre of the body's colliders in the effector
                b2Vec2 point = {0.0f, 0.0f};
                int counted = 0;
                for (const VolumeTouch& other : touches){
                    const Collider2D* collider = other.body == touch.body ? findCollider2D(*const_cast<Rigidbody2DComponent*>(body), other.collider) : nullptr;
                    if (collider && !collider->shapes.empty() && b2Shape_IsValid(collider->shapes.front())){
                        const b2AABB box = b2Shape_GetAABB(collider->shapes.front());
                        point.x += (box.lowerBound.x + box.upperBound.x) * 0.5f;
                        point.y += (box.lowerBound.y + box.upperBound.y) * 0.5f;
                        counted++;
                    }
                }
                if (counted > 0){
                    b2Body_ApplyForce(body->body, force, {point.x / (float)counted, point.y / (float)counted}, true);
                    applied = true;
                }
            }
            if (!applied){
                b2Body_ApplyForceToCenter(body->body, force, true);
            }
            if (area.drag > 0.0f || area.angularDrag > 0.0f){
                const b2Vec2 linear = b2Body_GetLinearVelocity(body->body);
                const float scale = 1.0f / (1.0f + std::max(0.0f, area.drag) * dt);
                b2Body_SetLinearVelocity(body->body, {linear.x * scale, linear.y * scale});
                b2Body_SetAngularVelocity(body->body, b2Body_GetAngularVelocity(body->body) / (1.0f + std::max(0.0f, area.angularDrag) * dt));
            }
            addActing(acting2D, touch.body, entity, area.runtime);
        }
    }

    auto surfaces = scene->getComponentArray<SurfaceEffector2DComponent>();
    for (size_t i = 0; i < surfaces->size(); i++){
        SurfaceEffector2DComponent& surface = surfaces->getComponentFromIndex(i);
        const Entity entity = surfaces->getEntity(i);
        surface.runtime.bodies.clear();
        if (!volumeActive(scene, entity, surface)){
            continue;
        }
        const Entity beltBody = ownerBody2D(scene, entity);
        Rigidbody2DComponent* own = beltBody != NULL_ENTITY ? scene->findComponent<Rigidbody2DComponent>(beltBody) : nullptr;
        if (!own || !b2Body_IsValid(own->body)){
            continue;
        }
        const b2Vec2 beltVelocity = b2Body_GetLinearVelocity(own->body);

        touching2D(scene, physics->getContactTracker2D(), entity, touches);
        scratch.clear();
        for (const VolumeTouch& touch : touches){
            if (touch.trigger || std::find(scratch.begin(), scratch.end(), touch.body) != scratch.end()){
                continue;
            }
            if (surface.useColliderMask && !layerIn(surface.colliderMask, scene->getEntityLayer(colliderOwner2D(scene, touch.body, touch.collider)))){
                continue;
            }
            const Rigidbody2DComponent* body = dynamicBody2D(scene, touch.body);
            b2Vec2 normal;
            if (!body || !contactNormal2D(*own, touch.selfCollider, body->body, normal)){
                continue;
            }
            scratch.push_back(touch.body);
            // the normal turned clockwise: positive speed moves right along a floor
            const b2Vec2 tangent = {normal.y, -normal.x};
            const b2Vec2 velocity = b2Sub(b2Body_GetLinearVelocity(body->body), beltVelocity);
            const float target = (surface.speed + surface.speedVariation * variation(steps2D, touch.body, entity)) / pointsPerMeter;
            const float change = (target - b2Dot(velocity, tangent)) * std::clamp(surface.forceScale, 0.0f, 1.0f);
            const float mass = b2Body_GetMass(body->body);
            if (mass > 0.0f && change != 0.0f){
                b2Body_ApplyLinearImpulseToCenter(body->body, {tangent.x * change * mass, tangent.y * change * mass}, true);
            }
            addActing(acting2D, touch.body, entity, surface.runtime);
        }
    }
#else
    (void)dt;
#endif
}

void PhysicsVolumes::characters2D(float dt){
#ifdef JASPERENGINE_PHYSICS_2D
    auto controllers = scene->getComponentArray<CharacterController2DComponent>();
    if (controllers->size() == 0 || !physics->characters2D){
        return;
    }
    const float pointsPerMeter = physics->getPointsToMeterScale2D();
    const bool anyPads = anyVolumeEnabled(*scene->getComponentArray<LaunchPad2DComponent>());
    const bool anyEffectors = anyVolumeEnabled(*scene->getComponentArray<AreaEffector2DComponent>()) ||
                              anyVolumeEnabled(*scene->getComponentArray<SurfaceEffector2DComponent>());
    std::vector<std::pair<Entity, int>> hits;
    std::vector<Entity> owners;
    for (size_t i = 0; i < controllers->size(); i++){
        CharacterController2DComponent& controller = controllers->getComponentFromIndex(i);
        const Entity entity = controllers->getEntity(i);
        controller.effected = false;
        const bool effectors = controller.affectedByEffectors && anyEffectors;
        if (!controller.enabled || !scene->isEntityActiveInHierarchy(entity) || (!effectors && !anyPads)){
            continue;
        }
        if (!physics->characters2D->overlaps(entity, std::max(0.0f, controller.skinWidth) + 2.0f, hits)){
            continue;
        }
        owners.clear();
        for (const auto& [body, collider] : hits){
            const Entity owner = colliderOwner2D(scene, body, collider);
            if (std::find(owners.begin(), owners.end(), owner) == owners.end()){
                owners.push_back(owner);
            }
        }
        const int layer = scene->getEntityLayer(entity);
        const float mass = controller.mass > 0.0f ? controller.mass : 70.0f;
        for (const Entity owner : owners){
            if (effectors){
                AreaEffector2DComponent* area = scene->findComponent<AreaEffector2DComponent>(owner);
                if (area && volumeActive(scene, owner, *area) && (!area->useColliderMask || layerIn(area->colliderMask, layer))){
                    const Transform* transform = physicsVolumeTransform(scene, physics, owner);
                    const float angle = area->forceAngle * VOLUME_DEGREES_TO_RADIANS;
                    Vector3 direction(std::cos(angle), std::sin(angle), 0.0f);
                    if (!area->useGlobalAngle && transform){
                        direction = transform->worldRotation * direction;
                    }
                    const float magnitude = area->forceMagnitude + area->forceVariation * variation(steps2D, entity, owner);
                    // N / kg is m / s^2: in points
                    const float push = magnitude / mass * pointsPerMeter * dt;
                    controller.externalVelocity = (controller.externalVelocity + Vector2(direction.x * push, direction.y * push)) *
                                                  (1.0f / (1.0f + std::max(0.0f, area->drag) * dt));
                    controller.effected = true;
                    addActing(acting2D, entity, owner, area->runtime);
                }
            }
            LaunchPad2DComponent* pad = scene->findComponent<LaunchPad2DComponent>(owner);
            if (pad && volumeActive(scene, owner, *pad) && layerIn(pad->layers, layer)){
                const auto last = pad->runtime.launchedAt.find(entity);
                Vector3 target;
                const Transform* transform = physicsVolumeTransform(scene, physics, entity);
                if ((last == pad->runtime.launchedAt.end() || clock2D - last->second >= (double)pad->refireDelay) && transform &&
                        targetPoint2D(scene, owner, *pad, target)){
                    const Vector3 from(transform->worldPosition.x + controller.center.x * transform->worldScale.x,
                                       transform->worldPosition.y + controller.center.y * transform->worldScale.y, 0.0f);
                    const Vector2 gravity2D = physics->getGravity2D() * pointsPerMeter;
                    LaunchSolveOptions options = padOptions(pad->mode, pad->flightTime, pad->speed);
                    options.timeStep = Engine::getUpdateTime() > 0.0f ? Engine::getUpdateTime() : 1.0f / 60.0f;
                    const LaunchSolution solution = LaunchSolver::solve(from, target, Vector3(gravity2D.x, gravity2D.y, 0.0f), options);
                    controller.externalVelocity = Vector2(solution.velocity.x, solution.velocity.y);
                    controller.isLaunched = true;
                    pad->runtime.launchedAt[entity] = clock2D;
                    pad->runtime.lastLaunched = entity;
                    pad->runtime.launches++;
                    if (!solution.reachable && !pad->runtime.warned){
                        pad->runtime.warned = true;
                        Log::warn("Launch Pad 2D '%s': the target is out of reach at speed %g, needs at least %g", scene->getEntityName(owner).c_str(),
                                  (double)pad->speed, (double)solution.minSpeed);
                    }
                    pendingEvents.push_back({owner, entity, solution.velocity, true});
                }
            }
        }
        Entity beltEntity = controller.groundEntity;
        if (effectors && beltEntity != NULL_ENTITY && !scene->findComponent<SurfaceEffector2DComponent>(beltEntity)){
            for (const Entity owner : owners){
                if (scene->findComponent<SurfaceEffector2DComponent>(owner) && ownerBody2D(scene, owner) == controller.groundEntity){
                    beltEntity = owner;
                    break;
                }
            }
        }
        if (effectors && controller.isGrounded && beltEntity != NULL_ENTITY && scene->isEntityCreated(beltEntity)){
            SurfaceEffector2DComponent* surface = scene->findComponent<SurfaceEffector2DComponent>(beltEntity);
            if (surface && volumeActive(scene, beltEntity, *surface) && (!surface->useColliderMask || layerIn(surface->colliderMask, layer))){
                Vector2 normal = controller.groundNormal;
                const float length = normal.length();
                normal = length > 0.0f ? normal * (1.0f / length) : Vector2(0.0f, 1.0f);
                const Vector2 tangent(normal.y, -normal.x);
                const float target = surface->speed + surface->speedVariation * variation(steps2D, entity, beltEntity);
                const float along = controller.externalVelocity.x * tangent.x + controller.externalVelocity.y * tangent.y;
                const float change = (target - along) * std::clamp(surface->forceScale, 0.0f, 1.0f);
                controller.externalVelocity = controller.externalVelocity + tangent * change;
                controller.effected = true;
                addActing(acting2D, entity, beltEntity, surface->runtime);
            }
        }
    }
#else
    (void)dt;
#endif
}
