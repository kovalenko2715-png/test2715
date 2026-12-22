// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT
//
// The World Marker in Lua (docs/specs/indicators-camera-avoidance-stick-response.md R8, R11): the
// WorldMarker handle, object:getWorldMarker() and WorldMarker.spawn for timed pings.

#include "LuaBinding.h"

#include "lua.hpp"

#include "LuaBridge.h"
#include "LuaBridgeAddon.h"

#include "Engine.h"
#include "Scene.h"
#include "manager/ObjectManager.h"
#include "manager/PrefabAsset.h"
#include "object/Camera.h"
#include "object/GameObject.h"
#include "object/ui/WorldMarker.h"

#include <cmath>
#include <optional>
#include <string>

using namespace jasperengine;

namespace {

    // a GameObject handle (any wrapper) at `index`: its scene and entity
    bool markerHandleArg(lua_State* L, int index, Scene*& scene, Entity& entity){
        if (!luabridge::isInstance<EntityHandle>(L, index))
            return false;
        auto handle = luabridge::get<EntityHandle*>(L, index);
        if (!handle || !handle.value())
            return false;
        scene = handle.value()->getScene();
        entity = handle.value()->getEntity();
        return true;
    }

    luabridge::LuaRef gameObjectRef(lua_State* L, Scene* scene, Entity entity){
        if (!scene || entity == NULL_ENTITY || !scene->isEntityCreated(entity))
            return luabridge::LuaRef(L);
        return luabridge::LuaRef(L, GameObject(scene, entity));
    }

    // WorldMarker.spawn(template, point, {lifetime, scene, parent}): a copy of a GameObject with a
    // World Marker (or an instance of a prefab path whose root has one) aimed at a world point,
    // living `lifetime` game seconds; nil when nothing could be made
    int luaSpawn(lua_State* L){
        Vector3 point;
        if (!luabridge::isInstance<Vector3>(L, 2))
            return luaL_error(L, "WorldMarker.spawn: argument 2 is the world point (a Vector3)");
        point = luabridge::get<Vector3>(L, 2).value();
        float lifetime = -1.0f;
        Scene* worldScene = nullptr;
        Scene* parentScene = nullptr;
        Entity parent = NULL_ENTITY;
        if (lua_istable(L, 3)){
            lua_getfield(L, 3, "lifetime");
            if (lua_type(L, -1) == LUA_TNUMBER){
                lifetime = (float)lua_tonumber(L, -1);
                if (!std::isfinite(lifetime) || lifetime < 0.0f)
                    return luaL_error(L, "WorldMarker.spawn: lifetime is in game seconds, 0 (forever) or more");
            }else if (!lua_isnil(L, -1)){
                return luaL_error(L, "WorldMarker.spawn: lifetime must be a number");
            }
            lua_pop(L, 1);
            lua_getfield(L, 3, "scene");
            if (luabridge::isInstance<Scene*>(L, -1)) worldScene = luabridge::get<Scene*>(L, -1).value();
            else if (!lua_isnil(L, -1)) return luaL_error(L, "WorldMarker.spawn: scene is the world the point is in (a Scene), or nil (the main scene)");
            lua_pop(L, 1);
            lua_getfield(L, 3, "parent");
            if (!lua_isnil(L, -1) && !markerHandleArg(L, lua_gettop(L), parentScene, parent))
                return luaL_error(L, "WorldMarker.spawn: parent is the GameObject the marker goes under (a prefab's), or nil");
            lua_pop(L, 1);
        }else if (!lua_isnoneornil(L, 3)){
            return luaL_error(L, "WorldMarker.spawn: argument 3 is a table {lifetime, scene, parent} or nil");
        }

        Scene* scene = nullptr;
        Entity source = NULL_ENTITY;
        Entity made = NULL_ENTITY;
        if (lua_type(L, 1) == LUA_TSTRING){
            // a prefab: its instance under `parent` (else in the active scene), then aimed as a copy
            const PrefabAsset prefab = PrefabAsset::load(std::string(lua_tostring(L, 1)));
            if (prefab.getId() == 0){
                lua_pushnil(L);
                return 1;
            }
            scene = parent != NULL_ENTITY ? parentScene : ObjectManager::getActiveScene();
            const Entity instance = ObjectManager::instantiate(prefab, scene, parent);
            if (instance == NULL_ENTITY){
                lua_pushnil(L);
                return 1;
            }
            if (!scene->findComponent<WorldMarkerComponent>(instance)){
                ObjectManager::destroy(scene, instance, 0.0f);
                return luaL_error(L, "WorldMarker.spawn: the prefab's root has no World Marker (add one to it)");
            }
            WorldMarker marker(scene, instance);
            marker.setCamera(nullptr, NULL_ENTITY);
            marker.setTargetPoint(point, worldScene);
            if (lifetime >= 0.0f) marker.setLifetime(lifetime);
            made = instance;
        }else if (markerHandleArg(L, 1, scene, source)){
            if (!scene->findComponent<WorldMarkerComponent>(source))
                return luaL_error(L, "WorldMarker.spawn: the template has no World Marker (GameObject > UI > World Marker makes one)");
            made = WorldMarker::spawn(scene, source, point, worldScene, lifetime);
        }else{
            return luaL_error(L, "WorldMarker.spawn: argument 1 is the template (a GameObject with a World Marker) or a prefab path");
        }
        if (made == NULL_ENTITY){
            lua_pushnil(L);
            return 1;
        }
        if (!luabridge::push<WorldMarker>(L, WorldMarker(scene, made)))
            lua_pushnil(L);
        return 1;
    }

}

void LuaBinding::registerWorldMarkerClasses(lua_State *L){
#ifndef DISABLE_LUA_BINDINGS
    luabridge::getGlobalNamespace(L)
        .deriveClass<WorldMarker, EntityHandle>("WorldMarker")
        .addConstructor <void (*) (Scene*, Entity)> ()
        .addStaticFunction("spawn", &luaSpawn)
        .addProperty("enabled", &WorldMarker::isEnabled, &WorldMarker::setEnabled)
        // The GameObject followed, of any scene (a HUD scene's marker of a gameplay object); nil: targetPoint
        .addProperty("target",
            +[](const WorldMarker* self, lua_State* L) -> luabridge::LuaRef {
                return gameObjectRef(L, self->getTargetScene(), self->getTarget());
            },
            +[](WorldMarker* self, lua_State* L){
                const int index = lua_gettop(L);
                Scene* scene = nullptr;
                Entity entity = NULL_ENTITY;
                if (lua_isnil(L, index)) self->setTarget(nullptr, NULL_ENTITY);
                else if (markerHandleArg(L, index, scene, entity)) self->setTarget(scene, entity);
                else luaL_error(L, "WorldMarker.target: a GameObject or nil");
            })
        // The world point followed without a target (setting it clears the target): of the main scene
        .addProperty("targetPoint", &WorldMarker::getTargetPoint, +[](WorldMarker* self, Vector3 point){ self->setTargetPoint(point, nullptr); })
        .addProperty("worldOffset", &WorldMarker::getWorldOffset, &WorldMarker::setWorldOffset)
        // The camera that sees the target, of any scene; nil: the target scene's main camera
        .addProperty("camera",
            +[](const WorldMarker* self, lua_State* L) -> luabridge::LuaRef {
                Scene* scene = self->getCameraScene();
                const Entity camera = self->getCamera();
                if (!scene || camera == NULL_ENTITY || !scene->isEntityCreated(camera))
                    return luabridge::LuaRef(L);
                return luabridge::LuaRef(L, Camera(scene, camera));
            },
            +[](WorldMarker* self, lua_State* L){
                const int index = lua_gettop(L);
                Scene* scene = nullptr;
                Entity entity = NULL_ENTITY;
                if (lua_isnil(L, index)) self->setCamera(nullptr, NULL_ENTITY);
                else if (markerHandleArg(L, index, scene, entity)) self->setCamera(scene, entity);
                else luaL_error(L, "WorldMarker.camera: a Camera or nil");
            })
        // "hide", "clamp_to_edge" or "clamp_to_ellipse"
        .addProperty("offscreen", &WorldMarker::getOffscreen,
            +[](WorldMarker* self, lua_State* L){
                const int index = lua_gettop(L);
                const std::string mode = lua_type(L, index) == LUA_TSTRING ? lua_tostring(L, index) : std::string();
                if (!self->setOffscreen(mode))
                    luaL_error(L, "WorldMarker.offscreen: \"hide\", \"clamp_to_edge\" or \"clamp_to_ellipse\", not \"%s\"", mode.c_str());
            })
        // UI units from the Safe Area's edges when clamped
        .addProperty("padding", &WorldMarker::getPadding, &WorldMarker::setPadding)
        // A child turned toward the target while clamped (its art points up), nil for none
        .addProperty("arrow",
            +[](const WorldMarker* self, lua_State* L) -> luabridge::LuaRef {
                return gameObjectRef(L, self->getScene(), self->getArrow());
            },
            +[](WorldMarker* self, lua_State* L){
                const int index = lua_gettop(L);
                Scene* scene = nullptr;
                Entity entity = NULL_ENTITY;
                if (lua_isnil(L, index)) self->setArrow(NULL_ENTITY);
                else if (markerHandleArg(L, index, scene, entity) && scene == self->getScene()) self->setArrow(entity);
                else luaL_error(L, "WorldMarker.arrow: a GameObject of the marker's scene (its child), or nil");
            })
        .addProperty("fadeByDistance", &WorldMarker::isFadeByDistance, &WorldMarker::setFadeByDistance)
        .addProperty("fadeStart", &WorldMarker::getFadeStart, &WorldMarker::setFadeStart)
        .addProperty("fadeEnd", &WorldMarker::getFadeEnd, &WorldMarker::setFadeEnd)
        // Game seconds until the GameObject goes (0: forever); setting it starts the count again
        .addProperty("lifetime", &WorldMarker::getLifetime, &WorldMarker::setLifetime)
        .addProperty("isOnScreen", &WorldMarker::isOnScreen)
        .addProperty("isClamped", &WorldMarker::isClamped)
        .addProperty("isBehind", &WorldMarker::isBehind)
        // Canvas px of the pivot, from the top-left
        .addProperty("screenPosition", &WorldMarker::getScreenPosition)
        // Degrees clockwise from screen-up toward the target
        .addProperty("arrowAngle", &WorldMarker::getArrowAngle)
        .addProperty("distance", &WorldMarker::getDistance)
        .addProperty("alpha", &WorldMarker::getAlpha)
        .addProperty("age", &WorldMarker::getAge)
        .endClass();

    // object:getWorldMarker(): nil without one
    luabridge::getGlobalNamespace(L)
        .beginClass<GameObject>("GameObject")
        .addFunction("getWorldMarker", +[](GameObject* self) -> std::optional<WorldMarker> {
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity()) || !scene->findComponent<WorldMarkerComponent>(self->getEntity()))
                return std::nullopt;
            return WorldMarker(scene, self->getEntity());
        })
        .endClass();
#endif //DISABLE_LUA_BINDINGS
}
