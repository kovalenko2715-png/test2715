// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The includes and the helpers that more than one of the GameObject binding sources
// (GameObjectClassesLua*.cpp) use. Their registration is one function split in parts so that no
// unit of them needs the memory the whole one did (about 3.4 GB with GCC at -O3).

#ifndef GAMEOBJECTCLASSESLUA_H
#define GAMEOBJECTCLASSESLUA_H

#include "LuaBinding.h"
#include "LuaComponentSetters.h"
#include "script/binding/LocalizationArgsLua.h"
#include "component/MeshComponent.h"
#include "component/Transform.h"
#include "object/spline/Spline.h"
#include "object/spline/SplineAnimate.h"
#include "object/spline/SplineExtrude.h"
#include "object/spline/SplineInstantiate.h"
#include "component/AudioSnapshotComponent.h"
#include "component/AudioListenerComponent.h"
#include "component/AudioReverbZoneComponent.h"
#include "component/AmbienceZoneComponent.h"
#include "component/ButtonComponent.h"
#include "component/InputFieldComponent.h"
#include "component/PanelComponent.h"
#include "component/PixelPerfectCameraComponent.h"
#include "component/SafeAreaComponent.h"
#include "component/TextComponent.h"
#include "component/ActionComponent.h"

#include "lua.hpp"

#include "LuaBridge.h"
#include "script/binding/SceneConstructors.h"
#include "LuaBridgeAddon.h"
#include "LuaFunction.h"
#include "Scene.h"
#include "subsystem/RenderSystem.h"

#include "EntityHandle.h"
#include "Fog.h"
#include "LocalVolumetricFog.h"
#include "VolumetricClouds.h"
#include "ReflectionProbe.h"
#include "object/FluidSimulation.h"
#include "Skybox.h"
#include "Water.h"
#include "GameObject.h"
#include "Camera.h"
#include "Polygon.h"
#include "Terrain.h"
#include "Light.h"
#include "lighting/LightingTypes.h"
#include "Light2D.h"
#include "ShadowCaster2D.h"
#include "CapsuleShadowCaster.h"
#include "Mesh.h"
#include "Primitive.h"
#include "Mirror.h"
#include "Lattice.h"
#include "Tilemap.h"
#include "Bone.h"
#include "Model.h"
#include "PoseAnimator.h"
#include "AnimationPlayer.h"
#include <set>
#include <cstdio>

#include "Log.h"

#include "VertexAnimator.h"
#include "Animator.h"
#include "CameraShaker.h"
#include "CameraFollow.h"
#include "camera/CameraShake.h"
#include "camera/ShakePreset.h"
#include "VideoPlayer.h"
#include "animation/AnimationEvent.h"
#include "MeshPolygon.h"
#include "Points.h"
#include "ParticleSystem.h"
#include "LineRenderer.h"
#include "TrailRenderer.h"
#include "Sprite.h"
#include "script/LuaJson.h"
#include "sprite/SpriteSheet.h"
#include "pixelart/BitmapFont.h"
#include "pixelart/BitmapFontPool.h"
#include "pixelart/BitmapText.h"
#include "util/StringUtils.h"
#include "sprite/SpriteSheetPool.h"
#include "object/ui/Text.h"   // by path: lexbor has a dom/interfaces/text.h (Xcode header maps ignore case)
#include "object/ui/TextEffect.h"
#include "Image.h"
#include "Button.h"
#include "Panel.h"
#include "Scrollbar.h"
#include "Slider.h"
#include "Progressbar.h"
#include "InputField.h"
#include "object/ui/OnScreenControls.h"

#include <algorithm>
#include <cmath>
#include "LayoutGroup.h"
#include "object/ui/CanvasGroup.h"
#include "object/PixelPerfectCamera.h"
#include "AudioSource.h"
#include "AudioSourceSlots.h"
#include "Engine.h"
#include "ObjectManager.h"
#include "PrefabAsset.h"
#include "physics/PhysicsMaterial.h"
#include "component/PhysicsCommon.h"
#include <optional>
#include "WaterVolume.h"
#include "WaterExcluder.h"
#include "WaterWake.h"
#ifdef JASPERENGINE_PHYSICS_2D
#include "Rigidbody2D.h"
#include "CharacterController2D.h"
#include "Joint2D.h"
#include "component/Rigidbody2DComponent.h"
#include "Contact2D.h"
#include "Manifold2D.h"
#include "Collision2D.h"
#endif
#ifdef JASPERENGINE_PHYSICS_3D
#include "Rigidbody.h"
#include "Buoyancy.h"
#include "CharacterController.h"
#include "ControllerColliderHit.h"
#include "Joint3D.h"
#include "Ragdoll.h"
#include "physics/RagdollBuilder.h"
#include "component/RigidbodyComponent.h"
#include "Contact3D.h"
#include "CollideShapeResult3D.h"
#include "Collision.h"
#include <stdexcept>
#endif
#include "lighting/BakedLightingRuntime.h"
#include "lighting/LightProbes.h"
#include "render/AmbientGradient.h"
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace jasperengine::gameobjectlua {

    // a binding's global argument: a name, or nil to unbind (anything else is an error)
    inline std::string luaBindingGlobal(const luabridge::LuaRef& global, const char* function){
        if (global.isNil())
            return std::string();
        if (global.isString())
            return global.unsafe_cast<std::string>();
        throw std::runtime_error(std::string(function) + ": the global is a name (a string), or nil to unbind");
    }

inline bool luaObjectArg(lua_State* L, int index, Scene*& scene, Entity& entity, std::string* scriptClass);

// An entity field of a component shown to Lua (the Video Player's targets): a GameObject, nil
// for none
inline std::optional<GameObject> gameObjectOrNil(Scene* scene, Entity entity){
    if (!scene || entity == NULL_ENTITY || !scene->isEntityCreated(entity))
        return std::nullopt;
    return GameObject(scene, entity);
}

// ... set from a GameObject (any handle, a script instance), an entity number or nil
inline Entity entityOf(const luabridge::LuaRef& value, const char* field){
    if (value.isNil())
        return NULL_ENTITY;
    if (value.isNumber())
        return (Entity)value.unsafe_cast<lua_Integer>();
    lua_State* L = value.state();
    value.push(L);
    Scene* scene = nullptr;
    Entity entity = NULL_ENTITY;
    const bool ok = luaObjectArg(L, -1, scene, entity, nullptr);
    lua_pop(L, 1);
    if (!ok){
        Log::error("%s takes a GameObject or nil", field);
        return NULL_ENTITY;
    }
    return entity;
}

// A GameObject argument: any GameObject handle (EntityHandle and what derives from it), or
// a Lua script instance (its self: a table with scene and entity), whose class is returned
inline bool luaObjectArg(lua_State* L, int index, Scene*& scene, Entity& entity, std::string* scriptClass = nullptr){
    if (luabridge::isInstance<EntityHandle>(L, index)){
        auto handle = luabridge::get<EntityHandle*>(L, index);
        // one a script kept past its scene's unload is no object: its id may name another
        // GameObject of the Scene playing again (LuaBridge change 11 refuses it in typed decodes)
        if (!handle || !handle.value() || !handle.value()->hasLoadedScene()){
            return false;
        }
        scene = handle.value()->getScene();
        entity = handle.value()->getEntity();
        return true;
    }
    if (lua_istable(L, index)){
        const int top = lua_gettop(L);
        lua_getfield(L, index, "scene");
        lua_getfield(L, index, "entity");
        bool ok = false;
        if (luabridge::isInstance<Scene*>(L, -2) && lua_isinteger(L, -1)){
            auto sceneResult = luabridge::get<Scene*>(L, -2);
            if (sceneResult && sceneResult.value()){
                scene = sceneResult.value();
                entity = (Entity)lua_tointeger(L, -1);
                ok = true;
            }
        }
        if (ok && scriptClass){
            lua_getfield(L, index, "__name");
            if (lua_isstring(L, -1)){
                *scriptClass = lua_tostring(L, -1);
            }
        }
        lua_settop(L, top);
        return ok;
    }
    return false;
}

// The numeric getters (getPositionXYZ, Rigidbody2D:getLinearVelocityXY...): every read of a
// Vector property makes a userdata, these push plain numbers, so per-frame code that reads
// poses leaves no garbage (#415, #436). lua_CFunctions: LuaBridge returns a std::tuple as a table.
// getSelf: the bad-self error of any member call, and a destroyed or deleted handle refused
// before it is read (LuaBridge PATCHES.md 9)
template<typename T>
static T* luaNumericSelf(lua_State* L){
    if (!lua_isuserdata(L, 1)){
        luaL_error(L, "call it with ':' on its object");
    }
    return luabridge::detail::Userdata::getSelf<T>(L, false);
}

static inline int luaPushXYZ(lua_State* L, const Vector3& value){
    lua_pushnumber(L, value.x);
    lua_pushnumber(L, value.y);
    lua_pushnumber(L, value.z);
    return 3;
}

template<typename T>
bool luaValueArg(lua_State* L, int index, T& value){
    if (!luabridge::isInstance<T>(L, index)){
        return false;
    }
    auto result = luabridge::get<T>(L, index);
    if (!result){
        return false;
    }
    value = result.value();
    return true;
}

}

namespace jasperengine::gameobjectlua {

    // the shader a component draws with: its customShader, else the scene's default
    template <class T>
    std::string componentShader(const T* self, ShaderType type){
        const std::string shader = self->getCustomShader();
        Scene* scene = self->getScene();
        return (shader.empty() && scene) ? scene->getDefaultCustomShader(type) : shader;
    }
}

#endif /* GAMEOBJECTCLASSESLUA_H */
