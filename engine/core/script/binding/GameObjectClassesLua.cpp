// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "GameObjectClassesLua.h"

using namespace jasperengine;

namespace{

    // The registry table of the EntityHandle members a handle answers after its GameObject or
    // its scene is gone (the getters of exists, entity, scene, entityOwned), keyed by function
    const char entityHandleProbesKey = 0;

    // after the EntityHandle class is bound: its probes' getter functions go into that table
    void registerEntityHandleProbes(lua_State* L){
        lua_newtable(L);
        lua_rawgetp(L, LUA_REGISTRYINDEX, luabridge::detail::getClassRegistryKey<EntityHandle>());
        lua_rawgetp(L, -1, luabridge::detail::getPropgetKey());
        for (const char* probe : {"exists", "entity", "scene", "entityOwned"}){
            lua_getfield(L, -1, probe);
            if (!lua_isfunction(L, -1)){
                lua_pop(L, 1);
                continue;
            }
            lua_pushboolean(L, 1);
            lua_rawset(L, -5);
        }
        lua_pop(L, 2);
        lua_rawsetp(L, LUA_REGISTRYINDEX, &entityHandleProbesKey);
    }

    // the function the running member call is (level 0) is one of the probes
    bool runningEntityHandleProbe(lua_State* L){
        lua_Debug ar;
        if (!lua_getstack(L, 0, &ar) || !lua_getinfo(L, "f", &ar))
            return false;
        lua_rawgetp(L, LUA_REGISTRYINDEX, &entityHandleProbesKey);
        bool probe = false;
        if (lua_istable(L, -1)){
            lua_pushvalue(L, -2);
            lua_rawget(L, -2);
            probe = lua_toboolean(L, -1);
            lua_pop(L, 1);
        }
        lua_pop(L, 2);
        return probe;
    }

}

// A handle kept by Lua past its scene's unload or deletion (then a dangling scene pointer), or past its
// GameObject's destruction makes each call log an engine error (or throw after logging): all are
// refused here, before the call, with an error a pcall catches and nothing logged
bool jasperengine::luabridgeRefuseSelf(lua_State* L, const EntityHandle* handle){
    if (handle->existsInLoadedScene())
        return false;
    // its GameObject moved to another scene (moveGameObjectToScene, DontDestroyOnLoad): the handle
    // follows it. The handle is Lua's object, never a const one (LuaBridge's const is Lua-side)
    if (EntityHandle::hasMoveRecords() && const_cast<EntityHandle*>(handle)->followMove() && handle->existsInLoadedScene())
        return false;
    if (runningEntityHandleProbe(L))
        return false;
    const lua_Integer entity = static_cast<lua_Integer>(handle->getEntity());
    if (!handle->hasLoadedScene())
        lua_pushfstring(L, "GameObject %I no longer exists: its scene was unloaded (a handle kept across a scene load); test go.exists first", entity);
    else if (handle->getEntity() == NULL_ENTITY)
        lua_pushliteral(L, "empty GameObject handle (entity 0); test go.exists first");
    else
        lua_pushfstring(L, "GameObject %I no longer exists: it was destroyed; test go.exists first", entity);
    return true;
}

const char* jasperengine::luabridgeRefuseArgument(const EntityHandle* handle){
    if (handle->hasLoadedScene())
        return nullptr;
    return "a GameObject that no longer exists: its scene was unloaded (a handle kept across a scene load); test go.exists first";
}


// LightProbes.sample(scene, position [, normal]) (docs/specs/baked-probes-and-indirect.md R57): the
// light the scene's baked probes give a surface of `normal` (default up) at `position`, light to
// multiply by albedo as Lit takes it; the scene ambient where no probe reaches
namespace {
    int luaSampleLightProbes(lua_State* L){
        auto scene = luabridge::get<Scene*>(L, 1);
        if (!scene || !scene.value())
            return luaL_error(L, "LightProbes.sample(scene, position [, normal]): the first argument is the scene (self.scene)");
        auto position = luabridge::get<Vector3>(L, 2);
        if (!position)
            return luaL_argerror(L, 2, "a Vector3");
        Vector3 normal(0.0f, 1.0f, 0.0f);
        if (!lua_isnoneornil(L, 3)){
            auto given = luabridge::get<Vector3>(L, 3);
            if (!given)
                return luaL_argerror(L, 3, "a Vector3 normal");
            normal = *given;
            if (normal.length() > 0.0f)
                normal.normalize();
        }
        const Scene* s = scene.value();
        Vector4 sh[3];
        lightprobes::Blend blend;
        const BakedLightingRuntime* baked = s->findBakedLightingRuntime();
        // the scene ambient, and over it the probes as a moving mesh takes them (faded at their edge)
        if (s->getAmbientMode() == AmbientMode::GRADIENT){
            AmbientGradient::project(s->getAmbientSkyColorLinear(), s->getAmbientEquatorColorLinear(), s->getAmbientGroundColorLinear(), sh);
        }else{
            const Vector3 flat = s->getGlobalIlluminationColorLinear() * s->getGlobalIlluminationIntensity();
            for (int c = 0; c < 3; c++) sh[c] = Vector4(0.0f, 0.0f, 0.0f, flat[c]);
        }
        if (baked && baked->sampleProbes(*position, blend)){
            const Vector4 ambient[3] = {sh[0], sh[1], sh[2]};
            lightprobes::fade(blend, ambient, sh);
        }
        if (!luabridge::push(L, bakedlighting::evaluateSh(sh, normal)))
            lua_pushnil(L);
        return 1;
    }
}

// Layer masks read as Unity's int (Everything is -1) and take any integer, keeping its
// low 32 bits, so both -1 and ~LayerMask.getMask("UI") work
template<typename T>
static lua_Integer getLuaCullingMask(const T* self){
    return (lua_Integer)(int32_t)self->getCullingMask();
}

template<typename T>
static void setLuaCullingMask(T* self, lua_Integer mask){
    self->setCullingMask((uint32_t)mask);
}


// ---- GameObject.instantiate / destroy / destroyImmediate (Unity's Object.Instantiate...) ----


namespace {


// GameObject's transform members on an entity without a Transform (an action, a tween, the
// scene's own entities): the getters give nil, the setters raise an error (S95 REQ-3), never the
// engine error and C++ exception of getComponent
static const Transform* luaTransform(const GameObject* self){
    Scene* scene = self->getScene();
    return scene ? scene->findComponent<Transform>(self->getEntity()) : nullptr;
}

static GameObject& requireTransform(GameObject* self){
    if (!luaTransform(self)){
        Scene* scene = self->getScene();
        const std::string name = scene ? scene->getEntityNameRef(self->getEntity()) : std::string();
        throw std::runtime_error("GameObject '" + name + "' has no Transform");
    }
    return *self;
}

// x, y, z of the Transform; nothing (nil) without one, as the position property
template<Vector3 (GameObject::*getter)() const>
static int luaGameObjectXYZ(lua_State* L){
    GameObject* self = gameobjectlua::luaNumericSelf<GameObject>(L);
    if (!luaTransform(self)){
        return 0;
    }
    return gameobjectlua::luaPushXYZ(L, (self->*getter)());
}

// GameObject:setParent / parent = : any GameObject handle, a script instance or nil (the root)
static void luaSetParent(GameObject* self, const luabridge::LuaRef& value, bool worldPositionStays){
    if (value.isNil()){
        self->setParent(nullptr, worldPositionStays);
        return;
    }
    lua_State* L = value.state();
    value.push(L);
    Scene* scene = nullptr;
    Entity entity = NULL_ENTITY;
    const bool ok = gameobjectlua::luaObjectArg(L, -1, scene, entity, nullptr);
    lua_pop(L, 1);
    if (!ok){
        Log::error("GameObject.setParent takes a GameObject, a script or nil");
        return;
    }
    const EntityHandle parent(scene, entity);
    self->setParent(&parent, worldPositionStays);
}

// luaInstantiateBody's refusal: its message pushed, raised by luaInstantiate once the body's
// PrefabAsset and script class name are gone (luaL_error longjmps over C++ destructors)
constexpr int INSTANTIATE_RAISE = -1;

int luaInstantiateBody(lua_State* L){
    const int argc = lua_gettop(L);

    PrefabAsset prefab;
    bool fromPrefab = false;
    Scene* originalScene = nullptr;
    Entity original = NULL_ENTITY;
    std::string scriptClass;

    if (gameobjectlua::luaValueArg<PrefabAsset>(L, 1, prefab)){
        fromPrefab = true;
    }else if (lua_type(L, 1) == LUA_TSTRING){
        prefab = PrefabAsset::load(std::string(lua_tostring(L, 1)));
        fromPrefab = true;
    }else if (lua_type(L, 1) == LUA_TNUMBER){
        prefab = PrefabAsset::load((uint32_t)lua_tointeger(L, 1));
        fromPrefab = true;
    }else if (!gameobjectlua::luaObjectArg(L, 1, originalScene, original, &scriptClass)){
        lua_pushfstring(L, "GameObject.instantiate: argument 1 must be a PrefabAsset, a prefab path, a GameObject or a script");
        return INSTANTIATE_RAISE;
    }
    if (fromPrefab && prefab.getId() == 0){
        lua_pushnil(L);
        return 1;
    }

    Scene* scene = nullptr;
    Scene* parentScene = nullptr;
    Entity parent = NULL_ENTITY;
    bool worldSpace = false;
    bool placed = false;
    Vector3 position;
    Quaternion rotation;

    int next = 2;
    if (argc >= next && gameobjectlua::luaValueArg<Scene*>(L, next, scene)){
        if (!fromPrefab){
            lua_pushfstring(L, "GameObject.instantiate: a scene is given with a prefab only; a copy goes to its parent's scene");
            return INSTANTIATE_RAISE;
        }
        next++;
    }
    if (argc >= next && luabridge::isInstance<Vector3>(L, next)){
        if (!gameobjectlua::luaValueArg<Vector3>(L, next, position) || !gameobjectlua::luaValueArg<Quaternion>(L, next + 1, rotation)){
            lua_pushfstring(L, "GameObject.instantiate: a position goes with a rotation (Quaternion)");
            return INSTANTIATE_RAISE;
        }
        placed = true;
        next += 2;
    }
    if (argc >= next && !lua_isnil(L, next)){
        if (!gameobjectlua::luaObjectArg(L, next, parentScene, parent)){
            lua_pushfstring(L, "GameObject.instantiate: argument %d must be the parent GameObject", next);
            return INSTANTIATE_RAISE;
        }
        if (!placed && argc >= next + 1){
            worldSpace = lua_toboolean(L, next + 1) != 0;
        }
    }

    Entity root = NULL_ENTITY;
    Scene* resultScene = nullptr;
    if (fromPrefab){
        resultScene = parent != NULL_ENTITY ? parentScene : (scene ? scene : ObjectManager::getActiveScene());
        root = placed ? ObjectManager::instantiate(prefab, resultScene, position, rotation, parent)
                      : ObjectManager::instantiate(prefab, resultScene, parent, worldSpace);
    }else{
        resultScene = parent != NULL_ENTITY ? parentScene : originalScene;
        root = placed ? ObjectManager::instantiate(originalScene, original, resultScene, position, rotation, parent)
                      : ObjectManager::instantiate(originalScene, original, resultScene, parent, worldSpace);
    }

    if (root == NULL_ENTITY){
        lua_pushnil(L);
        return 1;
    }
    if (!scriptClass.empty() && LuaBinding::pushScriptObject(L, resultScene, root, scriptClass)){
        return 1;
    }
    if (!luabridge::push<GameObject>(L, GameObject(resultScene, root))){
        lua_pushnil(L);
    }
    return 1;
}

int luaInstantiate(lua_State* L){
    const int results = luaInstantiateBody(L);
    return results == INSTANTIATE_RAISE ? lua_error(L) : results;
}

// GameObject.destroy(object [, delay]) and GameObject.destroyImmediate(object): a
// GameObject or a script (its GameObject goes)
int luaDestroy(lua_State* L){
    Scene* scene = nullptr;
    Entity entity = NULL_ENTITY;
    if (lua_isnil(L, 1)){
        return 0;
    }
    if (!gameobjectlua::luaObjectArg(L, 1, scene, entity)){
        return luaL_error(L, "GameObject.destroy: argument 1 must be a GameObject or a script");
    }
    const float delay = (float)luaL_optnumber(L, 2, 0.0);
    ObjectManager::destroy(scene, entity, delay);
    return 0;
}

int luaDestroyImmediate(lua_State* L){
    Scene* scene = nullptr;
    Entity entity = NULL_ENTITY;
    if (lua_isnil(L, 1)){
        return 0;
    }
    if (!gameobjectlua::luaObjectArg(L, 1, scene, entity)){
        return luaL_error(L, "GameObject.destroyImmediate: argument 1 must be a GameObject or a script");
    }
    ObjectManager::destroyImmediate(scene, entity);
    return 0;
}

}


void LuaBinding::registerGameObjectClasses(lua_State *L){
#ifndef DISABLE_LUA_BINDINGS
    luabridge::getGlobalNamespace(L)
        .beginNamespace("CameraType")
        .addVariable("CAMERA_UI", CameraType::CAMERA_UI)
        .addVariable("CAMERA_ORTHO", CameraType::CAMERA_ORTHO)
        .addVariable("CAMERA_PERSPECTIVE", CameraType::CAMERA_PERSPECTIVE)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("FrustumPlane")
        .addVariable("FRUSTUM_PLANE_NEAR", FrustumPlane::FRUSTUM_PLANE_NEAR)
        .addVariable("FRUSTUM_PLANE_FAR", FrustumPlane::FRUSTUM_PLANE_FAR)
        .addVariable("FRUSTUM_PLANE_LEFT", FrustumPlane::FRUSTUM_PLANE_LEFT)
        .addVariable("FRUSTUM_PLANE_RIGHT", FrustumPlane::FRUSTUM_PLANE_RIGHT)
        .addVariable("FRUSTUM_PLANE_TOP", FrustumPlane::FRUSTUM_PLANE_TOP)
        .addVariable("FRUSTUM_PLANE_BOTTOM", FrustumPlane::FRUSTUM_PLANE_BOTTOM)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("LightType")
        .addVariable("DIRECTIONAL", LightType::DIRECTIONAL)
        .addVariable("POINT", LightType::POINT)
        .addVariable("SPOT", LightType::SPOT)
        .addVariable("AREA", LightType::AREA)
        .endNamespace();

    // an Area Light's shape (S99)
    luabridge::getGlobalNamespace(L)
        .beginNamespace("AreaLightShape")
        .addVariable("RECTANGLE", AreaLightShape::RECTANGLE)
        .addVariable("DISC", AreaLightShape::DISC)
        .endNamespace();

    // what a Light's intensity is in (util/LightPhotometry.h)
    luabridge::getGlobalNamespace(L)
        .beginNamespace("LightUnit")
        .addVariable("ENGINE", LightUnit::ENGINE)
        .addVariable("LUX", LightUnit::LUX)
        .addVariable("CANDELA", LightUnit::CANDELA)
        .addVariable("LUMEN", LightUnit::LUMEN)
        .addVariable("NITS", LightUnit::NITS)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("LightShading")
        .addVariable("BOTH", LightShading::BOTH)
        .addVariable("PIXEL", LightShading::PIXEL)
        .addVariable("VERTEX", LightShading::VERTEX)
        .endNamespace();

    // baked dynamic lighting (docs/specs/S105-baked-dynamic-lighting.md): a Light's Mode, its
    // state against the scene's bake, its effect and its pattern
    luabridge::getGlobalNamespace(L)
        .beginNamespace("LightBakeMode")
        .addVariable("REALTIME", LightBakeMode::REALTIME)
        .addVariable("MIXED", LightBakeMode::MIXED)
        .endNamespace();

    // light probes (docs/specs/baked-probes-and-indirect.md R57): a Mesh's Light Probes row, and the
    // light the scene's baked probes give a surface at a point
    luabridge::getGlobalNamespace(L)
        .beginNamespace("LightProbeUsage")
        .addVariable("BLEND_PROBES", LightProbeUsage::BLEND_PROBES)
        .addVariable("OFF", LightProbeUsage::OFF)
        .endNamespace();
    luabridge::getGlobalNamespace(L)
        .beginNamespace("LightProbes")
        .addFunction("sample", &luaSampleLightProbes)
        .addFunction("count", +[](Scene* scene) -> int {
            const BakedLightingRuntime* baked = scene ? scene->findBakedLightingRuntime() : nullptr;
            return baked && baked->getData() ? (int)baked->getData()->probes.size() : 0;
        })
        .endNamespace();

    // (C++'s OVERFLOWED: OVERFLOW is a macro of MSVC's math.h)
    luabridge::getGlobalNamespace(L)
        .beginNamespace("LightBakeState")
        .addVariable("NONE", LightBakeState::NONE)
        .addVariable("NOT_BAKED", LightBakeState::NOT_BAKED)
        .addVariable("BAKED", LightBakeState::BAKED)
        .addVariable("STALE", LightBakeState::STALE)
        .addVariable("OVERFLOW", LightBakeState::OVERFLOWED)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("LightEffect")
        .addVariable("NONE", LightEffect::NONE)
        .addVariable("PULSE", LightEffect::PULSE)
        .addVariable("FLICKER", LightEffect::FLICKER)
        .addVariable("RANDOM", LightEffect::RANDOM)
        .addVariable("STROBE", LightEffect::STROBE)
        .addVariable("CANDLE", LightEffect::CANDLE)
        .addVariable("FIRE", LightEffect::FIRE)
        .addVariable("GENERATOR", LightEffect::GENERATOR)
        .addVariable("LIGHTNING", LightEffect::LIGHTNING)
        .addVariable("PULSAR", LightEffect::PULSAR)
        .addVariable("FLUORESCENT_STARTER", LightEffect::FLUORESCENT_STARTER)
        .addVariable("FLUORESCENT_CLICKER", LightEffect::FLUORESCENT_CLICKER)
        .addVariable("FLUORESCENT_RANDOM", LightEffect::FLUORESCENT_RANDOM)
        .addVariable("CLOUDY", LightEffect::CLOUDY)
        .addVariable("OVERCAST", LightEffect::OVERCAST)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("LightPattern")
        .addVariable("NONE", LightPattern::NONE)
        .addVariable("WAVE", LightPattern::WAVE)
        .addVariable("INTERFERENCE", LightPattern::INTERFERENCE)
        .addVariable("ROTOR", LightPattern::ROTOR)
        .addVariable("SHOCK", LightPattern::SHOCK)
        .addVariable("DISCO", LightPattern::DISCO)
        .addVariable("DISCOBALL", LightPattern::DISCOBALL)
        .addVariable("WATER_SHIMMER", LightPattern::WATER_SHIMMER)
        .addVariable("FIRE_SHIMMER", LightPattern::FIRE_SHIMMER)
        .endNamespace();

#ifdef JASPERENGINE_PHYSICS_2D
    luabridge::getGlobalNamespace(L)
        .beginNamespace("Collider2DType")
        .addVariable("POLYGON", Collider2DType::POLYGON)
        .addVariable("CIRCLE", Collider2DType::CIRCLE)
        .addVariable("CAPSULE", Collider2DType::CAPSULE)
        .addVariable("SEGMENT", Collider2DType::SEGMENT)
        .addVariable("CHAIN", Collider2DType::CHAIN)
        .endNamespace();
#endif

#ifdef JASPERENGINE_PHYSICS_3D
    luabridge::getGlobalNamespace(L)
        .beginNamespace("Collider3DType")
        .addVariable("SPHERE", Collider3DType::SPHERE)
        .addVariable("BOX", Collider3DType::BOX)
        .addVariable("CAPSULE", Collider3DType::CAPSULE)
        .addVariable("TAPERED_CAPSULE", Collider3DType::TAPERED_CAPSULE)
        .addVariable("CYLINDER", Collider3DType::CYLINDER)
        .addVariable("CONVEX_HULL", Collider3DType::CONVEX_HULL)
        .addVariable("MESH", Collider3DType::MESH)
        .addVariable("HEIGHTFIELD", Collider3DType::HEIGHTFIELD)
        .endNamespace();
#endif

    luabridge::getGlobalNamespace(L)
        .beginNamespace("BodyType")
        .addVariable("STATIC", BodyType::STATIC)
        .addVariable("KINEMATIC", BodyType::KINEMATIC)
        .addVariable("DYNAMIC", BodyType::DYNAMIC)
        .endNamespace();

#ifdef JASPERENGINE_PHYSICS_3D
    luabridge::getGlobalNamespace(L)
        .beginNamespace("RigidbodyMotionQuality")
        .addVariable("DISCRETE", RigidbodyMotionQuality::DISCRETE)
        .addVariable("LINEAR_CAST", RigidbodyMotionQuality::LINEAR_CAST)
        .endNamespace();
#endif

#ifdef JASPERENGINE_PHYSICS_2D
    luabridge::getGlobalNamespace(L)
        .beginNamespace("Joint2DType")
        .addVariable("DISTANCE", Joint2DType::DISTANCE)
        .addVariable("REVOLUTE", Joint2DType::REVOLUTE)
        .addVariable("PRISMATIC", Joint2DType::PRISMATIC)
        .addVariable("MOUSE", Joint2DType::MOUSE)
        .addVariable("WHEEL", Joint2DType::WHEEL)
        .addVariable("WELD", Joint2DType::WELD)
        .addVariable("MOTOR", Joint2DType::MOTOR)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("JointLimitState2D")
        .addVariable("INACTIVE", JointLimitState2D::INACTIVE)
        .addVariable("LOWER", JointLimitState2D::LOWER)
        .addVariable("UPPER", JointLimitState2D::UPPER)
        .addVariable("EQUAL", JointLimitState2D::EQUAL)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("CollisionDetectionMode2D")
        .addVariable("DISCRETE", CollisionDetectionMode2D::DISCRETE)
        .addVariable("CONTINUOUS", CollisionDetectionMode2D::CONTINUOUS)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("RigidbodySleepMode2D")
        .addVariable("NEVER_SLEEP", RigidbodySleepMode2D::NEVER_SLEEP)
        .addVariable("START_AWAKE", RigidbodySleepMode2D::START_AWAKE)
        .addVariable("START_ASLEEP", RigidbodySleepMode2D::START_ASLEEP)
        .endNamespace();
#endif

    // shared by 2D and 3D joints and materials (component/PhysicsCommon.h)
    luabridge::getGlobalNamespace(L)
        .beginNamespace("JointAnchorSpace")
        .addVariable("WORLD", JointAnchorSpace::WORLD)
        .addVariable("LOCAL", JointAnchorSpace::LOCAL)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("JointBreakAction")
        .addVariable("IGNORE", JointBreakAction::IGNORE)
        .addVariable("CALLBACK_ONLY", JointBreakAction::CALLBACK_ONLY)
        .addVariable("DISABLE", JointBreakAction::DISABLE)
        .addVariable("DESTROY", JointBreakAction::DESTROY)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("RigidbodyInterpolation")
        .addVariable("SCENE", RigidbodyInterpolation::SCENE)
        .addVariable("NONE", RigidbodyInterpolation::NONE)
        .addVariable("INTERPOLATE", RigidbodyInterpolation::INTERPOLATE)
        .addVariable("EXTRAPOLATE", RigidbodyInterpolation::EXTRAPOLATE)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("PhysicsMaterialCombine")
        .addVariable("AVERAGE", PhysicsMaterialCombine::AVERAGE)
        .addVariable("GEOMETRIC_MEAN", PhysicsMaterialCombine::GEOMETRIC_MEAN)
        .addVariable("MINIMUM", PhysicsMaterialCombine::MINIMUM)
        .addVariable("MULTIPLY", PhysicsMaterialCombine::MULTIPLY)
        .addVariable("MAXIMUM", PhysicsMaterialCombine::MAXIMUM)
        .endNamespace();

#ifdef JASPERENGINE_PHYSICS_3D
    luabridge::getGlobalNamespace(L)
        .beginNamespace("Joint3DType")
        .addVariable("FIXED", Joint3DType::FIXED)
        .addVariable("DISTANCE", Joint3DType::DISTANCE)
        .addVariable("POINT", Joint3DType::POINT)
        .addVariable("HINGE", Joint3DType::HINGE)
        .addVariable("CONE", Joint3DType::CONE)
        .addVariable("PRISMATIC", Joint3DType::PRISMATIC)
        .addVariable("SWINGTWIST", Joint3DType::SWINGTWIST)
        .addVariable("SIXDOF", Joint3DType::SIXDOF)
        .addVariable("PATH", Joint3DType::PATH)
        .addVariable("GEAR", Joint3DType::GEAR)
        .addVariable("RACKANDPINON", Joint3DType::RACKANDPINON)
        .addVariable("PULLEY", Joint3DType::PULLEY)
        .endNamespace();

    // a SIXDOF axis (Unity ConfigurableJointMotion)
    luabridge::getGlobalNamespace(L)
        .beginNamespace("JointMotion")
        .addVariable("LOCKED", JointMotion::LOCKED)
        .addVariable("LIMITED", JointMotion::LIMITED)
        .addVariable("FREE", JointMotion::FREE)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("SwingType")
        .addVariable("CONE", JointSwingType::CONE)
        .addVariable("PYRAMID", JointSwingType::PYRAMID)
        .endNamespace();
#endif

    luabridge::getGlobalNamespace(L)
        .beginClass<EntityHandle>("EntityHandle")
        .addConstructor <void (Scene*), void (*) (Scene*, Entity)> ()
        .addProperty("scene", &EntityHandle::getLoadedScene)
        .addProperty("entity", &EntityHandle::getEntity)
        .addProperty("exists", &EntityHandle::existsInLoadedScene)
        .addProperty("name", &EntityHandle::getName, &EntityHandle::setName)
        .addProperty("entityOwned", &EntityHandle::isEntityOwned, &EntityHandle::setEntityOwned)
        .addFunction("setActive", &EntityHandle::setActive)
        .addFunction("isActive", &EntityHandle::isActive)
        .addFunction("isActiveInHierarchy", &EntityHandle::isActiveInHierarchy)
        .addProperty("activeSelf", &EntityHandle::isActive)
        .addProperty("activeInHierarchy", &EntityHandle::isActiveInHierarchy)
        .addProperty("tag", &EntityHandle::getTag, &EntityHandle::setTag)
        .addFunction("compareTag", &EntityHandle::compareTag)
        .addProperty("layer", &EntityHandle::getLayer, &EntityHandle::setLayer)
        // Unity's GetComponent<Script>() family: the Lua script instances of this GameObject
        .addFunction("getScript", &LuaBinding::luaGetScript)
        .addFunction("getScripts", &LuaBinding::luaGetScripts)
        .addFunction("getScriptInChildren", &LuaBinding::luaGetScriptInChildren)
        .addFunction("getScriptsInChildren", &LuaBinding::luaGetScriptsInChildren)
        .addFunction("getScriptInParent", &LuaBinding::luaGetScriptInParent)
        .addFunction("hasComponent", &LuaBinding::luaHasComponent)
        .addFunction("getComponent", &LuaBinding::luaGetComponent)
        .endClass();
    registerEntityHandleProbes(L);

    luabridge::getGlobalNamespace(L)
        .deriveClass<Fog, EntityHandle>("Fog")
        .addConstructor <void (Scene*), void (*) (Scene*, Entity)> ()
        .addProperty("type", &Fog::getType, &Fog::setType)
        .addProperty("color", &Fog::getColor, (void(Fog::*)(Vector3))&Fog::setColor)
        .addFunction("setColor", (void(Fog::*)(const float, const float, const float))&Fog::setColor)
        .addProperty("density", &Fog::getDensity, &Fog::setDensity)
        .addProperty("linearStart", &Fog::getLinearStart, &Fog::setLinearStart)
        .addProperty("linearEnd", &Fog::getLinearEnd, &Fog::setLinearEnd)
        .addFunction("setLinearStartEnd", &Fog::setLinearStartEnd)
        .addProperty("colorMode", &Fog::getColorMode, &Fog::setColorMode)
        .addProperty("attenuationDistance", &Fog::getAttenuationDistance, &Fog::setAttenuationDistance)
        .addProperty("baseHeight", &Fog::getBaseHeight, &Fog::setBaseHeight)
        .addProperty("maximumHeight", &Fog::getMaximumHeight, &Fog::setMaximumHeight)
        .addProperty("startDistance", &Fog::getStartDistance, &Fog::setStartDistance)
        .addProperty("maxFogDistance", &Fog::getMaxFogDistance, &Fog::setMaxFogDistance)
        .addProperty("maxOpacity", &Fog::getMaxOpacity, &Fog::setMaxOpacity)
        .addProperty("directionalInscattering", &Fog::getDirectionalInscattering, &Fog::setDirectionalInscattering)
        .addProperty("anisotropy", &Fog::getAnisotropy, &Fog::setAnisotropy)
        .addProperty("skyFill", &Fog::isSkyFill, &Fog::setSkyFill)
        .addProperty("skyFillAngle", &Fog::getSkyFillAngle, &Fog::setSkyFillAngle)
        .addProperty("albedo", &Fog::getAlbedo, &Fog::setAlbedo)
        .addProperty("ambientMultiplier", &Fog::getAmbientMultiplier, &Fog::setAmbientMultiplier)
        .addProperty("emissive", &Fog::getEmissive, &Fog::setEmissive)
        .addProperty("volumetric", &Fog::isVolumetric, &Fog::setVolumetric)
        .addProperty("volumetricDistance", &Fog::getVolumetricDistance, &Fog::setVolumetricDistance)
        .addProperty("lightShafts", &Fog::isLightShafts, &Fog::setLightShafts)
        .addProperty("noiseIntensity", &Fog::getNoiseIntensity, &Fog::setNoiseIntensity)
        .addProperty("noiseScale", &Fog::getNoiseScale, &Fog::setNoiseScale)
        .addProperty("wind", &Fog::getWind, (void(Fog::*)(Vector3))&Fog::setWind)
        .addFunction("setWind", (void(Fog::*)(float, float, float))&Fog::setWind)
        .addProperty("qualityOverride", &Fog::getQualityOverride, &Fog::setQualityOverride)
        .addFunction("applyPreset", &Fog::applyPreset)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<VolumetricClouds, EntityHandle>("VolumetricClouds")
        .addConstructor <void (Scene*), void (*) (Scene*, Entity)> ()
        .addProperty("preset", &VolumetricClouds::getPreset, &VolumetricClouds::setPreset)
        .addProperty("rendering", &VolumetricClouds::getRendering, &VolumetricClouds::setRendering)
        .addProperty("coverage", &VolumetricClouds::getCoverage, &VolumetricClouds::setCoverage)
        .addProperty("density", &VolumetricClouds::getDensity, &VolumetricClouds::setDensity)
        .addProperty("shapeScale", &VolumetricClouds::getShapeScale, &VolumetricClouds::setShapeScale)
        .addProperty("shapeFactor", &VolumetricClouds::getShapeFactor, &VolumetricClouds::setShapeFactor)
        .addProperty("erosionFactor", &VolumetricClouds::getErosionFactor, &VolumetricClouds::setErosionFactor)
        .addProperty("erosionScale", &VolumetricClouds::getErosionScale, &VolumetricClouds::setErosionScale)
        .addProperty("bottomAltitude", &VolumetricClouds::getBottomAltitude, &VolumetricClouds::setBottomAltitude)
        .addProperty("altitudeRange", &VolumetricClouds::getAltitudeRange, &VolumetricClouds::setAltitudeRange)
        .addProperty("earthCurvature", &VolumetricClouds::getEarthCurvature, &VolumetricClouds::setEarthCurvature)
        .addProperty("windDirection", &VolumetricClouds::getWindDirection, &VolumetricClouds::setWindDirection)
        .addProperty("windSpeed", &VolumetricClouds::getWindSpeed, &VolumetricClouds::setWindSpeed)
        .addProperty("weatherMap", &VolumetricClouds::getWeatherMap, &VolumetricClouds::setWeatherMap)
        .addProperty("weatherMapScale", &VolumetricClouds::getWeatherMapScale, &VolumetricClouds::setWeatherMapScale)
        .addProperty("sunLightDimmer", &VolumetricClouds::getSunLightDimmer, &VolumetricClouds::setSunLightDimmer)
        .addProperty("ambientLightDimmer", &VolumetricClouds::getAmbientLightDimmer, &VolumetricClouds::setAmbientLightDimmer)
        .addProperty("maxDistance", &VolumetricClouds::getMaxDistance, &VolumetricClouds::setMaxDistance)
        .addProperty("qualityOverride", &VolumetricClouds::getQualityOverride, &VolumetricClouds::setQualityOverride)
        .endClass();

    // the water surfaces (meshes drawn with library:water) at a point, with their waves
    luabridge::getGlobalNamespace(L)
        .beginClass<Water>("Water")
        .addStaticFunction("getHeight", &Water::getHeight)
        .addStaticFunction("getNormal", &Water::getNormal)
        .addStaticFunction("isUnderwater", &Water::isUnderwater)
        // the scene clock the waves run on (Water.getTime(scene); the main scene's without one)
        .addStaticFunction("getTime",
            luabridge::overload<>(+[]() -> float { return Water::getTime(nullptr); }),
            luabridge::overload<Scene*>(+[](Scene* scene) -> float { return Water::getTime(scene); }))
        .addStaticFunction("sample", &Water::sample)
        .addStaticFunction("sampleHeight", &Water::sampleHeight)
        .endClass();

    // what the water is at a point (Water.sample)
    luabridge::getGlobalNamespace(L)
        .beginClass<WaterSample>("WaterSample")
        .addProperty("inWater", &WaterSample::isInWater)
        .addProperty("surfaceHeight", &WaterSample::getSurfaceHeight)
        .addProperty("normal", &WaterSample::getNormal)
        .addProperty("flowVelocity", &WaterSample::getFlowVelocity)
        .addProperty("volume", &WaterSample::getVolume)
        .addProperty("hasWater", &WaterSample::hasWater)
        // the Water Excluder keeping the point dry (inWater false), and the Water Wakes there
        .addProperty("excluder", &WaterSample::getExcluder)
        .addProperty("excluded", &WaterSample::isExcluded)
        .addProperty("wakeFoam", &WaterSample::getWakeFoam)
        .addProperty("wakeHeight", &WaterSample::getWakeHeight)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("WaterVolumeWaves")
        .addVariable("FROM_MATERIAL", WaterVolumeWaves::FROM_MATERIAL)
        .addVariable("NONE", WaterVolumeWaves::NONE)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .deriveClass<WaterVolume, EntityHandle>("WaterVolume")
        .addConstructor <void (Scene*, Entity)> ()
        .addProperty("valid", &WaterVolume::isValid)
        .addProperty("enabled", &WaterVolume::isEnabled, &WaterVolume::setEnabled)
        .addProperty("size", &WaterVolume::getSize, &WaterVolume::setSize)
        .addProperty("surfaceOffset", &WaterVolume::getSurfaceOffset, &WaterVolume::setSurfaceOffset)
        .addProperty("infinite", &WaterVolume::isInfinite, &WaterVolume::setInfinite)
        .addProperty("density", &WaterVolume::getDensity, &WaterVolume::setDensity)
        .addProperty("flow", &WaterVolume::getFlow, &WaterVolume::setFlow)
        .addProperty("linearDrag", &WaterVolume::getLinearDrag, &WaterVolume::setLinearDrag)
        .addProperty("angularDrag", &WaterVolume::getAngularDrag, &WaterVolume::setAngularDrag)
        .addProperty("waves", &WaterVolume::getWaves, &WaterVolume::setWaves)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("WaterExcluderShape")
        .addVariable("BOX", WaterExcluderShape::BOX)
        .addVariable("SPHERE", WaterExcluderShape::SPHERE)
        .addVariable("CONVEX_HULL", WaterExcluderShape::CONVEX_HULL)
        .endNamespace();

    // keeps water out: no surface drawn inside, no underwater fade, nothing floated but its own body
    luabridge::getGlobalNamespace(L)
        .deriveClass<WaterExcluder, EntityHandle>("WaterExcluder")
        .addConstructor <void (Scene*, Entity)> ()
        .addProperty("valid", &WaterExcluder::isValid)
        .addProperty("enabled", &WaterExcluder::isEnabled, &WaterExcluder::setEnabled)
        .addProperty("shape", &WaterExcluder::getShape, &WaterExcluder::setShape)
        .addProperty("center", &WaterExcluder::getCenter, &WaterExcluder::setCenter)
        .addProperty("size", &WaterExcluder::getSize, &WaterExcluder::setSize)
        .addProperty("hullStatus", &WaterExcluder::getHullStatus)
        .addProperty("hullFaces", &WaterExcluder::getHullFaces)
        .addFunction("contains", &WaterExcluder::contains)
        .endClass();

    // foam and waves left on the water while it moves
    luabridge::getGlobalNamespace(L)
        .deriveClass<WaterWake, EntityHandle>("WaterWake")
        .addConstructor <void (Scene*, Entity)> ()
        .addProperty("valid", &WaterWake::isValid)
        .addProperty("enabled", &WaterWake::isEnabled, &WaterWake::setEnabled)
        .addProperty("foam", &WaterWake::getFoam, &WaterWake::setFoam)
        .addProperty("waves", &WaterWake::getWaves, &WaterWake::setWaves)
        .addProperty("width", &WaterWake::getWidth, &WaterWake::setWidth)
        .addProperty("length", &WaterWake::getLength, &WaterWake::setLength)
        .addProperty("emitting", &WaterWake::isEmitting)
        .addProperty("speed", &WaterWake::getSpeed)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Skybox, EntityHandle>("Skybox")
        .addConstructor <void (Scene*), void (*) (Scene*, Entity)> ()
        // six images in the order +X (right), -X (left), +Y (up), -Y (down), +Z (front), -Z (back): the
        // Inspector's Positive X ... Negative Z slots (not Texture:setCubePaths' front, back, left, right, up, down)
        .addFunction("setTextures", 
            luabridge::overload<const std::string&,const std::string&,const std::string&,const std::string&,const std::string&,const std::string&>(&Skybox::setTextures),
            luabridge::overload<const std::string&,TextureData,TextureData,TextureData,TextureData,TextureData,TextureData>(&Skybox::setTextures))
        .addFunction("setTexture", &Skybox::setTexture)
        .addFunction("setTexturePositiveX", &Skybox::setTexturePositiveX)
        .addFunction("setTextureNegativeX", &Skybox::setTextureNegativeX)
        .addFunction("setTexturePositiveY", &Skybox::setTexturePositiveY)
        .addFunction("setTextureNegativeY", &Skybox::setTextureNegativeY)
        .addFunction("setTexturePositiveZ", &Skybox::setTexturePositiveZ)
        .addFunction("setTextureNegativeZ", &Skybox::setTextureNegativeZ)
        .addProperty("color", &Skybox::getColor, (void(Skybox::*)(Vector4))&Skybox::setColor)
        .addFunction("setColor", 
            luabridge::overload<const float, const float, const float>(&Skybox::setColor),
            luabridge::overload<const float, const float, const float, const float>(&Skybox::setColor))
        .addProperty("alpha", &Skybox::getAlpha, &Skybox::setAlpha)
        .addProperty("rotation", &Skybox::getRotation, &Skybox::setRotation)
        // false draws no sky (nor its probe captures) and keeps its lighting (S94 F16)
        .addProperty("visible", &Skybox::isVisible, &Skybox::setVisible)
        .addFunction("setVisible", &Skybox::setVisible)
        .addProperty("customShader", &Skybox::getCustomShader, &Skybox::setCustomShader)
        .addFunction("setShaderUniform",
            luabridge::overload<const std::string&, const Vector4&>(&Skybox::setShaderUniform),
            luabridge::overload<const std::string&, const Vector3&>(&Skybox::setShaderUniform),
            luabridge::overload<const std::string&, const Vector2&>(&Skybox::setShaderUniform),
            luabridge::overload<const std::string&, float>(&Skybox::setShaderUniform))
        .addFunction("getShaderUniform", &Skybox::getShaderUniform)
        .addFunction("removeShaderUniform", &Skybox::removeShaderUniform)
        // shader library: setShaderParam sets a @property (as setShaderUniform), getShaderParam
        // falls back to the manifest default
        .addFunction("setShaderParam",
            luabridge::overload<const std::string&, const Vector4&>(&Skybox::setShaderUniform),
            luabridge::overload<Skybox*, const std::string&, const Vector3&>(+[](Skybox* self, const std::string& name, const Vector3& value) {
                // a colour given as (r, g, b) is opaque
                self->setShaderUniform(name, LuaBinding::getShaderParamValue(gameobjectlua::componentShader(self, ShaderType::SKYBOX), name, value));
            }),
            luabridge::overload<const std::string&, const Vector2&>(&Skybox::setShaderUniform),
            luabridge::overload<const std::string&, float>(&Skybox::setShaderUniform))
        .addFunction("getShaderParam", &Skybox::getShaderParam)
        // a custom-block member that follows a global shader value (Shader.setGlobal*); nil unbinds
        .addFunction("setShaderGlobalBinding", +[](Skybox* self, const std::string& member, luabridge::LuaRef global) -> bool {
            return self->setShaderGlobalBinding(member, gameobjectlua::luaBindingGlobal(global, "Skybox.setShaderGlobalBinding"));
        })
        .addFunction("getShaderGlobalBinding", +[](const Skybox* self, const std::string& member, lua_State* L) -> luabridge::LuaRef {
            const std::string global = self->getShaderGlobalBinding(member);
            return global.empty() ? luabridge::LuaRef(L) : luabridge::LuaRef(L, global);
        })
        .addFunction("removeShaderParam", &Skybox::removeShaderUniform)
        .addFunction("setShaderTexture", &Skybox::setShaderTexture)
        .addFunction("getShaderTexture", &Skybox::getShaderTexture)
        .addFunction("setShaderFeature", &Skybox::setShaderFeature)
        .addFunction("isShaderFeatureEnabled", &Skybox::isShaderFeatureEnabled)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<GameObject, EntityHandle>("GameObject")
        .addConstructor(sceneconstructors::ofScene<GameObject>(), sceneconstructors::ofEntity<GameObject>())
        .addStaticFunction("instantiate", &luaInstantiate)
        .addStaticFunction("destroy", &luaDestroy)
        .addStaticFunction("destroyImmediate", &luaDestroyImmediate)
        // scene-wide lookups (Unity's GameObject.Find, FindWithTag, FindObjectOfType...)
        .addStaticFunction("find", &LuaBinding::luaFind)
        .addStaticFunction("findWithTag", &LuaBinding::luaFindWithTag)
        .addStaticFunction("findGameObjectsWithTag", &LuaBinding::luaFindGameObjectsWithTag)
        .addStaticFunction("findObjectOfType", &LuaBinding::luaFindObjectOfType)
        .addStaticFunction("findObjectsOfType", &LuaBinding::luaFindObjectsOfType)
        // persistent objects (Unity's DontDestroyOnLoad, also a global function)
        .addStaticFunction("dontDestroyOnLoad", &LuaBinding::luaDontDestroyOnLoad)
        .addStaticFunction("isPersistent", &LuaBinding::luaIsPersistent)
        .addStaticFunction("persistSingleton", &LuaBinding::luaPersistSingleton)
        .addFunction("addChild", 
            luabridge::overload<GameObject*>(&GameObject::addChild),
            luabridge::overload<Entity>(&GameObject::addChild))
        .addFunction("removeChild", 
            luabridge::overload<GameObject*>(&GameObject::removeChild),
            luabridge::overload<Entity>(&GameObject::removeChild))
        .addFunction("removeParent", &GameObject::removeParent)
        // Unity's Transform hierarchy: parent (nil at the root; assigning keeps the world placement),
        // setParent(p [, worldPositionStays = true]), childCount, getChild(i) (0-based), getChildren(),
        // findChild("Arm/Hand")
        .addProperty("parent", &GameObject::getParent,
            [](GameObject* self, luabridge::LuaRef value) { luaSetParent(&requireTransform(self), value, true); })
        .addFunction("setParent", [](GameObject* self, luabridge::LuaRef parent, std::optional<bool> worldPositionStays) {
            luaSetParent(&requireTransform(self), parent, worldPositionStays.value_or(true));
        })
        .addProperty("childCount", &GameObject::getChildCount)
        .addFunction("getChild", &GameObject::getChild)
        .addFunction("getChildren", &GameObject::getChildren)
        .addFunction("findChild", &GameObject::findChild)
        .addFunction("moveToTop", &GameObject::moveToTop)
        .addFunction("moveUp", &GameObject::moveUp)
        .addFunction("moveDown", &GameObject::moveDown)
        .addFunction("moveToBottom", &GameObject::moveToBottom)
        // nil without a Transform (an action, a tween); the setters raise an error then. A kinematic
        // Rigidbody follows what they write, from any callback (onUpdate, onFixedUpdate, a coroutine),
        // and the next frame reads it back; a dynamic one is moved by as much from onUpdate, and
        // from onFixedUpdate the simulation overwrites it
        .addProperty("position", [](const GameObject* self) -> std::optional<Vector3> {
                if (!luaTransform(self)) return std::nullopt;
                return self->getPosition(); },
            [](GameObject* self, Vector3 position) { requireTransform(self).setPosition(position); })
        // (x, y [, z = 0])
        .addFunction("setPosition", [](GameObject* self, float x, float y, std::optional<float> z) {
            requireTransform(self).setPosition(x, y, z.value_or(0.0f)); })
        .addFunction("getPositionXYZ", &luaGameObjectXYZ<&GameObject::getPosition>)
        .addFunction("getScaleXYZ", &luaGameObjectXYZ<&GameObject::getScale>)
        .addFunction("getWorldPositionXYZ", &luaGameObjectXYZ<&GameObject::getWorldPosition>)
        .addFunction("getWorldPosition", [](const GameObject* self) -> std::optional<Vector3> {
            if (!luaTransform(self)) return std::nullopt;
            return self->getWorldPosition(); })
        .addProperty("rotation", [](const GameObject* self) -> std::optional<Quaternion> {
                if (!luaTransform(self)) return std::nullopt;
                return self->getRotation(); },
            [](GameObject* self, Quaternion rotation) { requireTransform(self).setRotation(rotation); })
        .addFunction("setRotation", [](GameObject* self, float xAngle, float yAngle, float zAngle) {
            requireTransform(self).setRotation(xAngle, yAngle, zAngle); })
        .addFunction("getWorldRotation", [](const GameObject* self) -> std::optional<Quaternion> {
            if (!luaTransform(self)) return std::nullopt;
            return self->getWorldRotation(); })
        .addProperty("scale", [](const GameObject* self) -> std::optional<Vector3> {
                if (!luaTransform(self)) return std::nullopt;
                return self->getScale(); },
            [](GameObject* self, Vector3 scale) { requireTransform(self).setScale(scale); })
        // uniform, or per axis (S94 F31: distinct arities, no userdata miss)
        .addFunction("setScale",
            [](GameObject* self, float factor) { requireTransform(self).setScale(factor); },
            [](GameObject* self, float x, float y, float z) { requireTransform(self).setScale(x, y, z); })
        .addFunction("getWorldScale", [](const GameObject* self) -> std::optional<Vector3> {
            if (!luaTransform(self)) return std::nullopt;
            return self->getWorldScale(); })
        .addProperty("visible", &GameObject::isVisible, &GameObject::setVisible)
        .addFunction("setVisibleOnly", &GameObject::setVisibleOnly)
        .addFunction("setBillboard", (void(GameObject::*)(bool, bool, bool))&GameObject::setBillboard)
        .addProperty("billboard", &GameObject::isBillboard, (void(GameObject::*)(bool))&GameObject::setBillboard)
        .addProperty("billboardRotation", &GameObject::getBillboardRotation, (void(GameObject::*)(Quaternion))&GameObject::setBillboardRotation)
        .addFunction("setBillboardRotation", (void(GameObject::*)(const float, const float, const float))&GameObject::setBillboardRotation)
        .addProperty("fakeBillboard", &GameObject::isFakeBillboard, &GameObject::setFakeBillboard)
        .addProperty("cylindricalBillboard", &GameObject::isCylindricalBillboard, &GameObject::setCylindricalBillboard)
        .addProperty("localMatrix", [](const GameObject* self) -> std::optional<Matrix4> {
                if (!luaTransform(self)) return std::nullopt;
                return self->getLocalMatrix(); },
            [](GameObject* self, Matrix4 localMatrix) { requireTransform(self).setLocalMatrix(localMatrix); })
        .addProperty("modelMatrix", [](const GameObject* self) -> std::optional<Matrix4> {
            if (!luaTransform(self)) return std::nullopt;
            return self->getModelMatrix(); })
        .addProperty("normalMatrix", [](const GameObject* self) -> std::optional<Matrix4> {
            if (!luaTransform(self)) return std::nullopt;
            return self->getNormalMatrix(); })
        .addFunction("updateTransform", &GameObject::updateTransform)
        // Unity's Audio Listener and Audio Reverb Zone (S104 R10): nil without one; add returns the one it has
        .addFunction("getAudioListener", [] (GameObject* self) -> AudioListenerComponent* {
            return self->getScene()->findComponent<AudioListenerComponent>(self->getEntity());
        })
        .addFunction("addAudioListener", [] (GameObject* self) -> AudioListenerComponent* {
            Scene* scene = self->getScene();
            if (!scene->findComponent<AudioListenerComponent>(self->getEntity())) scene->addComponent<AudioListenerComponent>(self->getEntity(), {});
            return scene->findComponent<AudioListenerComponent>(self->getEntity());
        })
        .addFunction("removeAudioListener", [] (GameObject* self) {
            Scene* scene = self->getScene();
            if (scene->findComponent<AudioListenerComponent>(self->getEntity())) scene->removeComponent<AudioListenerComponent>(self->getEntity());
        })
        .addFunction("getAudioReverbZone", [] (GameObject* self) -> AudioReverbZoneComponent* {
            return self->getScene()->findComponent<AudioReverbZoneComponent>(self->getEntity());
        })
        .addFunction("addAudioReverbZone", [] (GameObject* self) -> AudioReverbZoneComponent* {
            Scene* scene = self->getScene();
            if (!scene->findComponent<AudioReverbZoneComponent>(self->getEntity())) scene->addComponent<AudioReverbZoneComponent>(self->getEntity(), {});
            return scene->findComponent<AudioReverbZoneComponent>(self->getEntity());
        })
        .addFunction("removeAudioReverbZone", [] (GameObject* self) {
            Scene* scene = self->getScene();
            if (scene->findComponent<AudioReverbZoneComponent>(self->getEntity())) scene->removeComponent<AudioReverbZoneComponent>(self->getEntity());
        })
#if JASPERENGINE_SOUND_LAYER
        // the Ambience Zone (docs/specs/ambience-zones.md R25): nil without one; add returns the one it has
        .addFunction("getAmbienceZone", [] (GameObject* self) -> AmbienceZoneComponent* {
            return self->getScene()->findComponent<AmbienceZoneComponent>(self->getEntity());
        })
        .addFunction("addAmbienceZone", [] (GameObject* self) -> AmbienceZoneComponent* {
            Scene* scene = self->getScene();
            if (!scene->findComponent<AmbienceZoneComponent>(self->getEntity())) scene->addComponent<AmbienceZoneComponent>(self->getEntity(), {});
            return scene->findComponent<AmbienceZoneComponent>(self->getEntity());
        })
        .addFunction("removeAmbienceZone", [] (GameObject* self) {
            Scene* scene = self->getScene();
            if (scene->findComponent<AmbienceZoneComponent>(self->getEntity())) scene->removeComponent<AmbienceZoneComponent>(self->getEntity());
        })
#endif
#ifdef JASPERENGINE_PHYSICS_2D
        // the Mixer Snapshot action's component (S40 R24), nil without one
        .addFunction("getAudioSnapshotComponent", [] (GameObject* self) -> AudioSnapshotComponent* {
            return self->getScene()->findComponent<AudioSnapshotComponent>(self->getEntity());
        })
        .addFunction("getRigidbody2D", &GameObject::getRigidbody2D)
        .addFunction("removeRigidbody2D", &GameObject::removeRigidbody2D)
        .addFunction("getCharacterController2D", &GameObject::getCharacterController2D)
        .addFunction("removeCharacterController2D", &GameObject::removeCharacterController2D)
        // the Joint 2D of the GameObject, nil when it has none
        .addFunction("getJoint2D", +[](GameObject* self) -> std::optional<Joint2D> {
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity()) ||
                !scene->findComponent<Joint2DComponent>(self->getEntity())){
                return std::nullopt;
            }
            return Joint2D(scene, self->getEntity());
        })
        // a child joint GameObject with bodyA = this (Unity AddComponent<HingeJoint2D>())
        .addFunction("addJoint2D", +[](GameObject* self, Joint2DType type) -> Joint2D {
            Scene* scene = self->getScene();
            if ((int)type < (int)Joint2DType::DISTANCE || (int)type > (int)Joint2DType::MOTOR){
                throw std::runtime_error("GameObject:addJoint2D: the type is a Joint2DType (Joint2DType.WHEEL, ...)");
            }
            if (!scene || !scene->isEntityCreated(self->getEntity()) || !scene->findComponent<Rigidbody2DComponent>(self->getEntity())){
                throw std::runtime_error("GameObject:addJoint2D: \"" + (scene ? scene->getEntityName(self->getEntity()) : std::string("?")) +
                                         "\" has no Rigidbody 2D: give it one first (go:getRigidbody2D())");
            }
            return self->addJoint2D(type);
        })
        .addFunction("getJoints2D", &GameObject::getJoints2D)
#endif
#ifdef JASPERENGINE_PHYSICS_3D
        .addFunction("getRigidbody", &GameObject::getRigidbody)
        .addFunction("removeRigidbody", &GameObject::removeRigidbody)
        .addFunction("getCharacterController", &GameObject::getCharacterController)
        .addFunction("removeCharacterController", &GameObject::removeCharacterController)
        .addFunction("getBuoyancy", &GameObject::getBuoyancy)
        // the Joint 3D of the GameObject, nil when it has none
        .addFunction("getJoint3D", +[](GameObject* self) -> std::optional<Joint3D> {
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity()) ||
                !scene->findComponent<Joint3DComponent>(self->getEntity())){
                return std::nullopt;
            }
            return Joint3D(scene, self->getEntity());
        })
        // a child joint GameObject with bodyA = this (Unity AddComponent<HingeJoint>())
        .addFunction("addJoint3D", +[](GameObject* self, Joint3DType type) -> Joint3D {
            Scene* scene = self->getScene();
            if ((int)type < (int)Joint3DType::FIXED || (int)type > (int)Joint3DType::PULLEY){
                throw std::runtime_error("GameObject:addJoint3D: the type is a Joint3DType (Joint3DType.HINGE, ...)");
            }
            if (!scene || !scene->isEntityCreated(self->getEntity()) || !scene->findComponent<RigidbodyComponent>(self->getEntity())){
                throw std::runtime_error("GameObject:addJoint3D: \"" + (scene ? scene->getEntityName(self->getEntity()) : std::string("?")) +
                                         "\" has no Rigidbody: give it one first (go:getRigidbody())");
            }
            return self->addJoint3D(type);
        })
        .addFunction("getJoints3D", &GameObject::getJoints3D)
        // the Ragdoll of the GameObject, nil when it has none
        .addFunction("getRagdoll", +[](GameObject* self) -> std::optional<Ragdoll> {
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity()) ||
                !scene->findComponent<RagdollComponent>(self->getEntity())){
                return std::nullopt;
            }
            return Ragdoll(scene, self->getEntity());
        })
#endif
        .addFunction("getWaterVolume", &GameObject::getWaterVolume)
        .addFunction("getWaterExcluder", &GameObject::getWaterExcluder)
        .addFunction("getWaterWake", &GameObject::getWaterWake)
        .addFunction("getSpline", &GameObject::getSpline)
        .addFunction("getSplineExtrude", &GameObject::getSplineExtrude)
        .addFunction("getSplineInstantiate", &GameObject::getSplineInstantiate)
        .addFunction("getSplineAnimate", &GameObject::getSplineAnimate)
        .addFunction("getRay", &GameObject::getRay)
        // the Animation Player of the GameObject, nil when it has none (Unity's GetComponent)
        .addFunction("getAnimationPlayer", +[](GameObject* self) -> std::optional<AnimationPlayer> {
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity()) ||
                !scene->findComponent<AnimationPlayerComponent>(self->getEntity())){
                return std::nullopt;
            }
            return AnimationPlayer(scene, self->getEntity());
        })
        .addFunction("hasAnimationPlayer", +[](GameObject* self) -> bool {
            Scene* scene = self->getScene();
            return scene && scene->isEntityCreated(self->getEntity()) &&
                   scene->findComponent<AnimationPlayerComponent>(self->getEntity()) != nullptr;
        })
        // the Vertex Animator of the GameObject (baked .vat clips on the GPU), nil when it has none
        .addFunction("getVertexAnimator", +[](GameObject* self) -> std::optional<VertexAnimator> {
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity()) ||
                !scene->findComponent<VertexAnimatorComponent>(self->getEntity())){
                return std::nullopt;
            }
            return VertexAnimator(scene, self->getEntity());
        })
        .addFunction("hasVertexAnimator", +[](GameObject* self) -> bool {
            Scene* scene = self->getScene();
            return scene && scene->isEntityCreated(self->getEntity()) &&
                   scene->findComponent<VertexAnimatorComponent>(self->getEntity()) != nullptr;
        })
        // the Animator of the GameObject; without one its Animation Player (upstream's
        // getAnimator, an alias of getAnimationPlayer: players with layers keep working); nil when
        // it has neither (Animator(scene, entity) adds one)
        .addFunction("getAnimator", +[](GameObject* self, lua_State* L) -> luabridge::LuaRef {
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity())) return luabridge::LuaRef(L);
            if (scene->findComponent<AnimatorComponent>(self->getEntity())) return luabridge::LuaRef(L, Animator(scene, self->getEntity()));
            if (scene->findComponent<AnimationPlayerComponent>(self->getEntity())) return luabridge::LuaRef(L, AnimationPlayer(scene, self->getEntity()));
            return luabridge::LuaRef(L);
        })
        .addFunction("hasAnimator", +[](GameObject* self) -> bool {
            Scene* scene = self->getScene();
            return scene && scene->isEntityCreated(self->getEntity()) &&
                   scene->findComponent<AnimatorComponent>(self->getEntity()) != nullptr;
        })
        // the Trail Renderer of the GameObject, nil when it has none
        .addFunction("getTrailRenderer", +[](GameObject* self) -> std::optional<TrailRenderer> {
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity()) ||
                !scene->findComponent<TrailRendererComponent>(self->getEntity())){
                return std::nullopt;
            }
            return TrailRenderer(scene, self->getEntity());
        })
        .addFunction("hasTrailRenderer", +[](GameObject* self) -> bool {
            Scene* scene = self->getScene();
            return scene && scene->isEntityCreated(self->getEntity()) &&
                   scene->findComponent<TrailRendererComponent>(self->getEntity()) != nullptr;
        })
        // Unity's GetComponent<ParticleSystem>: the GameObject's Particle System, nil when it has
        // none (an old controller action whose target has one: that target's)
        .addFunction("getParticleSystem", +[](GameObject* self) -> std::optional<ParticleSystem> {
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity()))
                return std::nullopt;
            if (scene->findComponent<ParticleSystemComponent>(self->getEntity()))
                return ParticleSystem(scene, self->getEntity());
            const ActionComponent* action = scene->findComponent<ActionComponent>(self->getEntity());
            if (action && action->target != NULL_ENTITY && scene->isEntityCreated(action->target) &&
                scene->findComponent<ParticleSystemComponent>(action->target))
                return ParticleSystem(scene, action->target);
            return std::nullopt;
        })
        // Unity's GetComponentsInChildren<ParticleSystem>: its own and every one below it, in
        // hierarchy order (a 1-based table)
        .addFunction("getParticleSystemsInChildren", +[](GameObject* self, lua_State* L) -> luabridge::LuaRef {
            luabridge::LuaRef list = luabridge::newTable(L);
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity()))
                return list;
            int n = 0;
            auto add = [&](Entity e){
                if (scene->findComponent<ParticleSystemComponent>(e)) list[++n] = ParticleSystem(scene, e);
            };
            add(self->getEntity());
            auto transforms = scene->getComponentArray<Transform>();
            if (transforms->hasEntity(self->getEntity())){
                const size_t start = transforms->getIndex(self->getEntity());
                const size_t last = scene->findBranchLastIndex(self->getEntity());
                for (size_t i = start + 1; i <= last && i < transforms->size(); i++) add(transforms->getEntity(i));
            }
            return list;
        })
        // Unity's AddComponent<TrailRenderer>(): its Trail Renderer, added when it has none
        .addFunction("addTrailRenderer", +[](GameObject* self) -> std::optional<TrailRenderer> {
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity())){
                return std::nullopt;
            }
            return TrailRenderer::addTo(scene, self->getEntity());
        })
        // the Canvas Group of the GameObject, nil when it has none (Unity's GetComponent)
        .addFunction("getCanvasGroup", +[](GameObject* self) -> std::optional<CanvasGroup> {
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity()) ||
                !scene->findComponent<CanvasGroupComponent>(self->getEntity())){
                return std::nullopt;
            }
            return CanvasGroup(scene, self->getEntity());
        })
        .addFunction("hasCanvasGroup", +[](GameObject* self) -> bool {
            Scene* scene = self->getScene();
            return scene && scene->isEntityCreated(self->getEntity()) &&
                   scene->findComponent<CanvasGroupComponent>(self->getEntity()) != nullptr;
        })
        // adds one when the GameObject has none (Unity AddComponent<CanvasGroup>)
        .addFunction("addCanvasGroup", +[](GameObject* self) -> CanvasGroup {
            return CanvasGroup(self->getScene(), self->getEntity());
        })
        .addFunction("removeCanvasGroup", +[](GameObject* self) {
            Scene* scene = self->getScene();
            if (scene && scene->isEntityCreated(self->getEntity()) &&
                scene->findComponent<CanvasGroupComponent>(self->getEntity())){
                scene->removeComponent<CanvasGroupComponent>(self->getEntity());
            }
        })
        // the Camera Shaker of the GameObject (MilkShake's Shaker), nil when it has none
        .addFunction("getCameraShaker", +[](GameObject* self) -> std::optional<CameraShaker> {
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity()) ||
                !scene->findComponent<CameraShakerComponent>(self->getEntity())){
                return std::nullopt;
            }
            return CameraShaker(scene, self->getEntity());
        })
        .addFunction("hasCameraShaker", +[](GameObject* self) -> bool {
            Scene* scene = self->getScene();
            return scene && scene->isEntityCreated(self->getEntity()) &&
                   scene->findComponent<CameraShakerComponent>(self->getEntity()) != nullptr;
        })
        // the Camera Follow of the GameObject, nil when it has none
        .addFunction("getCameraFollow", +[](GameObject* self) -> std::optional<CameraFollow> {
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity()) ||
                !scene->findComponent<CameraFollowComponent>(self->getEntity())){
                return std::nullopt;
            }
            return CameraFollow(scene, self->getEntity());
        })
        .addFunction("hasCameraFollow", +[](GameObject* self) -> bool {
            Scene* scene = self->getScene();
            return scene && scene->isEntityCreated(self->getEntity()) &&
                   scene->findComponent<CameraFollowComponent>(self->getEntity()) != nullptr;
        })
        // the Video Player of the GameObject, nil when it has none (Unity's GetComponent<VideoPlayer>)
        .addFunction("getVideoPlayer", +[](GameObject* self) -> std::optional<VideoPlayer> {
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity()) ||
                !scene->findComponent<VideoPlayerComponent>(self->getEntity())){
                return std::nullopt;
            }
            return VideoPlayer(scene, self->getEntity());
        })
        .addFunction("hasVideoPlayer", +[](GameObject* self) -> bool {
            Scene* scene = self->getScene();
            return scene && scene->isEntityCreated(self->getEntity()) &&
                   scene->findComponent<VideoPlayerComponent>(self->getEntity()) != nullptr;
        })
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Camera, GameObject>("Camera")
        .addConstructor(sceneconstructors::ofScene<Camera>(), sceneconstructors::ofEntity<Camera>())
        .addProperty("enabled", &Camera::isEnabled, &Camera::setEnabled)
        .addProperty("rendering", &Camera::isRendering)
        // its Pixel Perfect Camera, nil without one (S41)
        .addFunction("getPixelPerfectCamera", +[](Camera* self) -> std::optional<PixelPerfectCamera> {
            Scene* scene = self->getScene();
            if (!scene || !scene->isEntityCreated(self->getEntity()) ||
                !scene->findComponent<PixelPerfectCameraComponent>(self->getEntity())){
                return std::nullopt;
            }
            return PixelPerfectCamera(scene, self->getEntity());
        })
        .addFunction("activate", &Camera::activate)
        .addFunction("setOrtho", &Camera::setOrtho)
        .addFunction("setPerspective", &Camera::setPerspective)
        .addProperty("autoResize",  &Camera::isAutoResize, &Camera::setAutoResize)
        // Unity's orthographic Size: half the view's height, the width follows the aspect (0 off)
        .addProperty("orthographicSize",  &Camera::getOrthographicSize, &Camera::setOrthographicSize)
        .addProperty("nearClip",  &Camera::getNearClip, &Camera::setNearClip)
        .addProperty("farClip",  &Camera::getFarClip, &Camera::setFarClip)
        .addProperty("leftClip",  &Camera::getLeftClip, &Camera::setLeftClip)
        .addProperty("rightClip",  &Camera::getRightClip, &Camera::setRightClip)
        .addProperty("bottomClip",  &Camera::getBottomClip, &Camera::setBottomClip)
        .addProperty("topClip",  &Camera::getTopClip, &Camera::setTopClip)
        .addProperty("aspect",  &Camera::getAspect, &Camera::setAspect)
        .addProperty("yfov",  &Camera::getYFov, &Camera::setYFov)
        .addProperty("type",  &Camera::getType, &Camera::setType)
        .addFunction("setType", &Camera::setType)
        .addProperty("target",  &Camera::getTarget, (void(Camera::*)(Vector3))&Camera::setTarget)
        .addFunction("setTarget", (void(Camera::*)(const float, const float, const float))&Camera::setTarget)
        .addFunction("disableTarget", &Camera::disableTarget)
        .addFunction("isUsingTarget", &Camera::isUsingTarget)
        .addProperty("useTarget", &Camera::isUsingTarget, &Camera::setUseTarget)
        .addProperty("up",  &Camera::getUp, (void(Camera::*)(Vector3))&Camera::setUp)
        .addFunction("setUp", (void(Camera::*)(const float, const float, const float))&Camera::setUp)
        .addFunction("getUp", &Camera::getUp)
        // the local +Z axis: it points BACK, out of the view
        .addFunction("getDirection", &Camera::getDirection)
        .addFunction("getRight", &Camera::getRight)
        .addFunction("getWorldTarget", &Camera::getWorldTarget)
        // the view's +Z axis in the world: it points BACK, towards the eye; the view direction is getWorldForward()
        .addFunction("getWorldDirection", &Camera::getWorldDirection)
        // the way the camera looks (Unity's transform.forward): -getWorldDirection()
        .addFunction("getWorldForward", &Camera::getWorldForward)
        .addFunction("getWorldUp", &Camera::getWorldUp)
        .addFunction("getWorldRight", &Camera::getWorldRight)
        .addFunction("getViewMatrix", &Camera::getViewMatrix)
        .addFunction("getProjectionMatrix", &Camera::getProjectionMatrix)
        .addFunction("getViewProjectionMatrix", &Camera::getViewProjectionMatrix)
        .addFunction("rotateView", &Camera::rotateView)
        .addFunction("rotatePosition", &Camera::rotatePosition)
        .addFunction("elevateView", &Camera::elevateView)
        .addFunction("elevatePosition", &Camera::elevatePosition)
        .addFunction("walkForward", &Camera::walkForward)
        .addFunction("zoom", &Camera::zoom)
        .addFunction("slide", &Camera::slide)
        .addFunction("slideForward", &Camera::slideForward)
        .addFunction("slideUp", &Camera::slideUp)
        .addProperty("renderToTexture", &Camera::isRenderToTexture, &Camera::setRenderToTexture)
        // a render-to-texture camera's Update Mode (CameraUpdateMode.*), its Interval in seconds,
        // Render Shadows, and render(): renders it next frame whatever the mode
        .addProperty("updateMode", &Camera::getUpdateMode, &Camera::setUpdateMode)
        .addProperty("updateInterval", &Camera::getUpdateInterval, &Camera::setUpdateInterval)
        .addProperty("renderShadows", &Camera::isRenderShadows, &Camera::setRenderShadows)
        .addFunction("render", &Camera::render)
        .addFunction("getFramebuffer", &Camera::getFramebuffer)
        .addFunction("setFramebufferSize", &Camera::setFramebufferSize)
        .addFunction("setFramebufferFilter", &Camera::setFramebufferFilter)
        .addProperty("transparentSort", &Camera::isTransparentSort, &Camera::setTransparentSort)
        .addProperty("transparencyMode", &Camera::getTransparencyMode, &Camera::setTransparencyMode)
        .addProperty("oitWeightScale", &Camera::getOitWeightScale, &Camera::setOitWeightScale)
        .addProperty("depthTest", &Camera::isDepthTest, &Camera::setDepthTest)
        .addProperty("cullingMask", &getLuaCullingMask<Camera>, &setLuaCullingMask<Camera>)
        .addFunction("screenToRay", &Camera::screenToRay)
        .addFunction("worldToScreenPoint", &Camera::worldToScreenPoint)
        .addFunction("screenToWorldPoint", &Camera::screenToWorldPoint)
        .addFunction("getDistanceFromTarget", &Camera::getDistanceFromTarget)
        .addFunction("updateCamera", &Camera::updateCamera)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("CameraUpdateMode")
        .addVariable("EVERY_FRAME", CameraUpdateMode::EVERY_FRAME)
        .addVariable("WHEN_VISIBLE", CameraUpdateMode::WHEN_VISIBLE)
        .addVariable("INTERVAL", CameraUpdateMode::INTERVAL)
        .addVariable("VIA_SCRIPTING", CameraUpdateMode::VIA_SCRIPTING)
        .endNamespace();


    luabridge::getGlobalNamespace(L)
        .deriveClass<Light, GameObject>("Light")
        .addConstructor(sceneconstructors::ofScene<Light>(), sceneconstructors::ofEntity<Light>())
        .addProperty("enabled", &Light::isEnabled, &Light::setEnabled)
        .addProperty("cullingMask", &getLuaCullingMask<Light>, &setLuaCullingMask<Light>)
        .addProperty("shading", &Light::getShading, &Light::setShading)
        .addProperty("volumetricIntensity", &Light::getVolumetricIntensity, &Light::setVolumetricIntensity)
        .addProperty("type", &Light::getType, &Light::setType)
        .addFunction("setType", &Light::setType)
        .addProperty("direction", &Light::getDirection, (void(Light::*)(Vector3))&Light::setDirection)
        .addProperty("worldDirection", &Light::getWorldDirection)
        .addFunction("setDirection", (void(Light::*)(const float, const float, const float))&Light::setDirection)
        .addProperty("color", &Light::getColor, (void(Light::*)(Vector3))&Light::setColor)
        .addFunction("setColor", (void(Light::*)(const float, const float, const float))&Light::setColor)
        .addProperty("range", &Light::getRange, &Light::setRange)
        .addFunction("setRange", &Light::setRange)
        .addProperty("intensity", &Light::getIntensity, &Light::setIntensity)
        .addFunction("setIntensity", &Light::setIntensity)
        // photometric units and colour temperature; the property sets the unit alone,
        // light:setIntensityUnit(unit, true) keeps the light as bright
        .addProperty("intensityUnit", &Light::getIntensityUnit, (void(Light::*)(LightUnit))&Light::setIntensityUnit)
        .addFunction("setIntensityUnit",
            luabridge::overload<LightUnit>((void(Light::*)(LightUnit))&Light::setIntensityUnit),
            luabridge::overload<LightUnit, bool>((void(Light::*)(LightUnit, bool))&Light::setIntensityUnit))
        .addProperty("useColorTemperature", &Light::isUseColorTemperature, &Light::setUseColorTemperature)
        .addProperty("colorTemperature", &Light::getColorTemperature, &Light::setColorTemperature)
        .addFunction("setConeAngle", &Light::setConeAngle)
        .addProperty("innerConeAngle", &Light::getInnerConeAngle, &Light::setInnerConeAngle)
        .addFunction("setInnerConeAngle", &Light::setInnerConeAngle)
        .addProperty("outerConeAngle", &Light::getOuterConeAngle, &Light::setOuterConeAngle)
        .addFunction("setOuterConeAngle", &Light::setOuterConeAngle)
        // an Area Light's shape and size, a spot or point light's IES Profile (S99)
        .addProperty("areaShape", &Light::getAreaShape, &Light::setAreaShape)
        .addProperty("areaWidth", &Light::getAreaWidth, &Light::setAreaWidth)
        .addProperty("areaHeight", &Light::getAreaHeight, &Light::setAreaHeight)
        .addProperty("areaRadius", &Light::getAreaRadius, &Light::setAreaRadius)
        .addProperty("iesProfile", &Light::getIesProfile, &Light::setIesProfile)
        .addProperty("spotMask", &Light::getSpotMask)
        .addFunction("setSpotMask",
            luabridge::overload<const std::string&>(&Light::setSpotMask),
            luabridge::overload<const std::string&, TextureData>(&Light::setSpotMask))
        .addFunction("clearSpotMask", &Light::clearSpotMask)
        .addProperty("shadows", &Light::isShadows, &Light::setShadows)
        .addFunction("setShadows", &Light::setShadows)
        .addFunction("setShadowCameraNearFar", &Light::setShadowCameraNearFar)
        .addProperty("cameraNear", &Light::getCameraNear, &Light::setCameraNear)
        .addFunction("setCameraNear", &Light::setCameraNear)
        .addProperty("cameraFar", &Light::getCameraFar, &Light::setCameraFar)
        .addFunction("setCameraFar", &Light::setCameraFar)
        .addProperty("automaticShadowCamera", &Light::isAutomaticShadowCamera, &Light::setAutomaticShadowCamera)
        .addProperty("numCascades", &Light::getNumCascades, &Light::setNumCascades)
        .addFunction("setNumCascades", &Light::setNumCascades)
        .addProperty("shadowType", &Light::getShadowType, &Light::setShadowType)
        .addProperty("shadowStrength", &Light::getShadowStrength, &Light::setShadowStrength)
        .addProperty("shadowBias", &Light::getBias, &Light::setBias)
        .addProperty("shadowNormalBias", &Light::getShadowNormalBias, &Light::setShadowNormalBias)
        .addProperty("shadowResolution", &Light::getShadowMapSize, &Light::setShadowMapSize)
        .addProperty("cascadeSplitMode", &Light::getCascadeSplitMode, &Light::setCascadeSplitMode)
        .addProperty("cascadeSplits", &Light::getCascadeSplits, &Light::setCascadeSplits)
        .addProperty("shadowDistance", &Light::getShadowDistance, &Light::setShadowDistance)
        .addProperty("shadowAngularDiameter", &Light::getShadowAngularDiameter, &Light::setShadowAngularDiameter)
        .addProperty("shadowSourceRadius", &Light::getShadowSourceRadius, &Light::setShadowSourceRadius)
        .addProperty("shadowUpdateMode", &Light::getShadowUpdateMode, &Light::setShadowUpdateMode)
        .addFunction("requestShadowUpdate", &Light::requestShadowUpdate)
        .addProperty("contactShadows", &Light::isContactShadows, &Light::setContactShadows)
        .addProperty("contactShadowLength", &Light::getContactShadowLength, &Light::setContactShadowLength)
        .addProperty("contactShadowThickness", &Light::getContactShadowThickness, &Light::setContactShadowThickness)
        .addProperty("contactShadowSampleCount", &Light::getContactShadowSampleCount, &Light::setContactShadowSampleCount)
        // baked dynamic lighting (docs/specs/S105-baked-dynamic-lighting.md R79): Mode, the
        // effect (effectValue: this frame's multiplier), the pattern and bounce light
        .addProperty("bakeMode", &Light::getBakeMode, &Light::setBakeMode)
        .addProperty("effect", &Light::getEffect, &Light::setEffect)
        .addProperty("effectSpeed", &Light::getEffectSpeed, &Light::setEffectSpeed)
        .addProperty("effectMinimum", &Light::getEffectMinimum, &Light::setEffectMinimum)
        .addProperty("effectPhase", &Light::getEffectPhase, &Light::setEffectPhase)
        .addProperty("effectRate", &Light::getEffectRate, &Light::setEffectRate)
        .addProperty("effectSeed", &Light::getEffectSeed, &Light::setEffectSeed)
        .addProperty("effectValue", &Light::getEffectValue)
        .addProperty("bakeState", &Light::getBakeState)
        .addProperty("pattern", &Light::getPattern, &Light::setPattern)
        .addProperty("patternSpeed", &Light::getPatternSpeed, &Light::setPatternSpeed)
        .addProperty("patternFrequency", &Light::getPatternFrequency, &Light::setPatternFrequency)
        .addProperty("patternPhase", &Light::getPatternPhase, &Light::setPatternPhase)
        .addProperty("rotorCenter", &Light::getRotorCenter, &Light::setRotorCenter)
        .addProperty("discoVerticalSpeed", &Light::getDiscoVerticalSpeed, &Light::setDiscoVerticalSpeed)
        .addProperty("shimmerScale", &Light::getShimmerScale, &Light::setShimmerScale)
        .addProperty("shimmerMinimum", &Light::getShimmerMinimum, &Light::setShimmerMinimum)
        .addProperty("bakeBounce", &Light::isBakeBounce)
        .addProperty("indirectMultiplier", &Light::getIndirectMultiplier, &Light::setIndirectMultiplier)
        .addProperty("bounceTint", &Light::getBounceTint, &Light::setBounceTint)
        .addFunction("applyPreset", &Light::applyPreset)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Light2D, GameObject>("Light2D")
        .addConstructor(sceneconstructors::ofScene<Light2D>(), sceneconstructors::ofEntity<Light2D>())
        .addProperty("enabled", &Light2D::isEnabled, &Light2D::setEnabled)
        .addProperty("color", &Light2D::getColor, (void(Light2D::*)(Vector3))&Light2D::setColor)
        .addFunction("setColor", (void(Light2D::*)(const float, const float, const float))&Light2D::setColor)
        .addProperty("intensity", &Light2D::getIntensity, &Light2D::setIntensity)
        .addFunction("setIntensity", &Light2D::setIntensity)
        .addProperty("range", &Light2D::getRange, &Light2D::setRange)
        .addFunction("setRange", &Light2D::setRange)
        .addProperty("falloff", &Light2D::getFalloff, &Light2D::setFalloff)
        .addFunction("setFalloff", &Light2D::setFalloff)
        // the virtual height above the 2D plane that normal maps answer (0: they are ignored);
        // Light2D(scene) starts at 64, Light2D(scene, entity) keeps the stored value
        .addProperty("height", &Light2D::getHeight, &Light2D::setHeight)
        .addFunction("setHeight", &Light2D::setHeight)
        .addProperty("shadows", &Light2D::isShadows, &Light2D::setShadows)
        .addFunction("setShadows", &Light2D::setShadows)
        .addProperty("shadowBias", &Light2D::getShadowBias, &Light2D::setShadowBias)
        .addProperty("shadowSoftness", &Light2D::getShadowSoftness, &Light2D::setShadowSoftness)
        .addProperty("mapResolution", &Light2D::getMapResolution, &Light2D::setMapResolution)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("ShadowCaster2DShape")
        .addVariable("AUTO_QUAD", ShadowCaster2DShape::AUTO_QUAD)
        .addVariable("POLYGON", ShadowCaster2DShape::POLYGON)
        .endNamespace();

    // S57's capsule shadows
    luabridge::getGlobalNamespace(L)
        .deriveClass<CapsuleShadowCaster, GameObject>("CapsuleShadowCaster")
        .addConstructor(sceneconstructors::ofScene<CapsuleShadowCaster>(), sceneconstructors::ofEntity<CapsuleShadowCaster>())
        .addProperty("enabled", &CapsuleShadowCaster::isEnabled, &CapsuleShadowCaster::setEnabled)
        .addProperty("castShadows", &CapsuleShadowCaster::getCastShadows, &CapsuleShadowCaster::setCastShadows)
        .addProperty("capsuleCount", &CapsuleShadowCaster::getCapsuleCount)
        .addFunction("addCapsule", &CapsuleShadowCaster::addCapsule)
        .addFunction("removeCapsule", &CapsuleShadowCaster::removeCapsule)
        .addFunction("clearCapsules", &CapsuleShadowCaster::clearCapsules)
        .addFunction("getCapsuleBone", &CapsuleShadowCaster::getCapsuleBone)
        .addFunction("setCapsuleBone", &CapsuleShadowCaster::setCapsuleBone)
        .addFunction("getCapsuleRadius", &CapsuleShadowCaster::getCapsuleRadius)
        .addFunction("setCapsuleRadius", &CapsuleShadowCaster::setCapsuleRadius)
        .addFunction("getCapsuleLength", &CapsuleShadowCaster::getCapsuleLength)
        .addFunction("setCapsuleLength", &CapsuleShadowCaster::setCapsuleLength)
        .addFunction("getCapsuleOffset", &CapsuleShadowCaster::getCapsuleOffset)
        .addFunction("setCapsuleOffset", &CapsuleShadowCaster::setCapsuleOffset)
        .addFunction("getCapsuleDirection", &CapsuleShadowCaster::getCapsuleDirection)
        .addFunction("setCapsuleDirection", &CapsuleShadowCaster::setCapsuleDirection)
        .addFunction("fitToSkeleton", &CapsuleShadowCaster::fitToSkeleton)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<ShadowCaster2D, GameObject>("ShadowCaster2D")
        .addConstructor(sceneconstructors::ofScene<ShadowCaster2D>(), sceneconstructors::ofEntity<ShadowCaster2D>())
        .addProperty("shape", &ShadowCaster2D::getShape, &ShadowCaster2D::setShape)
        .addFunction("addVertex", (void(ShadowCaster2D::*)(float, float))&ShadowCaster2D::addVertex)
        .addFunction("clearVertices", &ShadowCaster2D::clearVertices)
        .addFunction("getVertexCount", &ShadowCaster2D::getVertexCount)
        .addProperty("closed", &ShadowCaster2D::isClosed, &ShadowCaster2D::setClosed)
        .addProperty("enabled", &ShadowCaster2D::isEnabled, &ShadowCaster2D::setEnabled)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("ReflectionProbeMode")
        .addVariable("STATIC", ReflectionProbeMode::STATIC)
        .addVariable("DYNAMIC", ReflectionProbeMode::DYNAMIC)
        .addVariable("BAKED", ReflectionProbeMode::BAKED)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("ReflectionProbeUpdateMode")
        .addVariable("ON_LOAD", ReflectionProbeUpdateMode::ON_LOAD)
        .addVariable("ON_MOVE", ReflectionProbeUpdateMode::ON_MOVE)
        .addVariable("INTERVAL", ReflectionProbeUpdateMode::INTERVAL)
        .addVariable("MANUAL", ReflectionProbeUpdateMode::MANUAL)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .deriveClass<ReflectionProbe, GameObject>("ReflectionProbe")
        .addConstructor(sceneconstructors::ofScene<ReflectionProbe>(), sceneconstructors::ofEntity<ReflectionProbe>())
        .addProperty("mode", &ReflectionProbe::getMode, &ReflectionProbe::setMode)
        .addProperty("updateMode", &ReflectionProbe::getUpdateMode, &ReflectionProbe::setUpdateMode)
        .addProperty("boxOffset", &ReflectionProbe::getBoxOffset, (void(ReflectionProbe::*)(Vector3))&ReflectionProbe::setBoxOffset)
        .addFunction("setBoxOffset", (void(ReflectionProbe::*)(const float, const float, const float))&ReflectionProbe::setBoxOffset)
        .addProperty("boxSize", &ReflectionProbe::getBoxSize, (void(ReflectionProbe::*)(Vector3))&ReflectionProbe::setBoxSize)
        .addFunction("setBoxSize", (void(ReflectionProbe::*)(const float, const float, const float))&ReflectionProbe::setBoxSize)
        .addProperty("blendDistance", &ReflectionProbe::getBlendDistance, &ReflectionProbe::setBlendDistance)
        .addProperty("intensity", &ReflectionProbe::getIntensity, &ReflectionProbe::setIntensity)
        .addProperty("priority", &ReflectionProbe::getPriority, &ReflectionProbe::setPriority)
        .addProperty("resolution", &ReflectionProbe::getResolution, &ReflectionProbe::setResolution)
        .addFunction("setClipPlanes", &ReflectionProbe::setClipPlanes)
        .addProperty("nearClip", &ReflectionProbe::getNearClip, &ReflectionProbe::setNearClip)
        .addProperty("farClip", &ReflectionProbe::getFarClip, &ReflectionProbe::setFarClip)
        .addProperty("updateInterval", &ReflectionProbe::getUpdateInterval, &ReflectionProbe::setUpdateInterval)
        .addProperty("includeSky", &ReflectionProbe::isIncludeSky, &ReflectionProbe::setIncludeSky)
        .addProperty("cullingMask", &getLuaCullingMask<ReflectionProbe>, &setLuaCullingMask<ReflectionProbe>)
        .addFunction("setTextures", &ReflectionProbe::setTextures)
        .addFunction("setTexture", &ReflectionProbe::setTexture)
        .addFunction("refresh", &ReflectionProbe::refresh)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginNamespace("FluidOutput")
        .addVariable("SCREEN", FluidOutput::SCREEN)
        .addVariable("MATERIAL", FluidOutput::MATERIAL)
        .addVariable("TEXTURE", FluidOutput::TEXTURE)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginClass<FluidStats>("FluidStats")
        .addProperty("steps", &FluidStats::steps)
        .addProperty("time", &FluidStats::time)
        .addProperty("splats", &FluidStats::splats)
        .addProperty("simWidth", &FluidStats::simWidth)
        .addProperty("simHeight", &FluidStats::simHeight)
        .addProperty("dyeWidth", &FluidStats::dyeWidth)
        .addProperty("dyeHeight", &FluidStats::dyeHeight)
        .addProperty("gpuBytes", &FluidStats::gpuBytes)
        .addProperty("passesLastFrame", &FluidStats::passesLastFrame)
        .addProperty("seed", &FluidStats::seed)
        .addProperty("shadingActive", &FluidStats::shadingActive)
        .addProperty("bloomActive", &FluidStats::bloomActive)
        .addProperty("sunraysActive", &FluidStats::sunraysActive)
        .addProperty("manualFiltering", &FluidStats::manualFiltering)
        .addProperty("compactFormats", &FluidStats::compactFormats)
        .addProperty("outputWidth", &FluidStats::outputWidth)
        .addProperty("outputHeight", &FluidStats::outputHeight)
        .addProperty("targetFailures", &FluidStats::targetFailures)
        .addProperty("drawn", &FluidStats::drawn)
        .endClass();

    // Pavel Dobryakov's WebGL fluid on a GameObject (GameObject > Effects > Fluid Simulation)
    luabridge::getGlobalNamespace(L)
        .deriveClass<FluidSimulation, GameObject>("FluidSimulation")
        .addConstructor(sceneconstructors::ofScene<FluidSimulation>(), sceneconstructors::ofEntity<FluidSimulation>())
        .addProperty("enabled", &FluidSimulation::isEnabled, &FluidSimulation::setEnabled)
        .addProperty("output", &FluidSimulation::getOutput, &FluidSimulation::setOutput)
        .addProperty("interactive", &FluidSimulation::isInteractive, &FluidSimulation::setInteractive)
        .addProperty("aspectRatio", &FluidSimulation::getAspectRatio, &FluidSimulation::setAspectRatio)
        .addProperty("simResolution", &FluidSimulation::getSimResolution, &FluidSimulation::setSimResolution)
        .addProperty("dyeResolution", &FluidSimulation::getDyeResolution, &FluidSimulation::setDyeResolution)
        .addProperty("densityDissipation", &FluidSimulation::getDensityDissipation, &FluidSimulation::setDensityDissipation)
        .addProperty("velocityDissipation", &FluidSimulation::getVelocityDissipation, &FluidSimulation::setVelocityDissipation)
        .addProperty("pressure", &FluidSimulation::getPressure, &FluidSimulation::setPressure)
        .addProperty("pressureIterations", &FluidSimulation::getPressureIterations, &FluidSimulation::setPressureIterations)
        .addProperty("curl", &FluidSimulation::getCurl, &FluidSimulation::setCurl)
        .addProperty("gradientScale", &FluidSimulation::getGradientScale, &FluidSimulation::setGradientScale)
        .addProperty("simulationRate", &FluidSimulation::getSimulationRate, &FluidSimulation::setSimulationRate)
        .addProperty("maxSubsteps", &FluidSimulation::getMaxSubsteps, &FluidSimulation::setMaxSubsteps)
        .addProperty("timeScale", &FluidSimulation::getTimeScale, &FluidSimulation::setTimeScale)
        .addProperty("paused", &FluidSimulation::isPaused, &FluidSimulation::setPaused)
        .addProperty("splatRadius", &FluidSimulation::getSplatRadius, &FluidSimulation::setSplatRadius)
        .addProperty("splatForce", &FluidSimulation::getSplatForce, &FluidSimulation::setSplatForce)
        .addProperty("colorful", &FluidSimulation::isColorful, &FluidSimulation::setColorful)
        .addProperty("colorUpdateSpeed", &FluidSimulation::getColorUpdateSpeed, &FluidSimulation::setColorUpdateSpeed)
        .addProperty("splatsOnStart", &FluidSimulation::isSplatsOnStart, &FluidSimulation::setSplatsOnStart)
        .addProperty("randomSplatCount", &FluidSimulation::getRandomSplatCount, &FluidSimulation::setRandomSplatCount)
        .addProperty("seed", &FluidSimulation::getSeed, &FluidSimulation::setSeed)
        .addProperty("shading", &FluidSimulation::isShading, &FluidSimulation::setShading)
        .addProperty("backColor", &FluidSimulation::getBackColor, (void(FluidSimulation::*)(Vector3))&FluidSimulation::setBackColor)
        .addFunction("setBackColor", (void(FluidSimulation::*)(const float, const float, const float))&FluidSimulation::setBackColor)
        .addProperty("transparent", &FluidSimulation::isTransparent, &FluidSimulation::setTransparent)
        .addProperty("bloom", &FluidSimulation::isBloom, &FluidSimulation::setBloom)
        .addProperty("bloomIterations", &FluidSimulation::getBloomIterations, &FluidSimulation::setBloomIterations)
        .addProperty("bloomResolution", &FluidSimulation::getBloomResolution, &FluidSimulation::setBloomResolution)
        .addProperty("bloomIntensity", &FluidSimulation::getBloomIntensity, &FluidSimulation::setBloomIntensity)
        .addProperty("bloomThreshold", &FluidSimulation::getBloomThreshold, &FluidSimulation::setBloomThreshold)
        .addProperty("bloomSoftKnee", &FluidSimulation::getBloomSoftKnee, &FluidSimulation::setBloomSoftKnee)
        .addProperty("sunrays", &FluidSimulation::isSunrays, &FluidSimulation::setSunrays)
        .addProperty("sunraysResolution", &FluidSimulation::getSunraysResolution, &FluidSimulation::setSunraysResolution)
        .addProperty("sunraysWeight", &FluidSimulation::getSunraysWeight, &FluidSimulation::setSunraysWeight)
        // splat(x, y, dx, dy, r, g, b) or splat(position, velocity, color[, radius])
        .addFunction("splat",
            luabridge::overload<const float, const float, const float, const float, const float, const float, const float>(&FluidSimulation::splat),
            luabridge::overload<Vector2, Vector2, Vector3, float>(&FluidSimulation::splat),
            luabridge::overload<FluidSimulation*, Vector2, Vector2, Vector3>(+[](FluidSimulation* self, Vector2 position, Vector2 velocity, Vector3 color){
                self->splat(position, velocity, color);
            }))
        .addFunction("randomSplats",
            luabridge::overload<unsigned int>(&FluidSimulation::randomSplats),
            luabridge::overload<FluidSimulation*>(+[](FluidSimulation* self){ self->randomSplats(); }))
        .addFunction("reset", &FluidSimulation::reset)
        .addFunction("step",
            luabridge::overload<int>(&FluidSimulation::step),
            luabridge::overload<FluidSimulation*>(+[](FluidSimulation* self){ self->step(); }))
        .addFunction("applyPreset", &FluidSimulation::applyPreset)
        .addFunction("getPreset", &FluidSimulation::getPreset)
        .addProperty("preset", &FluidSimulation::getPreset)
        .addStaticFunction("getPresetIds", &FluidSimulation::getPresetIds)
        // the output texture (a copy of the handle: it shows the fluid while the entity lives)
        .addFunction("getTexture", +[](const FluidSimulation* self) -> Texture { return self->getTexture(); })
        .addFunction("getStats", &FluidSimulation::getStats)
        .addFunction("getFluidSimulationComponent", (FluidSimulationComponent&(FluidSimulation::*)() const)&FluidSimulation::getComponent)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<LocalVolumetricFog, GameObject>("LocalVolumetricFog")
        .addConstructor(sceneconstructors::ofScene<LocalVolumetricFog>(), sceneconstructors::ofEntity<LocalVolumetricFog>())
        .addProperty("shape", &LocalVolumetricFog::getShape, &LocalVolumetricFog::setShape)
        .addProperty("size", &LocalVolumetricFog::getSize, (void(LocalVolumetricFog::*)(Vector3))&LocalVolumetricFog::setSize)
        .addFunction("setSize", (void(LocalVolumetricFog::*)(const float, const float, const float))&LocalVolumetricFog::setSize)
        .addProperty("attenuationDistance", &LocalVolumetricFog::getAttenuationDistance, &LocalVolumetricFog::setAttenuationDistance)
        .addProperty("albedo", &LocalVolumetricFog::getAlbedo, (void(LocalVolumetricFog::*)(Vector3))&LocalVolumetricFog::setAlbedo)
        .addFunction("setAlbedo", (void(LocalVolumetricFog::*)(const float, const float, const float))&LocalVolumetricFog::setAlbedo)
        .addProperty("blendDistance", &LocalVolumetricFog::getBlendDistance, &LocalVolumetricFog::setBlendDistance)
        .addProperty("falloff", &LocalVolumetricFog::getFalloff, &LocalVolumetricFog::setFalloff)
        .addProperty("noiseIntensity", &LocalVolumetricFog::getNoiseIntensity, &LocalVolumetricFog::setNoiseIntensity)
        .addProperty("noiseScale", &LocalVolumetricFog::getNoiseScale, &LocalVolumetricFog::setNoiseScale)
        .addProperty("scrollSpeed", &LocalVolumetricFog::getScrollSpeed, (void(LocalVolumetricFog::*)(Vector3))&LocalVolumetricFog::setScrollSpeed)
        .addFunction("setScrollSpeed", (void(LocalVolumetricFog::*)(const float, const float, const float))&LocalVolumetricFog::setScrollSpeed)
        .endClass();

    registerGameObjectMeshClasses(L);
    registerGameObjectUiClasses(L);
    registerGameObjectAnimationClasses(L);
    registerGameObjectPhysicsClasses(L);
#endif //DISABLE_LUA_BINDINGS
}
