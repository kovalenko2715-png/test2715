// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Launch Pads, Area and Surface Effectors (3D and 2D) and the controllers' effector fields in Lua
// (docs/specs/physics-gameplay-volumes.md R33): the components' fields as properties,
// GameObject:get/add/remove..., the onLaunched events, what acted in the last step.

#include "LuaBinding.h"
#include "lua.hpp"
#include "LuaBridge.h"
#include "LuaBridgeAddon.h"

#include "Scene.h"
#include "component/CharacterController2DComponent.h"
#include "component/CharacterControllerComponent.h"
#include "component/EffectorComponents.h"
#include "component/LaunchPadComponent.h"
#include "object/GameObject.h"
#include "physics/LaunchSolver.h"
#include "registry/PhysicsLayers.h"
#include "util/FunctionSubscribe.h"

#ifdef JASPERENGINE_PHYSICS_3D
#include "object/physics/CharacterController.h"
#endif
#ifdef JASPERENGINE_PHYSICS_2D
#include "object/physics/CharacterController2D.h"
#endif

#include <vector>

using namespace jasperengine;

namespace jasperengine::volumeslua {

    template<typename T>
    T* getComponent(GameObject* self){
        Scene* scene = self->getScene();
        return scene ? scene->findComponent<T>(self->getEntity()) : nullptr;
    }

    template<typename T>
    T* addComponent(GameObject* self){
        Scene* scene = self->getScene();
        if (!scene){
            return nullptr;
        }
        if (!scene->findComponent<T>(self->getEntity())){
            scene->addComponent<T>(self->getEntity(), T{});
        }
        return scene->findComponent<T>(self->getEntity());
    }

    template<typename T>
    void removeComponent(GameObject* self){
        Scene* scene = self->getScene();
        if (scene && scene->findComponent<T>(self->getEntity())){
            scene->removeComponent<T>(self->getEntity());
        }
    }

    template<typename T>
    std::vector<Entity> actingOn(const T* self){
        return self->runtime.bodies;
    }

    template<typename T>
    T* controllerComponent(const EntityHandle* self){
        Scene* scene = self->getScene();
        return scene ? scene->findComponent<T>(self->getEntity()) : nullptr;
    }

}

void LuaBinding::registerPhysicsVolumeClasses(lua_State* L){
    using namespace jasperengine::volumeslua;

    luabridge::getGlobalNamespace(L)
        .beginNamespace("LaunchMode")
        .addVariable("FIXED_FLIGHT_TIME", LaunchMode::FIXED_FLIGHT_TIME)
        .addVariable("FIXED_SPEED_LOW_ARC", LaunchMode::FIXED_SPEED_LOW_ARC)
        .addVariable("FIXED_SPEED_HIGH_ARC", LaunchMode::FIXED_SPEED_HIGH_ARC)
        .endNamespace();

    // R26: what the physics debug lines' colours tell
    luabridge::getGlobalNamespace(L)
        .beginNamespace("PhysicsDebugColor")
        .addVariable("BODY_TYPE", PhysicsDebugColor::BODY_TYPE)
        .addVariable("PHYSICS_MATERIAL", PhysicsDebugColor::PHYSICS_MATERIAL)
        .endNamespace();
    luabridge::getGlobalNamespace(L)
        .beginClass<Physics>("Physics")
        .addStaticProperty("debugDrawColor", &Physics::getDebugDrawColor, &Physics::setDebugDrawColor)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("EffectorForceTarget")
        .addVariable("RIGIDBODY", EffectorForceTarget::RIGIDBODY)
        .addVariable("COLLIDER", EffectorForceTarget::COLLIDER)
        .endNamespace();

    // onLaunched(entity, velocity)
    luabridge::getGlobalNamespace(L)
        .beginClass<FunctionSubscribe<void(Entity, Vector3)>>("FunctionSubscribe_V_EV3")
        .addFunction("__call", &FunctionSubscribe<void(Entity, Vector3)>::call)
        .addFunction("call", &FunctionSubscribe<void(Entity, Vector3)>::call)
        .addFunction("add", (bool (FunctionSubscribe<void(Entity, Vector3)>::*)(const std::string&, lua_State*))&FunctionSubscribe<void(Entity, Vector3)>::add)
        .addFunction("remove", &FunctionSubscribe<void(Entity, Vector3)>::remove)
        .addFunction("has", &FunctionSubscribe<void(Entity, Vector3)>::has)
        .endClass();
    luabridge::getGlobalNamespace(L)
        .beginClass<FunctionSubscribe<void(Entity, Vector2)>>("FunctionSubscribe_V_EV2")
        .addFunction("__call", &FunctionSubscribe<void(Entity, Vector2)>::call)
        .addFunction("call", &FunctionSubscribe<void(Entity, Vector2)>::call)
        .addFunction("add", (bool (FunctionSubscribe<void(Entity, Vector2)>::*)(const std::string&, lua_State*))&FunctionSubscribe<void(Entity, Vector2)>::add)
        .addFunction("remove", &FunctionSubscribe<void(Entity, Vector2)>::remove)
        .addFunction("has", &FunctionSubscribe<void(Entity, Vector2)>::has)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<LaunchPadComponent>("LaunchPad")
        .addProperty("enabled", &LaunchPadComponent::enabled, &LaunchPadComponent::enabled)
        .addProperty("target", &LaunchPadComponent::target, &LaunchPadComponent::target)
        .addProperty("targetOffset", &LaunchPadComponent::targetOffset, &LaunchPadComponent::targetOffset)
        .addProperty("mode", &LaunchPadComponent::mode, &LaunchPadComponent::mode)
        .addProperty("flightTime", &LaunchPadComponent::flightTime, &LaunchPadComponent::flightTime)
        .addProperty("speed", &LaunchPadComponent::speed, &LaunchPadComponent::speed)
        .addProperty("refireDelay", &LaunchPadComponent::refireDelay, &LaunchPadComponent::refireDelay)
        .addProperty("layers", &LaunchPadComponent::layers, &LaunchPadComponent::layers)
        .addProperty("onLaunched", [] (LaunchPadComponent* self, lua_State*) { return &self->onLaunched; },
                     [] (LaunchPadComponent* self, lua_State* L) { self->onLaunched = L; })
        // the last step's solve from the pad and its launches (read-only)
        .addProperty("reachable", +[](const LaunchPadComponent* self) { return self->runtime.reachable; })
        .addProperty("minSpeed", +[](const LaunchPadComponent* self) { return self->runtime.minSpeed; })
        .addProperty("targetPoint", +[](const LaunchPadComponent* self) { return self->runtime.targetPoint; })
        .addProperty("launches", +[](const LaunchPadComponent* self) { return self->runtime.launches; })
        .addProperty("lastLaunched", +[](const LaunchPadComponent* self) { return self->runtime.lastLaunched; })
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<LaunchPad2DComponent>("LaunchPad2D")
        .addProperty("enabled", &LaunchPad2DComponent::enabled, &LaunchPad2DComponent::enabled)
        .addProperty("target", &LaunchPad2DComponent::target, &LaunchPad2DComponent::target)
        .addProperty("targetOffset", &LaunchPad2DComponent::targetOffset, &LaunchPad2DComponent::targetOffset)
        .addProperty("mode", &LaunchPad2DComponent::mode, &LaunchPad2DComponent::mode)
        .addProperty("flightTime", &LaunchPad2DComponent::flightTime, &LaunchPad2DComponent::flightTime)
        .addProperty("speed", &LaunchPad2DComponent::speed, &LaunchPad2DComponent::speed)
        .addProperty("refireDelay", &LaunchPad2DComponent::refireDelay, &LaunchPad2DComponent::refireDelay)
        .addProperty("layers", &LaunchPad2DComponent::layers, &LaunchPad2DComponent::layers)
        .addProperty("onLaunched", [] (LaunchPad2DComponent* self, lua_State*) { return &self->onLaunched; },
                     [] (LaunchPad2DComponent* self, lua_State* L) { self->onLaunched = L; })
        .addProperty("reachable", +[](const LaunchPad2DComponent* self) { return self->runtime.reachable; })
        .addProperty("minSpeed", +[](const LaunchPad2DComponent* self) { return self->runtime.minSpeed; })
        .addProperty("targetPoint", +[](const LaunchPad2DComponent* self) { return Vector2(self->runtime.targetPoint.x, self->runtime.targetPoint.y); })
        .addProperty("launches", +[](const LaunchPad2DComponent* self) { return self->runtime.launches; })
        .addProperty("lastLaunched", +[](const LaunchPad2DComponent* self) { return self->runtime.lastLaunched; })
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<AreaEffectorComponent>("AreaEffector")
        .addProperty("enabled", &AreaEffectorComponent::enabled, &AreaEffectorComponent::enabled)
        .addProperty("useColliderMask", &AreaEffectorComponent::useColliderMask, &AreaEffectorComponent::useColliderMask)
        .addProperty("colliderMask", &AreaEffectorComponent::colliderMask, &AreaEffectorComponent::colliderMask)
        .addProperty("useGlobalDirection", &AreaEffectorComponent::useGlobalDirection, &AreaEffectorComponent::useGlobalDirection)
        .addProperty("forceDirection", &AreaEffectorComponent::forceDirection, &AreaEffectorComponent::forceDirection)
        .addProperty("forceMagnitude", &AreaEffectorComponent::forceMagnitude, &AreaEffectorComponent::forceMagnitude)
        .addProperty("forceVariation", &AreaEffectorComponent::forceVariation, &AreaEffectorComponent::forceVariation)
        .addProperty("drag", &AreaEffectorComponent::drag, &AreaEffectorComponent::drag)
        .addProperty("angularDrag", &AreaEffectorComponent::angularDrag, &AreaEffectorComponent::angularDrag)
        .addProperty("forceTarget", &AreaEffectorComponent::forceTarget, &AreaEffectorComponent::forceTarget)
        .addProperty("bodies", &actingOn<AreaEffectorComponent>)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<AreaEffector2DComponent>("AreaEffector2D")
        .addProperty("enabled", &AreaEffector2DComponent::enabled, &AreaEffector2DComponent::enabled)
        .addProperty("useColliderMask", &AreaEffector2DComponent::useColliderMask, &AreaEffector2DComponent::useColliderMask)
        .addProperty("colliderMask", &AreaEffector2DComponent::colliderMask, &AreaEffector2DComponent::colliderMask)
        .addProperty("useGlobalAngle", &AreaEffector2DComponent::useGlobalAngle, &AreaEffector2DComponent::useGlobalAngle)
        .addProperty("forceAngle", &AreaEffector2DComponent::forceAngle, &AreaEffector2DComponent::forceAngle)
        .addProperty("forceMagnitude", &AreaEffector2DComponent::forceMagnitude, &AreaEffector2DComponent::forceMagnitude)
        .addProperty("forceVariation", &AreaEffector2DComponent::forceVariation, &AreaEffector2DComponent::forceVariation)
        .addProperty("drag", &AreaEffector2DComponent::drag, &AreaEffector2DComponent::drag)
        .addProperty("angularDrag", &AreaEffector2DComponent::angularDrag, &AreaEffector2DComponent::angularDrag)
        .addProperty("forceTarget", &AreaEffector2DComponent::forceTarget, &AreaEffector2DComponent::forceTarget)
        .addProperty("bodies", &actingOn<AreaEffector2DComponent>)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<SurfaceEffectorComponent>("SurfaceEffector")
        .addProperty("enabled", &SurfaceEffectorComponent::enabled, &SurfaceEffectorComponent::enabled)
        .addProperty("useColliderMask", &SurfaceEffectorComponent::useColliderMask, &SurfaceEffectorComponent::useColliderMask)
        .addProperty("colliderMask", &SurfaceEffectorComponent::colliderMask, &SurfaceEffectorComponent::colliderMask)
        .addProperty("speed", &SurfaceEffectorComponent::speed, &SurfaceEffectorComponent::speed)
        .addProperty("speedVariation", &SurfaceEffectorComponent::speedVariation, &SurfaceEffectorComponent::speedVariation)
        .addProperty("forceScale", &SurfaceEffectorComponent::forceScale, &SurfaceEffectorComponent::forceScale)
        .addProperty("direction", &SurfaceEffectorComponent::direction, &SurfaceEffectorComponent::direction)
        .addProperty("bodies", &actingOn<SurfaceEffectorComponent>)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<SurfaceEffector2DComponent>("SurfaceEffector2D")
        .addProperty("enabled", &SurfaceEffector2DComponent::enabled, &SurfaceEffector2DComponent::enabled)
        .addProperty("useColliderMask", &SurfaceEffector2DComponent::useColliderMask, &SurfaceEffector2DComponent::useColliderMask)
        .addProperty("colliderMask", &SurfaceEffector2DComponent::colliderMask, &SurfaceEffector2DComponent::colliderMask)
        .addProperty("speed", &SurfaceEffector2DComponent::speed, &SurfaceEffector2DComponent::speed)
        .addProperty("speedVariation", &SurfaceEffector2DComponent::speedVariation, &SurfaceEffector2DComponent::speedVariation)
        .addProperty("forceScale", &SurfaceEffector2DComponent::forceScale, &SurfaceEffector2DComponent::forceScale)
        .addProperty("bodies", &actingOn<SurfaceEffector2DComponent>)
        .endClass();

    // nil without one; add returns the one it has
    luabridge::getGlobalNamespace(L)
        .beginClass<GameObject>("GameObject")
        .addFunction("getLaunchPad", &getComponent<LaunchPadComponent>)
        .addFunction("addLaunchPad", &addComponent<LaunchPadComponent>)
        .addFunction("removeLaunchPad", &removeComponent<LaunchPadComponent>)
        .addFunction("getLaunchPad2D", &getComponent<LaunchPad2DComponent>)
        .addFunction("addLaunchPad2D", &addComponent<LaunchPad2DComponent>)
        .addFunction("removeLaunchPad2D", &removeComponent<LaunchPad2DComponent>)
        .addFunction("getAreaEffector", &getComponent<AreaEffectorComponent>)
        .addFunction("addAreaEffector", &addComponent<AreaEffectorComponent>)
        .addFunction("removeAreaEffector", &removeComponent<AreaEffectorComponent>)
        .addFunction("getAreaEffector2D", &getComponent<AreaEffector2DComponent>)
        .addFunction("addAreaEffector2D", &addComponent<AreaEffector2DComponent>)
        .addFunction("removeAreaEffector2D", &removeComponent<AreaEffector2DComponent>)
        .addFunction("getSurfaceEffector", &getComponent<SurfaceEffectorComponent>)
        .addFunction("addSurfaceEffector", &addComponent<SurfaceEffectorComponent>)
        .addFunction("removeSurfaceEffector", &removeComponent<SurfaceEffectorComponent>)
        .addFunction("getSurfaceEffector2D", &getComponent<SurfaceEffector2DComponent>)
        .addFunction("addSurfaceEffector2D", &addComponent<SurfaceEffector2DComponent>)
        .addFunction("removeSurfaceEffector2D", &removeComponent<SurfaceEffector2DComponent>)
        .endClass();

    // R16, R17: what effectors and launch pads do to a controller
#ifdef JASPERENGINE_PHYSICS_3D
    luabridge::getGlobalNamespace(L)
        .beginClass<CharacterController>("CharacterController")
        .addProperty("affectedByEffectors",
            +[](const CharacterController* self) { const auto* c = controllerComponent<CharacterControllerComponent>(self); return c && c->affectedByEffectors; },
            +[](CharacterController* self, bool value) { if (auto* c = controllerComponent<CharacterControllerComponent>(self)) c->affectedByEffectors = value; })
        .addProperty("externalVelocity",
            +[](const CharacterController* self) { const auto* c = controllerComponent<CharacterControllerComponent>(self); return c ? c->externalVelocity : Vector3(); },
            +[](CharacterController* self, Vector3 value) { if (auto* c = controllerComponent<CharacterControllerComponent>(self)) c->externalVelocity = value; })
        .addProperty("isLaunched",
            +[](const CharacterController* self) { const auto* c = controllerComponent<CharacterControllerComponent>(self); return c && c->isLaunched; })
        .endClass();
#endif
#ifdef JASPERENGINE_PHYSICS_2D
    luabridge::getGlobalNamespace(L)
        .beginClass<CharacterController2D>("CharacterController2D")
        .addProperty("affectedByEffectors",
            +[](const CharacterController2D* self) { const auto* c = controllerComponent<CharacterController2DComponent>(self); return c && c->affectedByEffectors; },
            +[](CharacterController2D* self, bool value) { if (auto* c = controllerComponent<CharacterController2DComponent>(self)) c->affectedByEffectors = value; })
        .addProperty("mass",
            +[](const CharacterController2D* self) { const auto* c = controllerComponent<CharacterController2DComponent>(self); return c ? c->mass : 0.0f; },
            +[](CharacterController2D* self, float value) { if (auto* c = controllerComponent<CharacterController2DComponent>(self)) c->mass = value; })
        .addProperty("externalVelocity",
            +[](const CharacterController2D* self) { const auto* c = controllerComponent<CharacterController2DComponent>(self); return c ? c->externalVelocity : Vector2(); },
            +[](CharacterController2D* self, Vector2 value) { if (auto* c = controllerComponent<CharacterController2DComponent>(self)) c->externalVelocity = value; })
        .addProperty("isLaunched",
            +[](const CharacterController2D* self) { const auto* c = controllerComponent<CharacterController2DComponent>(self); return c && c->isLaunched; })
        .endClass();
#endif
}
