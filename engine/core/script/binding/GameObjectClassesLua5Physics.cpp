// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Lua classes of character controllers, rigidbodies, joints, ragdolls and contacts:
// LuaBinding::registerGameObjectPhysicsClasses, a part of registerGameObjectClasses (GameObjectClassesLua.cpp)

#include "GameObjectClassesLua.h"

using namespace jasperengine;

// The contact callbacks' values (physics-contacts): what they name may be gone since (nil then)
namespace {

    template<typename Ref>
    std::optional<GameObject> luaColliderGameObject(const Ref& ref){
        return ref.hasGameObject() ? std::optional<GameObject>(ref.getGameObject()) : std::nullopt;
    }

    template<typename Ref>
    std::optional<GameObject> luaColliderReceiver(const Ref& ref){
        const Entity receiver = ref.getReceiver();
        return receiver != NULL_ENTITY ? std::optional<GameObject>(GameObject(ref.scene, receiver)) : std::nullopt;
    }

    // a new 1-based table of the contact points
    template<typename CollisionT>
    luabridge::LuaRef luaContactsTable(const CollisionT* self, lua_State* L){
        luabridge::LuaRef table = luabridge::newTable(L);
        for (size_t i = 0; i < self->contacts.size(); i++){
            table[(int)i + 1] = self->contacts[i];
        }
        return table;
    }

    // getContact(i): 0-based, an error out of range (Unity throws)
    template<typename CollisionT>
    int luaGetContact(lua_State* L){
        auto self = luabridge::get<const CollisionT*>(L, 1);
        if (!self || !self.value()){
            return luaL_error(L, "getContact: call it on a collision (collision:getContact(i))");
        }
        const lua_Integer index = luaL_checkinteger(L, 2);
        const CollisionT* collision = self.value();
        if (index < 0 || (size_t)index >= collision->contacts.size()){
            return luaL_error(L, "getContact(%d): index out of range, the collision has %d contacts (0-based)", (int)index, (int)collision->contacts.size());
        }
        if (!luabridge::push(L, collision->contacts[(size_t)index])){
            lua_pushnil(L);
        }
        return 1;
    }

}

namespace {

[[maybe_unused]] static int luaPushXY(lua_State* L, const Vector2& value){
    lua_pushnumber(L, value.x);
    lua_pushnumber(L, value.y);
    return 2;
}

#ifdef JASPERENGINE_PHYSICS_3D
// CharacterController:move / moveKinematic(motion) -> CollisionFlags, and the part of motion it
// did not make (Vector3: what blocked it)
template<int (CharacterController::*mover)(const Vector3&, Vector3*)>
static int luaCharacterMove(lua_State* L){
    CharacterController* self = gameobjectlua::luaNumericSelf<CharacterController>(L);
    const auto motion = luabridge::Stack<Vector3>::get(L, 2);
    if (!motion){
        luaL_error(L, "expected a Vector3 motion");
    }
    Vector3 remaining;
    const int flags = (self->*mover)(*motion, &remaining);
    lua_pushinteger(L, flags);
    (void)luabridge::Stack<Vector3>::push(L, remaining);
    return 2;
}
#endif

#ifdef JASPERENGINE_PHYSICS_3D
// Rigidbody:getAllowedDOFs() -> translationX, translationY, translationZ, rotationX, rotationY, rotationZ
static int luaRigidbodyGetAllowedDOFs(lua_State* L){
    Rigidbody* self = luabridge::detail::Userdata::get<Rigidbody>(L, 1, true);
    bool dofs[6] = {true, true, true, true, true, true};
    if (self) self->getAllowedDOFs(dofs[0], dofs[1], dofs[2], dofs[3], dofs[4], dofs[5]);
    for (bool dof : dofs) lua_pushboolean(L, dof);
    return 6;
}
#endif

}

// ---- 2D physics: bodies given to joints, materials given to bodies and colliders ----
namespace {

#if defined(JASPERENGINE_PHYSICS_2D) || defined(JASPERENGINE_PHYSICS_3D)
    // a material argument: a .physicsmaterial path, a PhysicsMaterial or nil (none)
    bool luaMaterialArg(const luabridge::LuaRef& value, PhysicsMaterial& material, std::string& path){
        material = PhysicsMaterial();
        path.clear();
        if (value.isNil()){
            return true;
        }
        if (value.isString()){
            path = value.tostring();
            return true;
        }
        if (value.isInstance<PhysicsMaterial>()){
            material = value.cast<PhysicsMaterial>().value();
            return true;
        }
        return false;
    }
#endif

    std::optional<PhysicsMaterial> luaMaterialResult(const PhysicsMaterial& material){
        if (!material.valid()){
            return std::nullopt;
        }
        return material;
    }

    PhysicsMaterialCombine luaCombineArg(const luabridge::LuaRef& value, PhysicsMaterialCombine fallback){
        if (value.isNumber()){
            const int mode = value.unsafe_cast<int>();
            if (mode >= (int)PhysicsMaterialCombine::AVERAGE && mode <= (int)PhysicsMaterialCombine::MAXIMUM){
                return (PhysicsMaterialCombine)mode;
            }
        }
        if (value.isString()){
            PhysicsMaterialCombine mode;
            if (physicsmaterial::combineFromName(value.tostring(), mode)){
                return mode;
            }
        }
        return fallback;
    }

#ifdef JASPERENGINE_PHYSICS_2D
    // a joint body argument: a GameObject (or any handle, a script) with a Rigidbody 2D, or nil
    Entity luaJointBodyArg(Joint2D* self, const luabridge::LuaRef& value, lua_State* L, const char* property){
        if (value.isNil()){
            return NULL_ENTITY;
        }
        Scene* scene = nullptr;
        Entity entity = NULL_ENTITY;
        const int top = lua_gettop(L);
        value.push(L);
        const bool isObject = gameobjectlua::luaObjectArg(L, lua_gettop(L), scene, entity);
        lua_settop(L, top);
        if (!isObject){
            // an exception (LuaBridge turns it into a Lua error): luaL_error would longjmp past
            // the C++ objects alive here
            throw std::runtime_error(std::string("Joint2D.") + property + ": a GameObject or Rigidbody2D with a Rigidbody 2D, or nil");
        }
        if (scene != self->getScene() || !scene->isEntityCreated(entity) || !scene->findComponent<Rigidbody2DComponent>(entity)){
            throw std::runtime_error(std::string("Joint2D.") + property + ": \"" + (scene ? scene->getEntityName(entity) : std::string("?")) +
                                     "\" has no Rigidbody 2D (in the joint's scene)");
        }
        return entity;
    }

    std::optional<GameObject> luaJointBody(const Joint2D* self, Entity body){
        Scene* scene = self->getScene();
        if (body == NULL_ENTITY || !scene || !scene->isEntityCreated(body)){
            return std::nullopt;
        }
        return GameObject(scene, body);
    }
#endif

}

#ifdef JASPERENGINE_PHYSICS_3D
namespace {

    // a 3D joint body argument: a GameObject (or any handle, a script) with a Rigidbody, or nil
    Entity luaJoint3DBodyArg(Joint3D* self, const luabridge::LuaRef& value, lua_State* L, const char* property){
        if (value.isNil()){
            return NULL_ENTITY;
        }
        Scene* scene = nullptr;
        Entity entity = NULL_ENTITY;
        const int top = lua_gettop(L);
        value.push(L);
        const bool isObject = gameobjectlua::luaObjectArg(L, lua_gettop(L), scene, entity);
        lua_settop(L, top);
        if (!isObject){
            throw std::runtime_error(std::string("Joint3D.") + property + ": a GameObject or Rigidbody with a Rigidbody, or nil");
        }
        if (scene != self->getScene() || !scene->isEntityCreated(entity) || !scene->findComponent<RigidbodyComponent>(entity)){
            throw std::runtime_error(std::string("Joint3D.") + property + ": \"" + (scene ? scene->getEntityName(entity) : std::string("?")) +
                                     "\" has no Rigidbody (in the joint's scene)");
        }
        return entity;
    }

    std::optional<GameObject> luaJoint3DBody(const Joint3D* self, Entity body){
        Scene* scene = self->getScene();
        if (body == NULL_ENTITY || !scene || !scene->isEntityCreated(body)){
            return std::nullopt;
        }
        return GameObject(scene, body);
    }

    // a Ragdoll entity argument: a GameObject (or handle) or nil
    Entity luaEntityArg(Scene* expected, const luabridge::LuaRef& value, lua_State* L, const char* what){
        if (value.isNil()){
            return NULL_ENTITY;
        }
        Scene* scene = nullptr;
        Entity entity = NULL_ENTITY;
        const int top = lua_gettop(L);
        value.push(L);
        const bool isObject = gameobjectlua::luaObjectArg(L, lua_gettop(L), scene, entity);
        lua_settop(L, top);
        if (!isObject || scene != expected){
            throw std::runtime_error(std::string(what) + ": a GameObject of the same scene, or nil");
        }
        return entity;
    }

    // Ragdoll.create's options.bones keys (Unity RagdollBuilder's fields) and the builder's slots
    const std::pair<const char*, const char*> ragdollBoneKeys[] = {
        {"pelvis", "pelvis"}, {"leftHips", "left_hips"}, {"leftKnee", "left_knee"}, {"leftFoot", "left_foot"},
        {"rightHips", "right_hips"}, {"rightKnee", "right_knee"}, {"rightFoot", "right_foot"},
        {"leftArm", "left_arm"}, {"leftElbow", "left_elbow"}, {"rightArm", "right_arm"},
        {"rightElbow", "right_elbow"}, {"middleSpine", "middle_spine"}, {"head", "head"}};

    // a GameObject below (or at) root by name, NULL_ENTITY when none
    Entity ragdollBoneByName(Scene* scene, Entity root, const std::string& name){
        auto transforms = scene->getComponentArray<Transform>();
        if (!transforms->hasEntity(root)){
            return NULL_ENTITY;
        }
        const size_t first = transforms->getIndex(root);
        const size_t last = scene->findBranchLastIndex(root);
        for (size_t i = first; i <= last && i < transforms->size(); i++){
            const Entity candidate = transforms->getEntity(i);
            if (scene->getEntityName(candidate) == name){
                return candidate;
            }
        }
        return NULL_ENTITY;
    }

    // The world poses of root's ancestors and branch as of now: the bones are found and sized
    // from them, and a model instantiated this frame has only its local ones until the
    // transform update
    void refreshBranchWorldPoses(Scene* scene, Entity root){
        RenderSystem* render = scene->getSystem<RenderSystem>().get();
        std::vector<Entity> ancestors;
        for (Entity e = scene->getComponent<Transform>(root).parent; e != NULL_ENTITY; ){
            const Transform* transform = scene->findComponent<Transform>(e);
            if (!transform){
                break;
            }
            ancestors.push_back(e);
            e = transform->parent;
        }
        for (auto it = ancestors.rbegin(); it != ancestors.rend(); ++it){
            render->updateTransform(scene->getComponent<Transform>(*it), *it);
        }
        auto transforms = scene->getComponentArray<Transform>();
        const size_t first = transforms->getIndex(root);
        const size_t last = scene->findBranchLastIndex(root);
        // parents come before their children in the array
        for (size_t i = first; i <= last && i < transforms->size(); i++){
            render->updateTransform(transforms->getComponentFromIndex(i), transforms->getEntity(i));
        }
    }

    // the keys of a Lua table that are not in `known` (iterated with the raw C API: LuaRef has
    // no pairs here)
    std::vector<std::string> luaUnknownTableKeys(lua_State* L, const luabridge::LuaRef& table, const std::vector<std::string>& known){
        std::vector<std::string> unknown;
        const int top = lua_gettop(L);
        table.push(L);
        const int index = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, index) != 0){
            lua_pop(L, 1);
            const std::string key = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : std::string("(not a name)");
            if (std::find(known.begin(), known.end(), key) == known.end()){
                unknown.push_back(key);
            }
        }
        lua_settop(L, top);
        return unknown;
    }

    // Ragdoll.create(root [, options]): Unity's Ragdoll Wizard on a live character, all its parts
    // made before the next step (RagdollBuilder::build + apply)
    Ragdoll luaRagdollCreate(luabridge::LuaRef rootArg, std::optional<luabridge::LuaRef> optionsArg, lua_State* L){
        Scene* scene = nullptr;
        Entity root = NULL_ENTITY;
        const int top = lua_gettop(L);
        rootArg.push(L);
        const bool isObject = gameobjectlua::luaObjectArg(L, lua_gettop(L), scene, root);
        lua_settop(L, top);
        if (!isObject || !scene || !scene->isEntityCreated(root) || !scene->findComponent<Transform>(root)){
            throw std::runtime_error("Ragdoll.create: argument 1 must be the character's root GameObject");
        }

        RagdollBuildSettings settings;
        // made at run time to fall: simulated unless asked otherwise
        settings.startSimulated = true;
        RagdollBones bones = RagdollBuilder::guessBones(scene, root);

        if (optionsArg && !optionsArg->isNil()){
            const luabridge::LuaRef& options = *optionsArg;
            if (!options.isTable()){
                throw std::runtime_error("Ragdoll.create: options must be a table {bones, totalMass, start, selfCollision, flipForward}");
            }
            const std::vector<std::string> unknown = luaUnknownTableKeys(L, options, {"bones", "totalMass", "start", "selfCollision", "flipForward"});
            if (!unknown.empty()){
                throw std::runtime_error("Ragdoll.create: unknown option \"" + unknown.front() + "\" (bones, totalMass, start, selfCollision, flipForward)");
            }
            const luabridge::LuaRef totalMass = options["totalMass"];
            if (!totalMass.isNil()){
                if (!totalMass.isNumber() || !(totalMass.unsafe_cast<float>() > 0.0f) || !std::isfinite(totalMass.unsafe_cast<float>())){
                    throw std::runtime_error("Ragdoll.create: options.totalMass must be a number of kg above 0");
                }
                settings.totalMass = totalMass.unsafe_cast<float>();
            }
            const luabridge::LuaRef start = options["start"];
            if (!start.isNil()){
                const std::string value = start.isString() ? start.tostring() : std::string();
                if (value != "animated" && value != "simulated"){
                    throw std::runtime_error("Ragdoll.create: options.start must be \"animated\" or \"simulated\"");
                }
                settings.startSimulated = value == "simulated";
            }
            for (const char* flag : {"selfCollision", "flipForward"}){
                const luabridge::LuaRef value = options[flag];
                if (value.isNil()){
                    continue;
                }
                if (!value.isBool()){
                    throw std::runtime_error(std::string("Ragdoll.create: options.") + flag + " must be a boolean");
                }
                (std::string(flag) == "selfCollision" ? settings.selfCollision : settings.flipForward) = value.unsafe_cast<bool>();
            }
            const luabridge::LuaRef given = options["bones"];
            if (!given.isNil()){
                if (!given.isTable()){
                    throw std::runtime_error("Ragdoll.create: options.bones must be a table {pelvis = GameObject or name, leftHips = ..., ...}");
                }
                std::vector<std::string> keys;
                for (const auto& [key, slot] : ragdollBoneKeys){
                    keys.push_back(key);
                }
                const std::vector<std::string> unknownBones = luaUnknownTableKeys(L, given, keys);
                if (!unknownBones.empty()){
                    throw std::runtime_error("Ragdoll.create: options.bones has no slot \"" + unknownBones.front() +
                                             "\" (pelvis, leftHips, leftKnee, leftFoot, rightHips, rightKnee, rightFoot, leftArm, leftElbow, rightArm, rightElbow, middleSpine, head)");
                }
                for (const auto& [key, slot] : ragdollBoneKeys){
                    const luabridge::LuaRef value = given[key];
                    if (value.isNil()){
                        continue;
                    }
                    Entity bone = NULL_ENTITY;
                    if (value.isString()){
                        bone = ragdollBoneByName(scene, root, value.tostring());
                        if (bone == NULL_ENTITY){
                            throw std::runtime_error(std::string("Ragdoll.create: options.bones.") + key + ": no GameObject \"" + value.tostring() +
                                                     "\" below \"" + scene->getEntityName(root) + "\"");
                        }
                    }else{
                        Scene* boneScene = nullptr;
                        value.push(L);
                        const bool boneObject = gameobjectlua::luaObjectArg(L, lua_gettop(L), boneScene, bone);
                        lua_settop(L, top);
                        if (!boneObject || boneScene != scene || !scene->isEntityCreated(bone)){
                            throw std::runtime_error(std::string("Ragdoll.create: options.bones.") + key + " must be a GameObject of the root's scene or its name");
                        }
                    }
                    bones.slot(slot) = bone;
                }
            }
        }

        // the bones a ragdoll cannot do without, by the names options.bones takes
        std::string missing;
        for (const auto& [key, slot] : ragdollBoneKeys){
            const std::string name(slot);
            if (name != "pelvis" && name != "left_hips" && name != "left_knee" && name != "right_hips" && name != "right_knee"){
                continue;
            }
            const Entity bone = bones.slot(name);
            if (bone == NULL_ENTITY || !scene->isEntityCreated(bone) || !scene->findComponent<Transform>(bone)){
                missing += (missing.empty() ? "" : ", ") + std::string(key);
            }
        }
        if (!missing.empty()){
            throw std::runtime_error("Ragdoll.create: \"" + scene->getEntityName(root) + "\" has no bone found for " + missing +
                                     " (a ragdoll needs the pelvis, both hips and both knees): name them in options.bones");
        }

        refreshBranchWorldPoses(scene, root);
        const RagdollBuildResult result = RagdollBuilder::build(scene, root, bones, settings);
        std::string error = result.error;
        if (!result.ok || !RagdollBuilder::apply(scene, root, result, &error)){
            throw std::runtime_error("Ragdoll.create: " + error);
        }
        return Ragdoll(scene, root);
    }
}
#endif

void LuaBinding::registerGameObjectPhysicsClasses(lua_State *L){
#ifndef DISABLE_LUA_BINDINGS
#ifdef JASPERENGINE_PHYSICS_3D
    luabridge::getGlobalNamespace(L)
        .beginClass<FunctionSubscribe<void(Entity, ControllerColliderHit)>>("FunctionSubscribe_V_UCCH")
        .addFunction("__call", &FunctionSubscribe<void(Entity, ControllerColliderHit)>::call)
        .addFunction("call", &FunctionSubscribe<void(Entity, ControllerColliderHit)>::call)
        .addFunction("add", (bool (FunctionSubscribe<void(Entity, ControllerColliderHit)>::*)(const std::string&, lua_State*))&FunctionSubscribe<void(Entity, ControllerColliderHit)>::add)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<ControllerColliderHit>("ControllerColliderHit")
        .addProperty("controller", &ControllerColliderHit::getController)
        .addProperty("entity", &ControllerColliderHit::getEntity)
        .addProperty("point", &ControllerColliderHit::getPoint)
        .addProperty("normal", &ControllerColliderHit::getNormal)
        .addProperty("moveDirection", &ControllerColliderHit::getMoveDirection)
        .addProperty("moveLength", &ControllerColliderHit::getMoveLength)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<CharacterController, EntityHandle>("CharacterController")
        .addConstructor <void (Scene*, Entity)> ()
        .addProperty("valid", &CharacterController::isValid)
        .addProperty("enabled", &CharacterController::isEnabled, &CharacterController::setEnabled)
        .addFunction("move", &luaCharacterMove<&CharacterController::move>)
        .addFunction("moveKinematic", &luaCharacterMove<&CharacterController::moveKinematic>)
        .addFunction("simpleMove", &CharacterController::simpleMove)
        .addFunction("trySetSize", &CharacterController::trySetSize)
        .addProperty("center", &CharacterController::getCenter, &CharacterController::setCenter)
        .addProperty("height", &CharacterController::getHeight, &CharacterController::setHeight)
        .addProperty("radius", &CharacterController::getRadius, &CharacterController::setRadius)
        .addProperty("slopeLimit", &CharacterController::getSlopeLimit, &CharacterController::setSlopeLimit)
        .addProperty("stepOffset", &CharacterController::getStepOffset, &CharacterController::setStepOffset)
        .addProperty("skinWidth", &CharacterController::getSkinWidth, &CharacterController::setSkinWidth)
        .addProperty("minMoveDistance", &CharacterController::getMinMoveDistance, &CharacterController::setMinMoveDistance)
        .addProperty("mass", &CharacterController::getMass, &CharacterController::setMass)
        .addProperty("pushStrength", &CharacterController::getPushStrength, &CharacterController::setPushStrength)
        .addProperty("pushBodies", &CharacterController::isPushBodies, &CharacterController::setPushBodies)
        .addProperty("movingPlatforms", &CharacterController::isMovingPlatforms, &CharacterController::setMovingPlatforms)
        .addProperty("inheritPlatformYaw", &CharacterController::isInheritPlatformYaw, &CharacterController::setInheritPlatformYaw)
        .addProperty("pushedByKinematics", &CharacterController::isPushedByKinematics, &CharacterController::setPushedByKinematics)
        .addProperty("detectCollisions", &CharacterController::isDetectCollisions, &CharacterController::setDetectCollisions)
        .addProperty("characterCollisions", &CharacterController::isCharacterCollisions, &CharacterController::setCharacterCollisions)
        .addProperty("enhancedEdgeRemoval", &CharacterController::isEnhancedEdgeRemoval, &CharacterController::setEnhancedEdgeRemoval)
        .addFunction("setBitsFilter", &CharacterController::setBitsFilter)
        .addProperty("categoryBits", &CharacterController::getCategoryBits)
        .addProperty("maskBits", &CharacterController::getMaskBits)
        .addProperty("isGrounded", &CharacterController::isGrounded)
        .addProperty("isOnSteepSlope", &CharacterController::isOnSteepSlope)
        .addProperty("collisionFlags", &CharacterController::getCollisionFlags)
        .addProperty("velocity", &CharacterController::getVelocity)
        .addProperty("groundNormal", &CharacterController::getGroundNormal)
        .addProperty("groundEntity", &CharacterController::getGroundEntity)
        .addProperty("groundVelocity", &CharacterController::getGroundVelocity)
        .endClass();
#endif

#ifdef JASPERENGINE_PHYSICS_3D
    luabridge::getGlobalNamespace(L)
        .beginNamespace("BuoyancyColumns")
        .addVariable("AUTO_2x2", BuoyancyColumns::AUTO_2x2)
        .addVariable("AUTO_3x3", BuoyancyColumns::AUTO_3x3)
        .addVariable("CUSTOM", BuoyancyColumns::CUSTOM)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Buoyancy, EntityHandle>("Buoyancy")
        .addConstructor <void (Scene*, Entity)> ()
        .addProperty("valid", &Buoyancy::isValid)
        .addProperty("enabled", &Buoyancy::isEnabled, &Buoyancy::setEnabled)
        .addProperty("columns", &Buoyancy::getColumns, &Buoyancy::setColumns)
        .addProperty("customPoints", &Buoyancy::getCustomPoints, &Buoyancy::setCustomPoints)
        .addProperty("volumeScale", &Buoyancy::getVolumeScale, &Buoyancy::setVolumeScale)
        .addProperty("dragScale", &Buoyancy::getDragScale, &Buoyancy::setDragScale)
        .endClass();
#endif

#ifdef JASPERENGINE_PHYSICS_2D
    luabridge::getGlobalNamespace(L)
        .deriveClass<CharacterController2D, EntityHandle>("CharacterController2D")
        .addConstructor <void (Scene*, Entity)> ()
        .addProperty("valid", &CharacterController2D::isValid)
        .addProperty("enabled", &CharacterController2D::isEnabled, &CharacterController2D::setEnabled)
        .addFunction("move", &CharacterController2D::move)
        .addFunction("simpleMove", &CharacterController2D::simpleMove)
        .addProperty("center", &CharacterController2D::getCenter, &CharacterController2D::setCenter)
        .addProperty("height", &CharacterController2D::getHeight, &CharacterController2D::setHeight)
        .addProperty("radius", &CharacterController2D::getRadius, &CharacterController2D::setRadius)
        .addProperty("slopeLimit", &CharacterController2D::getSlopeLimit, &CharacterController2D::setSlopeLimit)
        .addProperty("stepOffset", &CharacterController2D::getStepOffset, &CharacterController2D::setStepOffset)
        .addProperty("skinWidth", &CharacterController2D::getSkinWidth, &CharacterController2D::setSkinWidth)
        .addProperty("minMoveDistance", &CharacterController2D::getMinMoveDistance, &CharacterController2D::setMinMoveDistance)
        .addProperty("pushStrength", &CharacterController2D::getPushStrength, &CharacterController2D::setPushStrength)
        .addProperty("pushBodies", &CharacterController2D::isPushBodies, &CharacterController2D::setPushBodies)
        .addProperty("movingPlatforms", &CharacterController2D::isMovingPlatforms, &CharacterController2D::setMovingPlatforms)
        .addFunction("setBitsFilter", &CharacterController2D::setBitsFilter)
        .addProperty("categoryBits", &CharacterController2D::getCategoryBits)
        .addProperty("maskBits", &CharacterController2D::getMaskBits)
        .addProperty("isGrounded", &CharacterController2D::isGrounded)
        .addProperty("isOnSteepSlope", &CharacterController2D::isOnSteepSlope)
        .addProperty("collisionFlags", &CharacterController2D::getCollisionFlags)
        .addProperty("velocity", &CharacterController2D::getVelocity)
        .addProperty("groundNormal", &CharacterController2D::getGroundNormal)
        .addProperty("groundEntity", &CharacterController2D::getGroundEntity)
        .addProperty("groundVelocity", &CharacterController2D::getGroundVelocity)
        .endClass();
#endif

    // a runtime physics material: PhysicsMaterial.load(path) is the asset's copy shared by every
    // collider naming it, PhysicsMaterial.new{...} a material of the script's own
    luabridge::getGlobalNamespace(L)
        .beginClass<PhysicsMaterial>("PhysicsMaterial")
        .addStaticFunction("load", +[](const std::string& path) -> std::optional<PhysicsMaterial> {
            return luaMaterialResult(PhysicsMaterial::load(path));
        })
        .addStaticFunction("new", +[](luabridge::LuaRef params) -> PhysicsMaterial {
            PhysicsMaterialData defaults;
            float friction = defaults.friction;
            float bounciness = defaults.bounciness;
            PhysicsMaterialCombine frictionCombine = PhysicsMaterialCombine::AVERAGE;
            PhysicsMaterialCombine bounceCombine = PhysicsMaterialCombine::AVERAGE;
            if (params.isTable()){
                if (params["friction"].isNumber()) friction = params["friction"].unsafe_cast<float>();
                if (params["bounciness"].isNumber()) bounciness = params["bounciness"].unsafe_cast<float>();
                frictionCombine = luaCombineArg(params["frictionCombine"], frictionCombine);
                bounceCombine = luaCombineArg(params["bounceCombine"], bounceCombine);
            }
            return PhysicsMaterial::create(friction, bounciness, frictionCombine, bounceCombine);
        })
        .addProperty("path", &PhysicsMaterial::getPath)
        .addProperty("friction", &PhysicsMaterial::getFriction, &PhysicsMaterial::setFriction)
        .addProperty("bounciness", &PhysicsMaterial::getBounciness, &PhysicsMaterial::setBounciness)
        .addProperty("frictionCombine", &PhysicsMaterial::getFrictionCombine, &PhysicsMaterial::setFrictionCombine)
        .addProperty("bounceCombine", &PhysicsMaterial::getBounceCombine, &PhysicsMaterial::setBounceCombine)
        .addFunction("__eq", +[](const PhysicsMaterial* self, const PhysicsMaterial* other) -> bool { return other && *self == *other; })
        .endClass();

#ifdef JASPERENGINE_PHYSICS_2D
    luabridge::getGlobalNamespace(L)
        .deriveClass<Rigidbody2D, EntityHandle>("Rigidbody2D")
        .addConstructor <void (Scene*, Entity)> ()
        .addFunction("getAttachedObject", &Rigidbody2D::getAttachedObject)
        .addProperty("pointsToMeterScale", &Rigidbody2D::getPointsToMeterScale)
        .addFunction("load", &Rigidbody2D::load)
        .addFunction("createBoxCollider", &Rigidbody2D::createBoxCollider)
        .addFunction("createCenteredBoxCollider", 
            luabridge::overload<float, float>(&Rigidbody2D::createCenteredBoxCollider),
            luabridge::overload<float, float, Vector2, float>(&Rigidbody2D::createCenteredBoxCollider))
        .addFunction("createRoundedBoxCollider", &Rigidbody2D::createRoundedBoxCollider)
        .addFunction("createPolygonCollider", &Rigidbody2D::createPolygonCollider)
        .addFunction("createCircleCollider", &Rigidbody2D::createCircleCollider)
        .addFunction("createCapsuleCollider", &Rigidbody2D::createCapsuleCollider)
        .addFunction("createSegmentCollider", &Rigidbody2D::createSegmentCollider)
        .addFunction("createChainCollider", &Rigidbody2D::createChainCollider)
        .addFunction("removeAllColliders", &Rigidbody2D::removeAllColliders)
        .addFunction("getBodyContacts", &Rigidbody2D::getBodyContacts)
        .addFunction("getColliderContacts", &Rigidbody2D::getColliderContacts)
        // how many contacts touch the body (any of its shapes) or the collider `index` (from 0), as
        // getBodyContacts / getColliderContacts list them, without making them
        .addFunction("getContactCount", +[](Rigidbody2D* self, std::optional<size_t> index) -> size_t {
            return index ? self->getColliderContactCount(*index) : self->getContactCount();
        })
        // getContactCount(index) > 0
        .addFunction("isTouching", +[](Rigidbody2D* self, std::optional<size_t> index) -> bool {
            return (index ? self->getColliderContactCount(*index) : self->getContactCount()) > 0;
        })
        .addFunction("getNumColliders", &Rigidbody2D::getNumColliders)
        .addFunction("getColliderType", &Rigidbody2D::getColliderType)
        .addProperty("shapeDensity", (float(Rigidbody2D::*)()const)&Rigidbody2D::getColliderDensity, (void(Rigidbody2D::*)(float))&Rigidbody2D::setColliderDensity)
        .addFunction("setColliderDensity", 
            luabridge::overload<float>(&Rigidbody2D::setColliderDensity),
            luabridge::overload<size_t, float>(&Rigidbody2D::setColliderDensity))
        .addFunction("getColliderDensity", 
            luabridge::overload<>(&Rigidbody2D::getColliderDensity),
            luabridge::overload<size_t>(&Rigidbody2D::getColliderDensity))
        .addProperty("shapeFriction", (float(Rigidbody2D::*)()const)&Rigidbody2D::getColliderFriction, (void(Rigidbody2D::*)(float))&Rigidbody2D::setColliderFriction)
        .addFunction("setColliderFriction", 
            luabridge::overload<float>(&Rigidbody2D::setColliderFriction),
            luabridge::overload<size_t, float>(&Rigidbody2D::setColliderFriction))
        .addFunction("getColliderFriction", 
            luabridge::overload<>(&Rigidbody2D::getColliderFriction),
            luabridge::overload<size_t>(&Rigidbody2D::getColliderFriction))
        .addProperty("shapeRestitution", (float(Rigidbody2D::*)()const)&Rigidbody2D::getColliderRestitution, (void(Rigidbody2D::*)(float))&Rigidbody2D::setColliderRestitution)
        .addFunction("setColliderRestitution", 
            luabridge::overload<float>(&Rigidbody2D::setColliderRestitution),
            luabridge::overload<size_t, float>(&Rigidbody2D::setColliderRestitution))
        .addFunction("getColliderRestitution", 
            luabridge::overload<>(&Rigidbody2D::getColliderRestitution),
            luabridge::overload<size_t>(&Rigidbody2D::getColliderRestitution))
        .addProperty("shapeSensor", (bool(Rigidbody2D::*)()const)&Rigidbody2D::isColliderSensor, (void(Rigidbody2D::*)(bool))&Rigidbody2D::setColliderSensor)
        .addFunction("setColliderSensor", 
            luabridge::overload<bool>(&Rigidbody2D::setColliderSensor),
            luabridge::overload<size_t, bool>(&Rigidbody2D::setColliderSensor))
        .addFunction("isColliderSensor", 
            luabridge::overload<>(&Rigidbody2D::isColliderSensor),
            luabridge::overload<size_t>(&Rigidbody2D::isColliderSensor))
        .addProperty("shapeEnableHitEvents", (bool(Rigidbody2D::*)()const)&Rigidbody2D::isColliderEnableHitEvents, (void(Rigidbody2D::*)(bool))&Rigidbody2D::setColliderEnableHitEvents)
        .addFunction("setColliderEnableHitEvents", 
            luabridge::overload<bool>(&Rigidbody2D::setColliderEnableHitEvents),
            luabridge::overload<size_t, bool>(&Rigidbody2D::setColliderEnableHitEvents))
        .addFunction("isColliderEnableHitEvents", 
            luabridge::overload<>(&Rigidbody2D::isColliderEnableHitEvents),
            luabridge::overload<size_t>(&Rigidbody2D::isColliderEnableHitEvents))
        .addProperty("shapeContactEvents", (bool(Rigidbody2D::*)()const)&Rigidbody2D::isColliderContactEvents, (void(Rigidbody2D::*)(bool))&Rigidbody2D::setColliderContactEvents)
        .addFunction("setColliderContactEvents", 
            luabridge::overload<bool>(&Rigidbody2D::setColliderContactEvents),
            luabridge::overload<size_t, bool>(&Rigidbody2D::setColliderContactEvents))
        .addFunction("isColliderContactEvents", 
            luabridge::overload<>(&Rigidbody2D::isColliderContactEvents),
            luabridge::overload<size_t>(&Rigidbody2D::isColliderContactEvents))
        .addProperty("shapePreSolveEvents", (bool(Rigidbody2D::*)()const)&Rigidbody2D::isColliderPreSolveEvents, (void(Rigidbody2D::*)(bool))&Rigidbody2D::setColliderPreSolveEvents)
        .addFunction("setColliderPreSolveEvents", 
            luabridge::overload<bool>(&Rigidbody2D::setColliderPreSolveEvents),
            luabridge::overload<size_t, bool>(&Rigidbody2D::setColliderPreSolveEvents))
        .addFunction("isColliderPreSolveEvents", 
            luabridge::overload<>(&Rigidbody2D::isColliderPreSolveEvents),
            luabridge::overload<size_t>(&Rigidbody2D::isColliderPreSolveEvents))
        .addProperty("shapeSensorEvents", (bool(Rigidbody2D::*)() const)&Rigidbody2D::isColliderSensorEvents, (void(Rigidbody2D::*)(bool))&Rigidbody2D::setColliderSensorEvents)
        .addFunction("setColliderSensorEvents", 
            luabridge::overload<bool>(&Rigidbody2D::setColliderSensorEvents),
            luabridge::overload<size_t, bool>(&Rigidbody2D::setColliderSensorEvents))
        .addFunction("isColliderSensorEvents", 
            luabridge::overload<>(&Rigidbody2D::isColliderSensorEvents),
            luabridge::overload<size_t>(&Rigidbody2D::isColliderSensorEvents))
        .addProperty("position", &Rigidbody2D::getPosition, (void(Rigidbody2D::*)(Vector2))&Rigidbody2D::setPosition)
        .addFunction("getPositionXY", +[](lua_State* L) -> int {
            return luaPushXY(L, gameobjectlua::luaNumericSelf<Rigidbody2D>(L)->getPosition());
        })
        .addProperty("angle", &Rigidbody2D::getAngle, (void(Rigidbody2D::*)(float))&Rigidbody2D::setAngle)
        // S96 WP-C: teleports that may slide, Unity's MovePosition / MoveRotation / Move, and
        // colliders joining an ancestor's body
        .addFunction("setPosition", +[](Rigidbody2D* self, Vector2 position, std::optional<bool> interpolate) {
            self->setPosition(position, interpolate.value_or(false));
        })
        .addFunction("setAngle", +[](Rigidbody2D* self, float angle, std::optional<bool> interpolate) {
            self->setAngle(angle, interpolate.value_or(false));
        })
        .addFunction("movePosition", &Rigidbody2D::movePosition)
        .addFunction("moveRotation", &Rigidbody2D::moveRotation)
        .addFunction("movePositionAndRotation", &Rigidbody2D::movePositionAndRotation)
        .addProperty("attachToParentBody", &Rigidbody2D::isAttachToParentBody, &Rigidbody2D::setAttachToParentBody)
        .addProperty("attachedRigidbody", +[](const Rigidbody2D* self) -> std::optional<Rigidbody2D> {
            const Entity body = self->getAttachedBody();
            if (body == NULL_ENTITY) return std::nullopt;
            return Rigidbody2D(self->getScene(), body);
        })
        .addProperty("linearVelocity", &Rigidbody2D::getLinearVelocity, &Rigidbody2D::setLinearVelocity)
        .addFunction("getLinearVelocityXY", +[](lua_State* L) -> int {
            return luaPushXY(L, gameobjectlua::luaNumericSelf<Rigidbody2D>(L)->getLinearVelocity());
        })
        // sets linearVelocity from numbers
        .addFunction("setLinearVelocityXY", +[](Rigidbody2D* self, float x, float y) {
            self->setLinearVelocity(Vector2(x, y));
        })
        .addProperty("angularVelocity", &Rigidbody2D::getAngularVelocity, &Rigidbody2D::setAngularVelocity)
        .addProperty("worldCenterOfMass", &Rigidbody2D::getWorldCenterOfMass)
        .addFunction("getPointVelocity", &Rigidbody2D::getPointVelocity)
        .addProperty("linearDamping", &Rigidbody2D::getLinearDamping, &Rigidbody2D::setLinearDamping)
        .addProperty("angularDamping", &Rigidbody2D::getAngularDamping, &Rigidbody2D::setAngularDamping)
        .addProperty("enableSleep", &Rigidbody2D::isEnableSleep, &Rigidbody2D::setEnableSleep)
        .addProperty("awake", &Rigidbody2D::isAwake, &Rigidbody2D::setAwake)
        .addProperty("fixedRotation", &Rigidbody2D::isFixedRotation, &Rigidbody2D::setFixedRotation)
        // not capped by the scene's physics2DMaxRotation (wheels)
        .addProperty("allowFastRotation", &Rigidbody2D::isAllowFastRotation, &Rigidbody2D::setAllowFastRotation)
        .addProperty("bullet", &Rigidbody2D::isBullet, &Rigidbody2D::setBullet)
        // KINEMATIC: the GameObject's transform drives it (written from any callback, it moves the
        // body there with a velocity, pushing what it meets); movePosition / moveRotation also do
        .addProperty("type", &Rigidbody2D::getType, &Rigidbody2D::setType)
        .addProperty("enabled", &Rigidbody2D::isEnabled, &Rigidbody2D::setEnabled)
        .addProperty("gravityScale", &Rigidbody2D::getGravityScale, &Rigidbody2D::setGravityScale)
        .addFunction("setBitsFilter", 
            luabridge::overload<uint16_t, uint16_t>(&Rigidbody2D::setBitsFilter),
            luabridge::overload<size_t, uint16_t, uint16_t>(&Rigidbody2D::setBitsFilter))
        .addProperty("categoryBitsFilter", (uint16_t(Rigidbody2D::*)()const)&Rigidbody2D::getCategoryBitsFilter, (void(Rigidbody2D::*)(uint16_t))&Rigidbody2D::setCategoryBitsFilter)
        .addFunction("setCategoryBitsFilter", 
            luabridge::overload<uint16_t>(&Rigidbody2D::setCategoryBitsFilter),
            luabridge::overload<size_t, uint16_t>(&Rigidbody2D::setCategoryBitsFilter))
        .addFunction("getCategoryBitsFilter", 
            luabridge::overload<>(&Rigidbody2D::getCategoryBitsFilter),
            luabridge::overload<size_t>(&Rigidbody2D::getCategoryBitsFilter))
        .addProperty("maskBitsFilter", (uint16_t(Rigidbody2D::*)()const)&Rigidbody2D::getMaskBitsFilter, (void(Rigidbody2D::*)(uint16_t))&Rigidbody2D::setMaskBitsFilter)
        .addFunction("setMaskBitsFilter", 
            luabridge::overload<uint16_t>(&Rigidbody2D::setMaskBitsFilter),
            luabridge::overload<size_t, uint16_t>(&Rigidbody2D::setMaskBitsFilter))
        .addFunction("getMaskBitsFilter", 
            luabridge::overload<>(&Rigidbody2D::getMaskBitsFilter),
            luabridge::overload<size_t>(&Rigidbody2D::getMaskBitsFilter))
        .addProperty("groupIndexFilter", (int16_t(Rigidbody2D::*)()const)&Rigidbody2D::getGroupIndexFilter, (void(Rigidbody2D::*)(int16_t))&Rigidbody2D::setGroupIndexFilter)
        .addFunction("setGroupIndexFilter", 
            luabridge::overload<int16_t>(&Rigidbody2D::setGroupIndexFilter),
            luabridge::overload<size_t, int16_t>(&Rigidbody2D::setGroupIndexFilter))
        .addFunction("getGroupIndexFilter", 
            luabridge::overload<>(&Rigidbody2D::getGroupIndexFilter),
            luabridge::overload<size_t>(&Rigidbody2D::getGroupIndexFilter))
        .addFunction("getMass", &Rigidbody2D::getMass)
        .addFunction("getRotationalInertia", &Rigidbody2D::getRotationalInertia)
        .addFunction("applyMassFromColliders", &Rigidbody2D::applyMassFromColliders)
        // Unity's mass fields: setting mass, centerOfMass or inertia turns its Auto off
        .addProperty("mass", &Rigidbody2D::getMass, &Rigidbody2D::setMass)
        .addProperty("useAutoMass", &Rigidbody2D::isUseAutoMass, &Rigidbody2D::setUseAutoMass)
        .addProperty("centerOfMass", &Rigidbody2D::getCenterOfMass, &Rigidbody2D::setCenterOfMass)
        .addProperty("autoCenterOfMass", &Rigidbody2D::isAutoCenterOfMass, &Rigidbody2D::setAutoCenterOfMass)
        .addProperty("inertia", &Rigidbody2D::getInertia, &Rigidbody2D::setInertia)
        .addProperty("autoInertia", &Rigidbody2D::isAutoInertia, &Rigidbody2D::setAutoInertia)
        .addProperty("collisionDetection", &Rigidbody2D::getCollisionDetection, &Rigidbody2D::setCollisionDetection)
        .addProperty("sleepingMode", &Rigidbody2D::getSleepingMode, &Rigidbody2D::setSleepingMode)
        // the default material of the colliders without one: a path, a PhysicsMaterial or nil
        .addProperty("material",
            +[](const Rigidbody2D* self) -> std::optional<PhysicsMaterial> { return luaMaterialResult(self->getMaterial()); },
            +[](Rigidbody2D* self, luabridge::LuaRef value) {
                PhysicsMaterial material;
                std::string path;
                if (!luaMaterialArg(value, material, path)){
                    throw std::runtime_error("Rigidbody2D.material: a .physicsmaterial path, a PhysicsMaterial or nil");
                }
                if (material.valid()) self->setMaterial(material);
                else self->setMaterial(path);
            })
        // collider edits: that collider only is made again (index from 0; out of range: an error)
        .addFunction("removeCollider", &Rigidbody2D::removeCollider)
        .addFunction("setColliderPoints", &Rigidbody2D::setColliderPoints)
        .addFunction("getColliderPoints", &Rigidbody2D::getColliderPoints)
        .addFunction("setColliderLoop", &Rigidbody2D::setColliderLoop)
        .addFunction("isColliderLoop", &Rigidbody2D::isColliderLoop)
        .addFunction("setColliderRadius", &Rigidbody2D::setColliderRadius)
        .addFunction("getColliderRadius", &Rigidbody2D::getColliderRadius)
        .addFunction("setColliderCenter", &Rigidbody2D::setColliderCenter)
        .addFunction("getColliderCenter", &Rigidbody2D::getColliderCenter)
        .addFunction("setColliderSegment", &Rigidbody2D::setColliderSegment)
        .addFunction("setColliderMaterial", +[](Rigidbody2D* self, size_t index, luabridge::LuaRef value) {
            PhysicsMaterial material;
            std::string path;
            if (!luaMaterialArg(value, material, path)){
                throw std::runtime_error("Rigidbody2D:setColliderMaterial: a .physicsmaterial path, a PhysicsMaterial or nil");
            }
            if (material.valid()) self->setColliderMaterial(index, material);
            else self->setColliderMaterial(index, path);
        })
        .addFunction("getColliderMaterial", +[](const Rigidbody2D* self, size_t index) -> std::optional<PhysicsMaterial> {
            return luaMaterialResult(self->getColliderMaterial(index));
        })
        .addFunction("setColliderTrigger", &Rigidbody2D::setColliderTrigger)
        .addFunction("isColliderTrigger", &Rigidbody2D::isColliderTrigger)
        .addFunction("getColliderPieceCount", &Rigidbody2D::getColliderPieceCount)
        // wake defaults to true, as Unity's AddForce (Box2D ignores a force on a sleeping body)
        .addFunction("applyForce", [] (Rigidbody2D* self, const Vector2& force, const Vector2& point, std::optional<bool> wake) {
            self->applyForce(force, point, wake.value_or(true));
        })
        .addFunction("applyForceToCenter", [] (Rigidbody2D* self, const Vector2& force, std::optional<bool> wake) {
            self->applyForceToCenter(force, wake.value_or(true));
        })
        // applyForce with numbers: the force, then the world point
        .addFunction("applyForceXY", [] (Rigidbody2D* self, float forceX, float forceY, float pointX, float pointY, std::optional<bool> wake) {
            self->applyForce(Vector2(forceX, forceY), Vector2(pointX, pointY), wake.value_or(true));
        })
        // applyForceToCenter with numbers
        .addFunction("applyForceToCenterXY", [] (Rigidbody2D* self, float forceX, float forceY, std::optional<bool> wake) {
            self->applyForceToCenter(Vector2(forceX, forceY), wake.value_or(true));
        })
        .addFunction("applyTorque", [] (Rigidbody2D* self, float torque, std::optional<bool> wake) {
            self->applyTorque(torque, wake.value_or(true));
        })
        .addFunction("applyLinearImpulse", [] (Rigidbody2D* self, const Vector2& impulse, const Vector2& point, std::optional<bool> wake) {
            self->applyLinearImpulse(impulse, point, wake.value_or(true));
        })
        .addFunction("applyLinearImpulseToCenter", [] (Rigidbody2D* self, const Vector2& impulse, std::optional<bool> wake) {
            self->applyLinearImpulseToCenter(impulse, wake.value_or(true));
        })
        .addFunction("applyAngularImpulse", [] (Rigidbody2D* self, float impulse, std::optional<bool> wake) {
            self->applyAngularImpulse(impulse, wake.value_or(true));
        })
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Joint2D, EntityHandle>("Joint2D")
        .addConstructor <void (Scene*), void (Scene*, Entity)> ()
        .addProperty("gameObject", &Joint2D::getGameObject)
        // GameObject.destroy of the joint's GameObject, after delay seconds
        .addFunction("destroy", +[](Joint2D* self, std::optional<float> delay) { self->destroy(delay.value_or(0.0f)); })
        // as before local anchors: world points, the other fields as Box2D had them
        .addFunction("setDistanceJoint",
            luabridge::overload<Entity, Entity>(&Joint2D::setDistanceJoint),
            luabridge::overload<Entity, Entity, Vector2, Vector2, bool>(&Joint2D::setDistanceJoint))
        .addFunction("setRevoluteJoint", &Joint2D::setRevoluteJoint)
        .addFunction("setPrismaticJoint", &Joint2D::setPrismaticJoint)
        .addFunction("setMouseJoint", &Joint2D::setMouseJoint)
        .addFunction("setWheelJoint", &Joint2D::setWheelJoint)
        .addFunction("setWeldJoint", &Joint2D::setWeldJoint)
        .addFunction("setMotorJoint", &Joint2D::setMotorJoint)
        .addFunction("getType", &Joint2D::getType)
        .addProperty("type", &Joint2D::getType, &Joint2D::setType)
        .addProperty("enabled", &Joint2D::isEnabled, &Joint2D::setEnabled)
        // the body the joint is on (Unity: the joint's Rigidbody 2D) and the connected one;
        // set with a GameObject, a Rigidbody2D or nil (the world)
        .addProperty("bodyA",
            +[](const Joint2D* self) { return luaJointBody(self, self->getBodyA()); },
            +[](Joint2D* self, luabridge::LuaRef value) { self->setBodyA(luaJointBodyArg(self, value, value.state(), "bodyA")); })
        .addProperty("bodyB",
            +[](const Joint2D* self) { return luaJointBody(self, self->getBodyB()); },
            +[](Joint2D* self, luabridge::LuaRef value) { self->setBodyB(luaJointBodyArg(self, value, value.state(), "bodyB")); })
        .addProperty("connectedBody",
            +[](const Joint2D* self) { return luaJointBody(self, self->getBodyB()); },
            +[](Joint2D* self, luabridge::LuaRef value) { self->setBodyB(luaJointBodyArg(self, value, value.state(), "connectedBody")); })
        .addProperty("anchorSpace", &Joint2D::getAnchorSpace, &Joint2D::setAnchorSpace)
        .addProperty("anchorA", &Joint2D::getAnchorA, &Joint2D::setAnchorA)
        .addProperty("anchorB", &Joint2D::getAnchorB, &Joint2D::setAnchorB)
        .addProperty("anchor", &Joint2D::getAnchorA, &Joint2D::setAnchorA)
        .addProperty("connectedAnchor", &Joint2D::getAnchorB, &Joint2D::setAnchorB)
        .addProperty("autoAnchors", &Joint2D::isAutoAnchors, &Joint2D::setAutoAnchors)
        .addProperty("axis", &Joint2D::getAxis, &Joint2D::setAxis)
        .addProperty("enableCollision", &Joint2D::isEnableCollision, &Joint2D::setEnableCollision)
        .addProperty("breakForce", &Joint2D::getBreakForce, &Joint2D::setBreakForce)
        .addProperty("breakTorque", &Joint2D::getBreakTorque, &Joint2D::setBreakTorque)
        .addProperty("breakAction", &Joint2D::getBreakAction, &Joint2D::setBreakAction)
        .addProperty("useLimits", &Joint2D::isUseLimits, &Joint2D::setUseLimits)
        .addProperty("lowerAngle", &Joint2D::getLowerAngle, &Joint2D::setLowerAngle)
        .addProperty("upperAngle", &Joint2D::getUpperAngle, &Joint2D::setUpperAngle)
        .addProperty("lowerTranslation", &Joint2D::getLowerTranslation, &Joint2D::setLowerTranslation)
        .addProperty("upperTranslation", &Joint2D::getUpperTranslation, &Joint2D::setUpperTranslation)
        .addProperty("useMotor", &Joint2D::isUseMotor, &Joint2D::setUseMotor)
        .addProperty("motorSpeed", &Joint2D::getMotorSpeed, &Joint2D::setMotorSpeed)
        .addProperty("maxMotorTorque", &Joint2D::getMaxMotorTorque, &Joint2D::setMaxMotorTorque)
        .addProperty("maxMotorForce", &Joint2D::getMaxMotorForce, &Joint2D::setMaxMotorForce)
        .addProperty("enableSpring", &Joint2D::isEnableSpring, &Joint2D::setEnableSpring)
        .addProperty("frequency", &Joint2D::getFrequency, &Joint2D::setFrequency)
        .addProperty("dampingRatio", &Joint2D::getDampingRatio, &Joint2D::setDampingRatio)
        .addProperty("length", &Joint2D::getLength, &Joint2D::setLength)
        .addProperty("autoLength", &Joint2D::isAutoLength, &Joint2D::setAutoLength)
        .addProperty("minLength", &Joint2D::getMinLength, &Joint2D::setMinLength)
        .addProperty("maxLength", &Joint2D::getMaxLength, &Joint2D::setMaxLength)
        .addProperty("rope", &Joint2D::isRope, &Joint2D::setRope)
        .addProperty("linearFrequency", &Joint2D::getLinearFrequency, &Joint2D::setLinearFrequency)
        .addProperty("angularFrequency", &Joint2D::getAngularFrequency, &Joint2D::setAngularFrequency)
        .addProperty("linearDampingRatio", &Joint2D::getLinearDampingRatio, &Joint2D::setLinearDampingRatio)
        .addProperty("angularDampingRatio", &Joint2D::getAngularDampingRatio, &Joint2D::setAngularDampingRatio)
        .addProperty("linearOffset", &Joint2D::getLinearOffset, &Joint2D::setLinearOffset)
        .addProperty("angularOffset", &Joint2D::getAngularOffset, &Joint2D::setAngularOffset)
        .addProperty("autoOffset", &Joint2D::isAutoOffset, &Joint2D::setAutoOffset)
        .addProperty("maxForce", &Joint2D::getMaxForce, &Joint2D::setMaxForce)
        .addProperty("maxTorque", &Joint2D::getMaxTorque, &Joint2D::setMaxTorque)
        .addProperty("correctionFactor", &Joint2D::getCorrectionFactor, &Joint2D::setCorrectionFactor)
        .addProperty("target", &Joint2D::getTarget, &Joint2D::setTarget)
        // read-outs of the live joint (0 without one)
        .addProperty("reactionForce", &Joint2D::getReactionForce)
        .addProperty("reactionTorque", &Joint2D::getReactionTorque)
        .addProperty("jointAngle", &Joint2D::getJointAngle)
        .addProperty("jointSpeed", &Joint2D::getJointSpeed)
        .addProperty("jointTranslation", &Joint2D::getJointTranslation)
        .addProperty("jointLinearSpeed", &Joint2D::getJointLinearSpeed)
        .addProperty("motorTorque", &Joint2D::getMotorTorque)
        .addProperty("motorForce", &Joint2D::getMotorForce)
        .addProperty("currentLength", &Joint2D::getCurrentLength)
        .addProperty("limitState", &Joint2D::getLimitState)
        .addProperty("referenceAngle", &Joint2D::getReferenceAngle)
        .addProperty("broken", &Joint2D::isBroken)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<Manifold2D>("Manifold2D")
        .addFunction("getManifoldPointAnchorA", &Manifold2D::getManifoldPointAnchorA)
        .addFunction("getManifoldPointAnchorB", &Manifold2D::getManifoldPointAnchorB)
        .addFunction("getManifoldPointPosition", &Manifold2D::getManifoldPointPosition)
        .addFunction("getManifoldPointNormalImpulse", &Manifold2D::getManifoldPointNormalImpulse)
        .addFunction("getManifoldPointNormalVelocity", &Manifold2D::getManifoldPointNormalVelocity)
        .addFunction("getManifoldPointTangentImpulse", &Manifold2D::getManifoldPointTangentImpulse)
        .addFunction("getManifoldPointSeparation", &Manifold2D::getManifoldPointSeparation)
        .addFunction("isManifoldPointPersisted", &Manifold2D::isManifoldPointPersisted)
        .addFunction("getNormal", &Manifold2D::getNormal)
        .addFunction("getPointCount", &Manifold2D::getPointCount)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<Contact2D>("Contact2D")
        .addFunction("getManifold", &Contact2D::getManifold)
        .addFunction("getBodyEntityA", &Contact2D::getBodyEntityA)
        .addFunction("getBodyA", &Contact2D::getBodyA)
        .addFunction("getColliderIndexA", &Contact2D::getColliderIndexA)
        .addFunction("getBodyEntityB", &Contact2D::getBodyEntityB)
        .addFunction("getBodyB", &Contact2D::getBodyB)
        .addFunction("getColliderIndexB", &Contact2D::getColliderIndexB)
        .endClass();
    // physics-contacts: what onCollisionEnter2D / onTriggerEnter2D... get. Unity's Collision2D
    // names the other side collider / rigidbody and this side otherCollider / otherRigidbody;
    // thisCollider / thisRigidbody say it plainly.
    luabridge::getGlobalNamespace(L)
        .beginClass<ColliderRef2D>("Collider2D")
        .addProperty("gameObject", [] (const ColliderRef2D* self) -> std::optional<GameObject> { return luaColliderGameObject(*self); })
        .addProperty("rigidbody", [] (const ColliderRef2D* self) -> std::optional<Rigidbody2D> { return self->hasRigidbody() ? std::optional<Rigidbody2D>(self->getRigidbody()) : std::nullopt; })
        .addProperty("attachedRigidbody", [] (const ColliderRef2D* self) -> std::optional<Rigidbody2D> { return self->hasRigidbody() ? std::optional<Rigidbody2D>(self->getRigidbody()) : std::nullopt; })
        .addProperty("index", &ColliderRef2D::getIndex)
        .addProperty("type", &ColliderRef2D::getType)
        .addProperty("isTrigger", &ColliderRef2D::isTrigger)
        .addProperty("tag", &ColliderRef2D::getTag)
        .addFunction("compareTag", &ColliderRef2D::compareTag)
        .addProperty("receiver", [] (const ColliderRef2D* self) -> std::optional<GameObject> { return luaColliderReceiver(*self); })
        .addFunction("isValid", &ColliderRef2D::isValid)
        .addFunction("__eq", [] (const ColliderRef2D* self, const ColliderRef2D* other) { return other && *self == *other; })
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<ContactPoint2D>("ContactPoint2D")
        .addProperty("point", &ContactPoint2D::getPoint)
        .addProperty("normal", &ContactPoint2D::getNormal)
        .addProperty("separation", &ContactPoint2D::getSeparation)
        .addProperty("normalImpulse", &ContactPoint2D::getNormalImpulse)
        .addProperty("tangentImpulse", &ContactPoint2D::getTangentImpulse)
        .addProperty("relativeVelocity", &ContactPoint2D::getRelativeVelocity)
        .addProperty("thisCollider", &ContactPoint2D::getThisCollider)
        .addProperty("otherCollider", &ContactPoint2D::getOtherCollider)
        // docs/specs/physics-gameplay-volumes.md R24: nil without one
        .addProperty("thisMaterial", [] (const ContactPoint2D* self) -> std::optional<PhysicsMaterial> { return luaMaterialResult(self->getThisMaterial()); })
        .addProperty("otherMaterial", [] (const ContactPoint2D* self) -> std::optional<PhysicsMaterial> { return luaMaterialResult(self->getOtherMaterial()); })
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<Collision2D>("Collision2D")
        .addProperty("gameObject", [] (const Collision2D* self) -> std::optional<GameObject> { return luaColliderGameObject(self->otherCollider); })
        .addProperty("collider", &Collision2D::getCollider)
        .addProperty("rigidbody", [] (const Collision2D* self) -> std::optional<Rigidbody2D> { return self->otherCollider.hasRigidbody() ? std::optional<Rigidbody2D>(self->getRigidbody()) : std::nullopt; })
        .addProperty("otherCollider", &Collision2D::getThisCollider)
        .addProperty("otherRigidbody", [] (const Collision2D* self) -> std::optional<Rigidbody2D> { return self->thisCollider.hasRigidbody() ? std::optional<Rigidbody2D>(self->getThisRigidbody()) : std::nullopt; })
        .addProperty("thisCollider", &Collision2D::getThisCollider)
        .addProperty("thisRigidbody", [] (const Collision2D* self) -> std::optional<Rigidbody2D> { return self->thisCollider.hasRigidbody() ? std::optional<Rigidbody2D>(self->getThisRigidbody()) : std::nullopt; })
        .addProperty("relativeVelocity", &Collision2D::getRelativeVelocity)
        .addProperty("enabled", &Collision2D::isEnabled)
        .addProperty("otherMaterial", [] (const Collision2D* self) -> std::optional<PhysicsMaterial> { return luaMaterialResult(self->getOtherMaterial()); })
        .addProperty("contactCount", &Collision2D::getContactCount)
        .addFunction("getContact", &luaGetContact<Collision2D>)
        .addProperty("contacts", [] (const Collision2D* self, lua_State* L) -> luabridge::LuaRef { return luaContactsTable(self, L); })
        .endClass();
#endif

#ifdef JASPERENGINE_PHYSICS_3D
    luabridge::getGlobalNamespace(L)
        .deriveClass<Rigidbody, EntityHandle>("Rigidbody")
        .addConstructor <void (Scene*, Entity)> ()
        .addProperty("valid", &Rigidbody::isValid)
        .addProperty("enabled", &Rigidbody::isEnabled, &Rigidbody::setEnabled)
        .addFunction("getAttachedObject", &Rigidbody::getAttachedObject)
        .addFunction("load", &Rigidbody::load)
        .addFunction("createBoxCollider", 
            luabridge::overload<float, float, float>(&Rigidbody::createBoxCollider),
            luabridge::overload<Vector3, Quaternion, float, float, float>(&Rigidbody::createBoxCollider))
        .addFunction("createSphereCollider", 
            luabridge::overload<float>(&Rigidbody::createSphereCollider),
            luabridge::overload<Vector3, Quaternion, float>(&Rigidbody::createSphereCollider))
        .addFunction("createCapsuleCollider", 
            luabridge::overload<float, float>(&Rigidbody::createCapsuleCollider),
            luabridge::overload<Vector3, Quaternion, float, float>(&Rigidbody::createCapsuleCollider))
        .addFunction("createTaperedCapsuleCollider", 
            luabridge::overload<float, float, float>(&Rigidbody::createTaperedCapsuleCollider),
            luabridge::overload<Vector3, Quaternion, float, float, float>(&Rigidbody::createTaperedCapsuleCollider))
        .addFunction("createCylinderCollider", 
            luabridge::overload<float, float>(&Rigidbody::createCylinderCollider),
            luabridge::overload<Vector3, Quaternion, float, float>(&Rigidbody::createCylinderCollider))
        .addFunction("createConvexHullCollider",
            luabridge::overload<>(&Rigidbody::createConvexHullCollider),
            luabridge::overload<std::vector<Vector3>>(&Rigidbody::createConvexHullCollider),
            luabridge::overload<Vector3, Quaternion, std::vector<Vector3>>(&Rigidbody::createConvexHullCollider))
        .addFunction("createMeshCollider", 
            luabridge::overload<>(&Rigidbody::createMeshCollider),
            luabridge::overload<std::vector<Vector3>, std::vector<uint32_t>>(&Rigidbody::createMeshCollider),
            luabridge::overload<Vector3, Quaternion, std::vector<Vector3>, std::vector<uint32_t>>(&Rigidbody::createMeshCollider))
        .addFunction("createHeightFieldCollider", 
            luabridge::overload<>(&Rigidbody::createHeightFieldCollider),
            luabridge::overload<unsigned int>(&Rigidbody::createHeightFieldCollider))
        .addFunction("getNumColliders", &Rigidbody::getNumColliders)
        .addFunction("getColliderCount", &Rigidbody::getColliderCount)
        .addFunction("getColliderType", &Rigidbody::getColliderType)
        // collider edits: that collider's shape is made again and swapped in (index from 0; out
        // of range: an error)
        .addFunction("removeCollider", &Rigidbody::removeCollider)
        .addFunction("removeAllColliders", &Rigidbody::removeAllColliders)
        .addFunction("setColliderPosition", &Rigidbody::setColliderPosition)
        .addFunction("getColliderPosition", &Rigidbody::getColliderPosition)
        .addFunction("setColliderRotation", &Rigidbody::setColliderRotation)
        .addFunction("getColliderRotation", &Rigidbody::getColliderRotation)
        .addFunction("setColliderBoxSize", &Rigidbody::setColliderBoxSize)
        .addFunction("getColliderBoxSize", &Rigidbody::getColliderBoxSize)
        .addFunction("setColliderRadius", &Rigidbody::setColliderRadius)
        .addFunction("getColliderRadius", &Rigidbody::getColliderRadius)
        .addFunction("setColliderHalfHeight", &Rigidbody::setColliderHalfHeight)
        .addFunction("getColliderHalfHeight", &Rigidbody::getColliderHalfHeight)
        .addFunction("setColliderTaperedRadii", &Rigidbody::setColliderTaperedRadii)
        .addFunction("setColliderVertices",
            luabridge::overload<size_t, std::vector<Vector3>>(&Rigidbody::setColliderVertices),
            luabridge::overload<size_t, std::vector<Vector3>, std::vector<uint32_t>>(&Rigidbody::setColliderVertices))
        .addFunction("getColliderVertices", &Rigidbody::getColliderVertices)
        .addFunction("getColliderIndices", &Rigidbody::getColliderIndices)
        .addFunction("setColliderTrigger", &Rigidbody::setColliderTrigger)
        .addFunction("isColliderTrigger", &Rigidbody::isColliderTrigger)
        .addFunction("setColliderMaterial", +[](Rigidbody* self, size_t index, luabridge::LuaRef value) {
            PhysicsMaterial material;
            std::string path;
            if (!luaMaterialArg(value, material, path)){
                throw std::runtime_error("Rigidbody:setColliderMaterial: a .physicsmaterial path, a PhysicsMaterial or nil");
            }
            if (material.valid()) self->setColliderMaterial(index, material);
            else self->setColliderMaterial(index, path);
        })
        .addFunction("getColliderMaterial", +[](const Rigidbody* self, size_t index) -> std::optional<PhysicsMaterial> {
            return luaMaterialResult(self->getColliderMaterial(index));
        })
        .addFunction("setColliderFriction", &Rigidbody::setColliderFriction)
        .addFunction("setColliderBounciness", &Rigidbody::setColliderBounciness)
        .addFunction("getColliderFriction", &Rigidbody::getColliderFriction)
        .addFunction("getColliderBounciness", &Rigidbody::getColliderBounciness)
        .addProperty("shapeDensity", (float(Rigidbody::*)()const)&Rigidbody::getColliderDensity, (void(Rigidbody::*)(float))&Rigidbody::setColliderDensity)
        .addFunction("setColliderDensity", 
            luabridge::overload<float>(&Rigidbody::setColliderDensity),
            luabridge::overload<size_t, float>(&Rigidbody::setColliderDensity))
        .addFunction("getColliderDensity", 
            luabridge::overload<>(&Rigidbody::getColliderDensity),
            luabridge::overload<size_t>(&Rigidbody::getColliderDensity))
        // a switch a static-only collider refuses logs an error and keeps the type
        .addProperty("type", &Rigidbody::getType, +[](Rigidbody* self, BodyType type) { self->setType(type); })
        .addFunction("setType", &Rigidbody::setType)
        // kinematic: the GameObject's transform drives it (written from any callback, it moves the
        // body there with a velocity, pushing what it meets); movePosition / moveRotation also do
        .addProperty("isKinematic", &Rigidbody::isKinematic, &Rigidbody::setKinematic)
        .addProperty("motionQuality", &Rigidbody::getMotionQuality, &Rigidbody::setMotionQuality)
        .addFunction("canBeKinematicOrDynamic", &Rigidbody::canBeKinematicOrDynamic)
        .addFunction("activate", &Rigidbody::activate)
        .addFunction("deactivate", &Rigidbody::deactivate)
        .addProperty("sensor", &Rigidbody::isSensor, &Rigidbody::setIsSensor)
        .addProperty("collideKinematicVsNonDynamic", &Rigidbody::isCollideKinematicVsNonDynamic, &Rigidbody::setCollideKinematicVsNonDynamic)
        .addFunction("setAllowedDOFsAll", &Rigidbody::setAllowedDOFsAll)
        .addFunction("setAllowedDOFs2DPlane", &Rigidbody::setAllowedDOFs2DPlane)
        .addFunction("setAllowedDOFs", &Rigidbody::setAllowedDOFs)
        .addFunction("getAllowedDOFs", &luaRigidbodyGetAllowedDOFs)
        // Unity's mass fields: setting mass, centerOfMass or inertiaTensor turns its automatic off
        .addProperty("mass", &Rigidbody::getMass, &Rigidbody::setMass)
        .addProperty("automaticMass", &Rigidbody::isAutomaticMass, &Rigidbody::setAutomaticMass)
        .addProperty("centerOfMass", &Rigidbody::getCenterOfMass, &Rigidbody::setCenterOfMass)
        .addProperty("automaticCenterOfMass", &Rigidbody::isAutomaticCenterOfMass, &Rigidbody::setAutomaticCenterOfMass)
        .addFunction("resetCenterOfMass", &Rigidbody::resetCenterOfMass)
        .addProperty("inertiaTensor", &Rigidbody::getInertiaTensor, &Rigidbody::setInertiaTensor)
        .addProperty("inertiaTensorRotation", &Rigidbody::getInertiaTensorRotation, &Rigidbody::setInertiaTensorRotation)
        .addProperty("automaticInertiaTensor", &Rigidbody::isAutomaticInertiaTensor, &Rigidbody::setAutomaticInertiaTensor)
        .addFunction("resetInertiaTensor", &Rigidbody::resetInertiaTensor)
        .addProperty("linearDamping", &Rigidbody::getLinearDamping, &Rigidbody::setLinearDamping)
        .addProperty("angularDamping", &Rigidbody::getAngularDamping, &Rigidbody::setAngularDamping)
        .addProperty("maxLinearVelocity", &Rigidbody::getMaxLinearVelocity, &Rigidbody::setMaxLinearVelocity)
        .addProperty("maxAngularVelocity", &Rigidbody::getMaxAngularVelocity, &Rigidbody::setMaxAngularVelocity)
        .addProperty("interpolation", &Rigidbody::getInterpolation, &Rigidbody::setInterpolation)
        .addFunction("isSleeping", &Rigidbody::isSleeping)
        .addFunction("sleep", &Rigidbody::sleep)
        .addFunction("wakeUp", &Rigidbody::wakeUp)
        // the default material of the colliders without one: a path, a PhysicsMaterial or nil
        .addProperty("material",
            +[](const Rigidbody* self) -> std::optional<PhysicsMaterial> { return luaMaterialResult(self->getMaterial()); },
            +[](Rigidbody* self, luabridge::LuaRef value) {
                PhysicsMaterial material;
                std::string path;
                if (!luaMaterialArg(value, material, path)){
                    throw std::runtime_error("Rigidbody.material: a .physicsmaterial path, a PhysicsMaterial or nil");
                }
                if (material.valid()) self->setMaterial(material);
                else self->setMaterial(path);
            })
        .addFunction("setOverrideMassAndInertia", &Rigidbody::setOverrideMassAndInertia)
        .addProperty("overrideMassProperties", &Rigidbody::isOverrideMassProperties)
        .addProperty("gravityFactor", &Rigidbody::getGravityFactor, &Rigidbody::setGravityFactor)
        .addProperty("collisionGroupID", &Rigidbody::getCollisionGroupID, &Rigidbody::setCollisionGroupID)
        .addFunction("setBitsFilter", &Rigidbody::setBitsFilter)
        .addProperty("categoryBitsFilter", &Rigidbody::getCategoryBitsFilter, &Rigidbody::setCategoryBitsFilter)
        .addProperty("maskBitsFilter", &Rigidbody::getMaskBitsFilter, &Rigidbody::setMaskBitsFilter)
        .addProperty("allowSleeping", &Rigidbody::isAllowSleeping, &Rigidbody::setAllowSleeping)
        .addProperty("friction", &Rigidbody::getFriction, &Rigidbody::setFriction)
        .addProperty("restitution", &Rigidbody::getRestitution, &Rigidbody::setRestitution)
        .addProperty("buoyancy", &Rigidbody::getBuoyancy, &Rigidbody::setBuoyancy)
        .addProperty("waterDrag", &Rigidbody::getWaterDrag, &Rigidbody::setWaterDrag)
        .addProperty("waterAngularDrag", &Rigidbody::getWaterAngularDrag, &Rigidbody::setWaterAngularDrag)
        .addProperty("position", &Rigidbody::getPosition, (void(Rigidbody::*)(Vector3))&Rigidbody::setPosition)
        .addFunction("getPositionXYZ", +[](lua_State* L) -> int {
            return gameobjectlua::luaPushXYZ(L, gameobjectlua::luaNumericSelf<Rigidbody>(L)->getPosition());
        })
        .addProperty("rotation", &Rigidbody::getRotation, (void(Rigidbody::*)(Quaternion))&Rigidbody::setRotation)
        // S96 WP-C: teleports that may slide, Unity's MovePosition / MoveRotation / Move, and
        // colliders joining an ancestor's body
        .addFunction("setPosition", +[](Rigidbody* self, Vector3 position, std::optional<bool> interpolate) {
            self->setPosition(position, interpolate.value_or(false));
        })
        .addFunction("setRotation", +[](Rigidbody* self, Quaternion rotation, std::optional<bool> interpolate) {
            self->setRotation(rotation, interpolate.value_or(false));
        })
        .addFunction("movePosition", &Rigidbody::movePosition)
        .addFunction("moveRotation", &Rigidbody::moveRotation)
        .addFunction("movePositionAndRotation", &Rigidbody::movePositionAndRotation)
        .addProperty("attachToParentBody", &Rigidbody::isAttachToParentBody, &Rigidbody::setAttachToParentBody)
        .addProperty("attachedRigidbody", +[](const Rigidbody* self) -> std::optional<Rigidbody> {
            const Entity body = self->getAttachedBody();
            if (body == NULL_ENTITY) return std::nullopt;
            return Rigidbody(self->getScene(), body);
        })
        .addProperty("linearVelocity", &Rigidbody::getLinearVelocity, &Rigidbody::setLinearVelocity)
        .addFunction("getLinearVelocityXYZ", +[](lua_State* L) -> int {
            return gameobjectlua::luaPushXYZ(L, gameobjectlua::luaNumericSelf<Rigidbody>(L)->getLinearVelocity());
        })
        // sets linearVelocity from numbers
        .addFunction("setLinearVelocityXYZ", +[](Rigidbody* self, float x, float y, float z) {
            self->setLinearVelocity(Vector3(x, y, z));
        })
        .addFunction("setLinearVelocityClamped", &Rigidbody::setLinearVelocityClamped)
        .addProperty("angularVelocity", &Rigidbody::getAngularVelocity, &Rigidbody::setAngularVelocity)
        .addFunction("setAngularVelocityClamped", &Rigidbody::setAngularVelocityClamped)
        .addFunction("getPointVelocityCOM", &Rigidbody::getPointVelocityCOM)
        .addFunction("getPointVelocity", &Rigidbody::getPointVelocity)
        .addFunction("getAccumulatedForce", &Rigidbody::getAccumulatedForce)
        .addFunction("getAccumulatedTorque", &Rigidbody::getAccumulatedTorque)
        .addFunction("getInverseInertia", &Rigidbody::getInverseInertia)
        .addFunction("applyForce", 
            luabridge::overload<const Vector3&>(&Rigidbody::applyForce),
            luabridge::overload<const Vector3&, const Vector3&>(&Rigidbody::applyForce))
        // applyForce with numbers: at the centre of mass, or at the world point
        .addFunction("applyForceXYZ",
            +[](Rigidbody* self, float forceX, float forceY, float forceZ) { self->applyForce(Vector3(forceX, forceY, forceZ)); },
            +[](Rigidbody* self, float forceX, float forceY, float forceZ, float pointX, float pointY, float pointZ) {
                self->applyForce(Vector3(forceX, forceY, forceZ), Vector3(pointX, pointY, pointZ)); })
        .addFunction("applyTorque", &Rigidbody::applyTorque)
        .addFunction("applyImpulse", 
            luabridge::overload<const Vector3&>(&Rigidbody::applyImpulse),
            luabridge::overload<const Vector3&, const Vector3&>(&Rigidbody::applyImpulse))
        .addFunction("applyAngularImpulse", &Rigidbody::applyAngularImpulse)
        .addFunction("applyBuoyancyImpulse", &Rigidbody::applyBuoyancyImpulse)
        .addFunction("getCenterOfMassPosition", &Rigidbody::getCenterOfMassPosition)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Joint3D, EntityHandle>("Joint3D")
        .addConstructor <void (Scene*), void (Scene*, Entity)> ()
        .addProperty("gameObject", &Joint3D::getGameObject)
        // GameObject.destroy of the joint's GameObject, after delay seconds
        .addFunction("destroy", +[](Joint3D* self, std::optional<float> delay) { self->destroy(delay.value_or(0.0f)); })
        // as before local anchors: world points and axes, the other fields as Jolt had them
        .addFunction("setFixedJoint", &Joint3D::setFixedJoint)
        .addFunction("setDistanceJoint",
            luabridge::overload<Entity, Entity>(&Joint3D::setDistanceJoint),
            luabridge::overload<Entity, Entity, Vector3, Vector3>(&Joint3D::setDistanceJoint))
        .addFunction("setPointJoint", &Joint3D::setPointJoint)
        .addFunction("setHingeJoint", &Joint3D::setHingeJoint)
        .addFunction("setConeJoint", &Joint3D::setConeJoint)
        .addFunction("setPrismaticJoint", &Joint3D::setPrismaticJoint)
        .addFunction("setSwingTwistJoint", &Joint3D::setSwingTwistJoint)
        .addFunction("setSixDOFJoint", &Joint3D::setSixDOFJoint)
        .addFunction("setPathJoint", &Joint3D::setPathJoint)
        .addFunction("setGearJoint", &Joint3D::setGearJoint)
        .addFunction("setRackAndPinionJoint", &Joint3D::setRackAndPinionJoint)
        .addFunction("setPulleyJoint", &Joint3D::setPulleyJoint)
        .addFunction("getType", &Joint3D::getType)
        .addProperty("enabled", &Joint3D::isEnabled, &Joint3D::setEnabled)
        // the body the joint is on (Unity: the joint's Rigidbody) and the connected one; set with
        // a GameObject, a Rigidbody or nil (bodyB nil: held to the world, LOCAL joints)
        .addProperty("bodyA",
            +[](const Joint3D* self) { return luaJoint3DBody(self, self->getBodyA()); },
            +[](Joint3D* self, luabridge::LuaRef value) { self->setBodyA(luaJoint3DBodyArg(self, value, value.state(), "bodyA")); })
        .addProperty("bodyB",
            +[](const Joint3D* self) { return luaJoint3DBody(self, self->getBodyB()); },
            +[](Joint3D* self, luabridge::LuaRef value) { self->setBodyB(luaJoint3DBodyArg(self, value, value.state(), "bodyB")); })
        .addProperty("connectedBody",
            +[](const Joint3D* self) { return luaJoint3DBody(self, self->getBodyB()); },
            +[](Joint3D* self, luabridge::LuaRef value) { self->setBodyB(luaJoint3DBodyArg(self, value, value.state(), "connectedBody")); })
        .addProperty("type", &Joint3D::getType, &Joint3D::setType)
        .addProperty("anchorSpace", &Joint3D::getAnchorSpace, &Joint3D::setAnchorSpace)
        .addProperty("anchor", &Joint3D::getAnchor, &Joint3D::setAnchor)
        .addProperty("anchorA", &Joint3D::getAnchorA, &Joint3D::setAnchorA)
        .addProperty("anchorB", &Joint3D::getAnchorB, &Joint3D::setAnchorB)
        .addProperty("connectedAnchor", &Joint3D::getAnchorB, &Joint3D::setAnchorB)
        .addProperty("autoAnchors", &Joint3D::isAutoAnchors, &Joint3D::setAutoAnchors)
        .addProperty("autoConfigureConnectedAnchor", &Joint3D::isAutoAnchors, &Joint3D::setAutoAnchors)
        .addProperty("axis", &Joint3D::getAxis, &Joint3D::setAxis)
        .addProperty("normal", &Joint3D::getNormal, &Joint3D::setNormal)
        .addProperty("secondaryAxis", &Joint3D::getNormal, &Joint3D::setNormal)
        .addProperty("twistAxis", &Joint3D::getTwistAxis, &Joint3D::setTwistAxis)
        .addProperty("planeAxis", &Joint3D::getPlaneAxis, &Joint3D::setPlaneAxis)
        .addProperty("swingAxis", &Joint3D::getPlaneAxis, &Joint3D::setPlaneAxis)
        .addProperty("axisX", &Joint3D::getAxisX, &Joint3D::setAxisX)
        .addProperty("axisY", &Joint3D::getAxisY, &Joint3D::setAxisY)
        .addProperty("swingType", &Joint3D::getSwingType, &Joint3D::setSwingType)
        .addProperty("xMotion", &Joint3D::getXMotion, &Joint3D::setXMotion)
        .addProperty("yMotion", &Joint3D::getYMotion, &Joint3D::setYMotion)
        .addProperty("zMotion", &Joint3D::getZMotion, &Joint3D::setZMotion)
        .addProperty("angularXMotion", &Joint3D::getAngularXMotion, &Joint3D::setAngularXMotion)
        .addProperty("angularYMotion", &Joint3D::getAngularYMotion, &Joint3D::setAngularYMotion)
        .addProperty("angularZMotion", &Joint3D::getAngularZMotion, &Joint3D::setAngularZMotion)
        .addProperty("linearLimitMin", &Joint3D::getLinearLimitMin, &Joint3D::setLinearLimitMin)
        .addProperty("linearLimitMax", &Joint3D::getLinearLimitMax, &Joint3D::setLinearLimitMax)
        .addProperty("angularLimitMin", &Joint3D::getAngularLimitMin, &Joint3D::setAngularLimitMin)
        .addProperty("angularLimitMax", &Joint3D::getAngularLimitMax, &Joint3D::setAngularLimitMax)
        .addProperty("enableCollision", &Joint3D::isEnableCollision, &Joint3D::setEnableCollision)
        .addProperty("breakForce", &Joint3D::getBreakForce, &Joint3D::setBreakForce)
        .addProperty("breakTorque", &Joint3D::getBreakTorque, &Joint3D::setBreakTorque)
        .addProperty("breakAction", &Joint3D::getBreakAction, &Joint3D::setBreakAction)
        .addProperty("useLimits", &Joint3D::isUseLimits, &Joint3D::setUseLimits)
        .addProperty("limitsMin", &Joint3D::getLimitsMin, &Joint3D::setLimitsMin)
        .addProperty("limitsMax", &Joint3D::getLimitsMax, &Joint3D::setLimitsMax)
        .addProperty("limitsSpringFrequency", &Joint3D::getLimitsSpringFrequency, &Joint3D::setLimitsSpringFrequency)
        .addProperty("limitsSpringDamping", &Joint3D::getLimitsSpringDamping, &Joint3D::setLimitsSpringDamping)
        .addProperty("useMotor", &Joint3D::isUseMotor, &Joint3D::setUseMotor)
        .addProperty("motorTargetVelocity", &Joint3D::getMotorTargetVelocity, &Joint3D::setMotorTargetVelocity)
        .addProperty("motorMaxForce", &Joint3D::getMotorMaxForce, &Joint3D::setMotorMaxForce)
        .addProperty("useSpring", &Joint3D::isUseSpring, &Joint3D::setUseSpring)
        .addProperty("springStiffness", &Joint3D::getSpringStiffness, &Joint3D::setSpringStiffness)
        .addProperty("springDamper", &Joint3D::getSpringDamper, &Joint3D::setSpringDamper)
        .addProperty("springTargetPosition", &Joint3D::getSpringTargetPosition, &Joint3D::setSpringTargetPosition)
        .addProperty("maxFriction", &Joint3D::getMaxFriction, &Joint3D::setMaxFriction)
        .addProperty("minDistance", &Joint3D::getMinDistance, &Joint3D::setMinDistance)
        .addProperty("maxDistance", &Joint3D::getMaxDistance, &Joint3D::setMaxDistance)
        .addProperty("coneHalfAngle", &Joint3D::getConeHalfAngle, &Joint3D::setConeHalfAngle)
        .addProperty("normalHalfConeAngle", &Joint3D::getNormalHalfConeAngle, &Joint3D::setNormalHalfConeAngle)
        // Unity swing1Limit turns about the swing axis (planeAxis): Jolt's normal half cone
        .addProperty("swing1Limit", &Joint3D::getNormalHalfConeAngle, &Joint3D::setNormalHalfConeAngle)
        .addProperty("planeHalfConeAngle", &Joint3D::getPlaneHalfConeAngle, &Joint3D::setPlaneHalfConeAngle)
        .addProperty("swing2Limit", &Joint3D::getPlaneHalfConeAngle, &Joint3D::setPlaneHalfConeAngle)
        .addProperty("twistMinAngle", &Joint3D::getTwistMinAngle, &Joint3D::setTwistMinAngle)
        .addProperty("lowTwistLimit", &Joint3D::getTwistMinAngle, &Joint3D::setTwistMinAngle)
        .addProperty("twistMaxAngle", &Joint3D::getTwistMaxAngle, &Joint3D::setTwistMaxAngle)
        .addProperty("highTwistLimit", &Joint3D::getTwistMaxAngle, &Joint3D::setTwistMaxAngle)
        .addProperty("motorTargetRotation", &Joint3D::getMotorTargetRotation, &Joint3D::setMotorTargetRotation)
        .addProperty("motorSpringFrequency", &Joint3D::getMotorSpringFrequency, &Joint3D::setMotorSpringFrequency)
        .addProperty("motorSpringDamping", &Joint3D::getMotorSpringDamping, &Joint3D::setMotorSpringDamping)
        .addProperty("useDrive", &Joint3D::isUseDrive, &Joint3D::setUseDrive)
        .addProperty("driveStiffness", &Joint3D::getDriveStiffness, &Joint3D::setDriveStiffness)
        .addProperty("driveDamping", &Joint3D::getDriveDamping, &Joint3D::setDriveDamping)
        .addProperty("angularDriveStiffness", &Joint3D::getAngularDriveStiffness, &Joint3D::setAngularDriveStiffness)
        .addProperty("angularDriveDamping", &Joint3D::getAngularDriveDamping, &Joint3D::setAngularDriveDamping)
        .addProperty("driveMaxForce", &Joint3D::getDriveMaxForce, &Joint3D::setDriveMaxForce)
        .addProperty("driveMaxTorque", &Joint3D::getDriveMaxTorque, &Joint3D::setDriveMaxTorque)
        .addProperty("targetPosition", &Joint3D::getTargetPosition, &Joint3D::setTargetPosition)
        .addProperty("targetRotation", &Joint3D::getTargetRotation, &Joint3D::setTargetRotation)
        .addProperty("targetVelocity", &Joint3D::getTargetVelocity, &Joint3D::setTargetVelocity)
        .addProperty("targetAngularVelocity", &Joint3D::getTargetAngularVelocity, &Joint3D::setTargetAngularVelocity)
        // read-outs of the live joint (0 without one): N, N m, angles in the engine's unit
        .addProperty("currentForce", &Joint3D::getCurrentForce)
        .addProperty("currentTorque", &Joint3D::getCurrentTorque)
        .addProperty("angle", &Joint3D::getAngle)
        .addProperty("velocity", &Joint3D::getVelocity)
        .addProperty("position", &Joint3D::getPosition)
        .addProperty("speed", &Joint3D::getSpeed)
        .addProperty("currentLength", &Joint3D::getCurrentLength)
        .addProperty("broken", &Joint3D::isBroken)
        .addProperty("live", &Joint3D::isLive)
        .endClass();

    // a character's ragdoll: animated (kinematic parts following the bones) or simulated
    luabridge::getGlobalNamespace(L)
        .deriveClass<Ragdoll, EntityHandle>("Ragdoll")
        .addConstructor <void (Scene*, Entity)> ()
        .addStaticFunction("create", &luaRagdollCreate)
        .addProperty("enabled", &Ragdoll::isEnabled, &Ragdoll::setEnabled)
        .addProperty("simulated", &Ragdoll::isSimulated, &Ragdoll::setSimulated)
        .addFunction("setSimulated", &Ragdoll::setSimulated)
        .addProperty("inheritVelocity", &Ragdoll::isInheritVelocity, &Ragdoll::setInheritVelocity)
        .addProperty("selfCollision", &Ragdoll::isSelfCollision, &Ragdoll::setSelfCollision)
        .addProperty("totalMass", &Ragdoll::getTotalMass, &Ragdoll::setTotalMass)
        .addProperty("root",
            +[](const Ragdoll* self) -> std::optional<GameObject> {
                Entity root = self->getRoot();
                if (root == NULL_ENTITY || !self->getScene()->isEntityCreated(root)) return std::nullopt;
                return GameObject(self->getScene(), root);
            },
            +[](Ragdoll* self, luabridge::LuaRef value) { self->setRoot(luaEntityArg(self->getScene(), value, value.state(), "Ragdoll.root")); })
        .addProperty("animator",
            +[](const Ragdoll* self) -> std::optional<GameObject> {
                Entity animator = self->getAnimator();
                if (animator == NULL_ENTITY || !self->getScene()->isEntityCreated(animator)) return std::nullopt;
                return GameObject(self->getScene(), animator);
            },
            +[](Ragdoll* self, luabridge::LuaRef value) { self->setAnimator(luaEntityArg(self->getScene(), value, value.state(), "Ragdoll.animator")); })
        .addProperty("partCount", &Ragdoll::getPartCount)
        .addFunction("getParts", &Ragdoll::getParts)
        .addFunction("applyImpulse", &Ragdoll::applyImpulse)
        .addFunction("applyForce", &Ragdoll::applyForce)
        // RegisterEvent(self, ragdoll.onBeforeAnimatedRestore, "fn"): fn(entity) before a ragdoll
        // of the scene goes back to animated
        .addProperty("onBeforeAnimatedRestore", [] (Ragdoll* self, lua_State* L) { return &self->onBeforeAnimatedRestore(); }, [] (Ragdoll* self, lua_State* L) { self->onBeforeAnimatedRestore() = L; })
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<Contact3D>("Contact3D")
        .addFunction("getBaseOffset", &Contact3D::getBaseOffset)
        .addFunction("getWorldSpaceNormal", &Contact3D::getWorldSpaceNormal)
#if JASPERENGINE_SOUND_LAYER
        .addFunction("getApproachSpeed", &Contact3D::getApproachSpeed)
#endif
        .addFunction("getPenetrationDepth", &Contact3D::getPenetrationDepth)
        .addFunction("getColliderIndex1", &Contact3D::getColliderIndex1)
        .addFunction("getColliderIndex2", &Contact3D::getColliderIndex2)
        .addFunction("getContactPointCount", &Contact3D::getContactPointCount)
        .addFunction("getRelativeContactPointsOnA", &Contact3D::getRelativeContactPointsOnA)
        .addFunction("getRelativeContactPointsOnB", &Contact3D::getRelativeContactPointsOnB)
        .addProperty("combinedFriction", &Contact3D::getCombinedFriction, &Contact3D::setCombinedFriction)
        .addProperty("combinedRestitution", &Contact3D::getCombinedRestitution, &Contact3D::setCombinedRestitution)
        .addProperty("sensor", &Contact3D::isSensor, &Contact3D::setIsSensor)
        // the points of getRelativeContactPointsOnA / OnB
        .addProperty("numContactPoints", &Contact3D::getNumContactPoints)
        // delivered after the step (setters do nothing then)
        .addProperty("snapshot", &Contact3D::isSnapshot)
        // docs/specs/physics-gameplay-volumes.md R24: each side's part and physics material there
        .addFunction("getPart1", &Contact3D::getPart1)
        .addFunction("getPart2", &Contact3D::getPart2)
        .addFunction("getMaterial1", [] (const Contact3D* self) -> std::optional<PhysicsMaterial> { return luaMaterialResult(self->getMaterial1()); })
        .addFunction("getMaterial2", [] (const Contact3D* self) -> std::optional<PhysicsMaterial> { return luaMaterialResult(self->getMaterial2()); })
        .endClass();

    // physics-contacts: what onCollisionEnter / onTriggerEnter... get
    luabridge::getGlobalNamespace(L)
        .beginClass<ColliderRef>("Collider")
        .addProperty("gameObject", [] (const ColliderRef* self) -> std::optional<GameObject> { return luaColliderGameObject(*self); })
        .addProperty("rigidbody", [] (const ColliderRef* self) -> std::optional<Rigidbody> { return self->hasRigidbody() ? std::optional<Rigidbody>(self->getRigidbody()) : std::nullopt; })
        .addProperty("attachedRigidbody", [] (const ColliderRef* self) -> std::optional<Rigidbody> { return self->hasRigidbody() ? std::optional<Rigidbody>(self->getRigidbody()) : std::nullopt; })
        .addProperty("index", &ColliderRef::getIndex)
        .addProperty("type", &ColliderRef::getType)
        .addProperty("isTrigger", &ColliderRef::isTrigger)
        .addProperty("tag", &ColliderRef::getTag)
        .addFunction("compareTag", &ColliderRef::compareTag)
        .addProperty("receiver", [] (const ColliderRef* self) -> std::optional<GameObject> { return luaColliderReceiver(*self); })
        .addFunction("isValid", &ColliderRef::isValid)
        .addFunction("__eq", [] (const ColliderRef* self, const ColliderRef* other) { return other && *self == *other; })
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<ContactPoint>("ContactPoint")
        .addProperty("point", &ContactPoint::getPoint)
        .addProperty("normal", &ContactPoint::getNormal)
        .addProperty("separation", &ContactPoint::getSeparation)
        .addProperty("impulse", &ContactPoint::getImpulse)
        .addProperty("thisCollider", &ContactPoint::getThisCollider)
        .addProperty("otherCollider", &ContactPoint::getOtherCollider)
        // docs/specs/physics-gameplay-volumes.md R24: the parts touching here and their materials
        .addProperty("thisPart", [] (const ContactPoint* self) { return self->thisPart; })
        .addProperty("otherPart", [] (const ContactPoint* self) { return self->otherPart; })
        .addProperty("thisMaterial", [] (const ContactPoint* self) -> std::optional<PhysicsMaterial> { return luaMaterialResult(self->getThisMaterial()); })
        .addProperty("otherMaterial", [] (const ContactPoint* self) -> std::optional<PhysicsMaterial> { return luaMaterialResult(self->getOtherMaterial()); })
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<Collision>("Collision")
        .addProperty("gameObject", [] (const Collision* self) -> std::optional<GameObject> { return luaColliderGameObject(self->otherCollider); })
        .addProperty("collider", &Collision::getCollider)
        .addProperty("rigidbody", [] (const Collision* self) -> std::optional<Rigidbody> { return self->otherCollider.hasRigidbody() ? std::optional<Rigidbody>(self->getRigidbody()) : std::nullopt; })
        .addProperty("thisCollider", &Collision::getThisCollider)
        .addProperty("thisRigidbody", [] (const Collision* self) -> std::optional<Rigidbody> { return self->thisCollider.hasRigidbody() ? std::optional<Rigidbody>(self->getThisRigidbody()) : std::nullopt; })
        .addProperty("impulse", &Collision::getImpulse)
        .addProperty("relativeVelocity", &Collision::getRelativeVelocity)
        .addProperty("otherPart", [] (const Collision* self) { return self->otherPart; })
        .addProperty("otherMaterial", [] (const Collision* self) -> std::optional<PhysicsMaterial> { return luaMaterialResult(self->getOtherMaterial()); })
        .addProperty("contactCount", &Collision::getContactCount)
        .addFunction("getContact", &luaGetContact<Collision>)
        .addProperty("contacts", [] (const Collision* self, lua_State* L) -> luabridge::LuaRef { return luaContactsTable(self, L); })
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<CollideShapeResult3D>("CollideShapeResult3D")
        .addFunction("getContactPointOnA", &CollideShapeResult3D::getContactPointOnA)
        .addFunction("getContactPointOnB", &CollideShapeResult3D::getContactPointOnB)
        .addFunction("getPenetrationAxis", &CollideShapeResult3D::getPenetrationAxis)
        .addFunction("getColliderIndex1", &CollideShapeResult3D::getColliderIndex1)
        .addFunction("getColliderIndex2", &CollideShapeResult3D::getColliderIndex2)
        .endClass();
#endif
#endif //DISABLE_LUA_BINDINGS
}
