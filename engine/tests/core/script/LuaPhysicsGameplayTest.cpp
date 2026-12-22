// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The physics gameplay volumes in Lua (docs/specs/physics-gameplay-volumes.md R4, R23, R33, AC7):
// Physics.solveLaunch / predictTrajectory and their 2D forms, the Launch Pad and effector
// components through GameObject, the controllers' effector fields, RaycastHit.physicsMaterial and
// Physics.debugDrawColor.

#include "Engine.h"
#include "Scene.h"
#include "component/CharacterControllerComponent.h"
#include "component/EffectorComponents.h"
#include "component/LaunchPadComponent.h"
#include "component/RigidbodyComponent.h"
#include "component/Transform.h"
#include "object/GameObject.h"
#include "physics/PhysicsMaterial.h"
#include "pool/PhysicsMaterialPool.h"
#include "registry/PhysicsLayers.h"
#include "script/LuaBinding.h"
#include "subsystem/PhysicsSystem.h"
#include "subsystem/RenderSystem.h"
#include "TempDir.h"
#include "../ecs/EcsTestUtil.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <gtest/gtest.h>

#include <fstream>
#include <memory>
#include <string>

namespace LuaPhysicsGameplayTest_cpp {

using namespace jasperengine;

namespace {

    std::string runGameplayLua(lua_State* L, const std::string& code){
        if (luaL_loadstring(L, code.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        return std::string();
    }

    struct GameplayScene{
        std::unique_ptr<Scene> scene = std::make_unique<Scene>();

        GameplayScene(){
            test::disableSubSystems(*scene);
            scene->getScheduler().setEnabled("PhysicsSystem", true);
            scene->getSystem<PhysicsSystem>()->setGravity3D(0.0f, -9.81f, 0.0f);
        }

        Entity box(Vector3 position, Vector3 size, const std::string& material = ""){
            const Entity entity = test::makeTransformEntity(*scene);
            Transform& transform = scene->getComponent<Transform>(entity);
            transform.position = position;
            transform.needUpdate = true;
            RigidbodyComponent rigidbody;
            rigidbody.type = BodyType::STATIC;
            rigidbody.colliders.resize(1);
            rigidbody.colliders[0].type = Collider3DType::BOX;
            rigidbody.colliders[0].width = size.x;
            rigidbody.colliders[0].height = size.y;
            rigidbody.colliders[0].depth = size.z;
            rigidbody.colliders[0].material = material;
            scene->addComponent<RigidbodyComponent>(entity, rigidbody);
            return entity;
        }

        void step(){
            auto transforms = scene->getComponentArray<Transform>();
            for (size_t i = 0; i < transforms->size(); i++){
                Transform& transform = transforms->getComponentFromIndex(i);
                if (transform.needUpdate)
                    scene->getSystem<RenderSystem>()->updateTransform(transform, transforms->getEntity(i));
            }
            scene->fixedUpdate(1.0f / 60.0f);
        }
    };

}

TEST(LuaPhysicsGameplay, SolveLaunchAndItsMinimumSpeed){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    EXPECT_EQ(runGameplayLua(L,
        "local g = Vector3(0, -9.81, 0)\n"
        "local v, t = Physics.solveLaunch(Vector3(0, 0, 0), Vector3(10, 0, 0), {flightTime = 2, gravity = g})\n"
        "assert(math.abs(t - 2) < 1e-5, 'flight time ' .. tostring(t))\n"
        "assert(math.abs(v.x - 5) < 1e-3 and math.abs(v.y - 9.81) < 1e-3, 'velocity')\n"
        "local low, lt = Physics.solveLaunch(Vector3(0, 0, 0), Vector3(10, 0, 0), {speed = 12, arc = 'low', gravity = g})\n"
        "local high, ht = Physics.solveLaunch(Vector3(0, 0, 0), Vector3(10, 0, 0), {speed = 12, arc = 'high', gravity = g})\n"
        "assert(math.abs(low:length() - 12) < 0.02 and math.abs(high:length() - 12) < 0.02, 'speed kept')\n"
        "assert(lt < ht, 'the low arc is the shorter flight')\n"
        "local none, minSpeed = Physics.solveLaunch(Vector3(0, 0, 0), Vector3(30, 0, 0), {speed = 5, gravity = g})\n"
        "assert(none == nil, 'out of reach')\n"
        "assert(math.abs(minSpeed - math.sqrt(9.81 * 30)) < 0.05, 'least speed ' .. tostring(minSpeed))\n"
        "local v2 = Physics2D.solveLaunch(Vector2(0, 0), Vector2(640, 0), {flightTime = 1, gravity = Vector2(0, -640)})\n"
        "assert(math.abs(v2.x - 640) < 1e-2 and math.abs(v2.y - 320) < 1e-2, '2D in points')\n"
        "local ok = pcall(Physics.solveLaunch, Vector3(0, 0, 0), Vector3(1, 0, 0), {speed = 1, flightTime = 1})\n"
        "assert(not ok, 'one of flightTime and speed')\n"), "");
}

TEST(LuaPhysicsGameplay, PredictTrajectoryHitsAndRaycastHitMaterial){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    test::TempDir dir;
    PhysicsMaterialData data;
    data.friction = 0.9f;
    const std::string path = dir.file("stone.physicsmaterial").generic_string();
    std::ofstream(path) << physicsmaterial::write(data);
    GameplayScene world;
    const Entity wall = world.box(Vector3(10, 0, 0), Vector3(1, 20, 20), path);
    world.step();
    luabridge::setGlobal(L, world.scene.get(), "gameplayScene");
    luabridge::setGlobal(L, (unsigned int)wall, "gameplayWall");
    luabridge::setGlobal(L, path, "gameplayStone");
    EXPECT_EQ(runGameplayLua(L,
        "local points, hit, time = Physics.predictTrajectory(gameplayScene, Vector3(0, 0, 0), Vector3(10, 5, 0), {maxTime = 3})\n"
        "assert(hit ~= nil, 'the wall')\n"
        "assert(hit.body == gameplayWall)\n"
        "assert(math.abs(time - 0.95) < 0.02, 'time ' .. tostring(time))\n"
        "assert(#points > 2)\n"
        "assert(hit.physicsMaterial ~= nil and hit.physicsMaterial.path == gameplayStone, 'the material hit')\n"
        "assert(hit.part == -1)\n"
        "local ray = Physics.raycast(gameplayScene, Vector3(0, 0, 0), Vector3(1, 0, 0), 20)\n"
        "assert(ray and ray.physicsMaterial and math.abs(ray.physicsMaterial.friction - 0.9) < 1e-5)\n"
        "local points2, hit2, time2 = Physics2D.predictTrajectory(gameplayScene, Vector2(0, 0), Vector2(640, 320),\n"
        "  {maxTime = 1, gravity = Vector2(0, -640), timeStep = 1 / 60})\n"
        "assert(hit2 == nil, 'nothing 2D in the scene')\n"
        "assert(#points2 == 61 and math.abs(time2 - 1) < 1e-4, 'one point a step ' .. #points2 .. ' ' .. tostring(time2))\n"
        "assert(math.abs(points2[#points2].x - 640) < 0.5, 'x ' .. points2[#points2].x)\n"), "");
    PhysicsMaterialPool::invalidate(path);
}

TEST(LuaPhysicsGameplay, ComponentsAndControllerFields){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    GameplayScene world;
    GameObject holder(world.scene.get());
    GameObject walker(world.scene.get());
    world.scene->addComponent<CharacterControllerComponent>(walker.getEntity(), CharacterControllerComponent{});
    luabridge::setGlobal(L, &holder, "gameplayHolder");
    luabridge::setGlobal(L, world.scene.get(), "gameplayScene");
    luabridge::setGlobal(L, (unsigned int)walker.getEntity(), "gameplayWalker");
    EXPECT_EQ(runGameplayLua(L,
        "local pad = gameplayHolder:addLaunchPad()\n"
        "assert(pad.mode == LaunchMode.FIXED_FLIGHT_TIME)\n"
        "pad.mode = LaunchMode.FIXED_SPEED_HIGH_ARC\n"
        "pad.speed = 20\n"
        "pad.targetOffset = Vector3(0, 1, 12)\n"
        "pad.refireDelay = 2\n"
        "pad.onLaunched = function(entity, velocity) end\n"
        "assert(gameplayHolder:getLaunchPad().speed == 20)\n"
        "local area = gameplayHolder:addAreaEffector()\n"
        "area.forceMagnitude = 30\n"
        "area.forceTarget = EffectorForceTarget.COLLIDER\n"
        "area.useColliderMask = true\n"
        "assert(#area.bodies == 0)\n"
        "local belt = gameplayHolder:addSurfaceEffector()\n"
        "belt.speed = 4\n"
        "belt.direction = Vector3(0, 0, 1)\n"
        "gameplayHolder:removeSurfaceEffector()\n"
        "assert(gameplayHolder:getSurfaceEffector() == nil)\n"
        "local area2 = gameplayHolder:addAreaEffector2D()\n"
        "area2.forceAngle = 45\n"
        "local controller = CharacterController(gameplayScene, gameplayWalker)\n"
        "assert(controller.affectedByEffectors == false)\n"
        "controller.affectedByEffectors = true\n"
        "controller.externalVelocity = Vector3(1, 2, 3)\n"
        "assert(controller.isLaunched == false)\n"
        "Physics.debugDrawColor = PhysicsDebugColor.PHYSICS_MATERIAL\n"
        "assert(Physics.debugDrawColor == PhysicsDebugColor.PHYSICS_MATERIAL)\n"
        "Physics.debugDrawColor = PhysicsDebugColor.BODY_TYPE\n"), "");
    const LaunchPadComponent& pad = world.scene->getComponent<LaunchPadComponent>(holder.getEntity());
    EXPECT_EQ(pad.mode, LaunchMode::FIXED_SPEED_HIGH_ARC);
    EXPECT_FLOAT_EQ(pad.speed, 20.0f);
    EXPECT_FLOAT_EQ(pad.targetOffset.z, 12.0f);
    EXPECT_TRUE(pad.onLaunched.hasSubscribers());
    const AreaEffectorComponent& area = world.scene->getComponent<AreaEffectorComponent>(holder.getEntity());
    EXPECT_FLOAT_EQ(area.forceMagnitude, 30.0f);
    EXPECT_EQ(area.forceTarget, EffectorForceTarget::COLLIDER);
    EXPECT_TRUE(area.useColliderMask);
    EXPECT_EQ(world.scene->findComponent<SurfaceEffectorComponent>(holder.getEntity()), nullptr);
    EXPECT_FLOAT_EQ(world.scene->getComponent<AreaEffector2DComponent>(holder.getEntity()).forceAngle, 45.0f);
    const CharacterControllerComponent& controller = world.scene->getComponent<CharacterControllerComponent>(walker.getEntity());
    EXPECT_TRUE(controller.affectedByEffectors);
    EXPECT_FLOAT_EQ(controller.externalVelocity.z, 3.0f);
    world.scene->getComponent<LaunchPadComponent>(holder.getEntity()).onLaunched.clear();
}

}
