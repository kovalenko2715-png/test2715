// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Lua garbage of per-frame binding calls, measured with collectgarbage("count") while the
// collector is stopped: the numeric getters of GameObject, Rigidbody2D and Rigidbody (#415, #436),
// Rigidbody2D's contact counts (#435) and Scene's bulk transforms (#104,
// docs/specs/lua-bulk-transforms.md) leave none once warm, where the Vector properties and the
// contact lists they stand in for make a userdata or a table per call (checked too, so the
// measure is known to see an allocation).

#include "Scene.h"
#include "component/Transform.h"
#include "script/LuaBinding.h"
#include "../ecs/EcsTestUtil.h"
#include "../physics/QueryCityTestUtil.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

namespace LuaAllocationTest_cpp {

using namespace jasperengine;
using jasperengine::test::makeTransformEntity;

namespace {

    // garbage(f [, n]): the bytes n calls of f (1000) leave, after a warm-up at the same stack layout
    const char* const kGarbagePrelude = R"lua(
        local function garbage(f, n)
            collectgarbage("collect")
            collectgarbage("stop")
            -- after the collect: a full collection shrinks the Lua stack and the call infos, which the
            -- first nested call regrows. The warm-up calls run where the measured ones do: inside the
            -- loop, with `before` already on the stack (a call made a few slots lower could fit in the
            -- shrunk stack that a measured call then doubles, once: what the tests before this one leave
            -- decides where the stack ends)
            local before
            for _ = 1, 2 do f() end
            before = collectgarbage("count")
            for _ = 1, n or 1000 do f() end
            local after = collectgarbage("count")
            collectgarbage("restart")
            return (after - before) * 1024
        end
    )lua";

    std::string runAllocationLua(lua_State* L, const std::string& code){
        const std::string chunk = std::string(kGarbagePrelude) + code;
        if (luaL_loadstring(L, chunk.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            // a failed assert leaves the collector stopped
            lua_gc(L, LUA_GCRESTART, 0);
            return error;
        }
        return std::string();
    }

    void setEntityGlobal(lua_State* L, const char* name, Entity entity){
        lua_pushinteger(L, (lua_Integer)entity);
        lua_setglobal(L, name);
    }

    void clearGlobal(lua_State* L, const char* name){
        lua_pushnil(L);
        lua_setglobal(L, name);
    }

}

// #415: position, scale and world position as numbers; setPosition / setScale (optional and
// arity-only overloads) make no error table
TEST(LuaAllocation, GameObjectNumericGettersMakeNoGarbage){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    const Entity parent = makeTransformEntity(scene);
    const Entity child = makeTransformEntity(scene, parent);
    const Entity bare = scene.createEntity();
    luabridge::setGlobal(L, &scene, "allocScene");
    setEntityGlobal(L, "PARENT", parent);
    setEntityGlobal(L, "CHILD", child);
    setEntityGlobal(L, "BARE", bare);

    EXPECT_EQ(runAllocationLua(L, R"lua(
        local parent = GameObject(allocScene, PARENT)
        local go = GameObject(allocScene, CHILD)
        parent:setPosition(10, 0, 0)
        go:setPosition(1, 2, 3)
        go:setScale(4, 5, 6)
        local x, y, z = go:getPositionXYZ()
        assert(x == 1 and y == 2 and z == 3, "position " .. tostring(x) .. " " .. tostring(y) .. " " .. tostring(z))
        x, y, z = go:getScaleXYZ()
        assert(x == 4 and y == 5 and z == 6, "scale")
        x, y, z = go:getWorldPositionXYZ()
        local world = go:getWorldPosition()
        assert(x == world.x and y == world.y and z == world.z and x == 11, "world position " .. tostring(x))
        local bare = GameObject(allocScene, BARE)
        assert(bare:getPositionXYZ() == nil and bare.position == nil, "no Transform: nil, as the property")
        assert(not pcall(GameObject.getPositionXYZ, allocScene), "a Scene is no GameObject")

        assert(garbage(function() local a, b, c = go:getPositionXYZ() end) == 0, "getPositionXYZ")
        assert(garbage(function() local a, b, c = go:getScaleXYZ() end) == 0, "getScaleXYZ")
        assert(garbage(function() local a, b, c = go:getWorldPositionXYZ() end) == 0, "getWorldPositionXYZ")
        assert(garbage(function() go:setPosition(1, 2, 3) end) == 0, "setPosition(x, y, z)")
        assert(garbage(function() go:setPosition(1, 2) end) == 0, "setPosition(x, y)")
        assert(garbage(function() go:setScale(2) end) == 0, "setScale(s)")
        assert(garbage(function() go:setScale(1, 2, 3) end) == 0, "setScale(x, y, z): the second overload")
        assert(garbage(function() local p = go.position end) > 0, "the position property makes a Vector3")
    )lua"), "");

    clearGlobal(L, "allocScene");
}

#ifdef JASPERENGINE_PHYSICS_2D
// #436, #435: a body resting on the ground reads its pose and velocity as numbers and counts its
// contacts without a Contact2D table
TEST(LuaAllocation, Rigidbody2DNumbersAndContactsMakeNoGarbage){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    std::unique_ptr<Scene> owner;
    Scene& scene = *test::newPhysicsScene(owner);
    PhysicsSystem* physics = scene.getSystem<PhysicsSystem>().get();
    physics->setPointsToMeterScale2D(64.0f);
    physics->setGravity2D(0.0f, -9.81f);
    auto box = [&](Vector2 position, Vector2 size, BodyType type, bool sensor){
        const Entity entity = test::placedEntity(scene, Vector3(position.x, position.y, 0.0f));
        Rigidbody2DComponent body;
        body.type = type;
        body.colliders.resize(1);
        body.colliders[0].type = Collider2DType::POLYGON;
        body.colliders[0].pointA = Vector2(-size.x * 0.5f, -size.y * 0.5f);
        body.colliders[0].pointB = Vector2(size.x * 0.5f, size.y * 0.5f);
        body.colliders[0].sensor = sensor;
        scene.addComponent<Rigidbody2DComponent>(entity, body);
        return entity;
    };
    box(Vector2(0.0f, -32.0f), Vector2(640.0f, 64.0f), BodyType::STATIC, false);
    const Entity crate = box(Vector2(0.0f, 40.0f), Vector2(64.0f, 64.0f), BodyType::DYNAMIC, false);
    const Entity floating = box(Vector2(0.0f, 600.0f), Vector2(64.0f, 64.0f), BodyType::DYNAMIC, false);
    const Entity sensor = box(Vector2(0.0f, 16.0f), Vector2(32.0f, 64.0f), BodyType::STATIC, true);
    test::stepScene(scene, 60);
    luabridge::setGlobal(L, &scene, "allocScene");
    setEntityGlobal(L, "CRATE", crate);
    setEntityGlobal(L, "FLOATING", floating);
    setEntityGlobal(L, "SENSOR", sensor);

    EXPECT_EQ(runAllocationLua(L, R"lua(
        local rb = Rigidbody2D(allocScene, CRATE)
        local x, y = rb:getPositionXY()
        local p = rb.position
        assert(x == p.x and y == p.y and y < 40, "position " .. tostring(x) .. " " .. tostring(y))
        rb:setLinearVelocityXY(3, -2)
        local vx, vy = rb:getLinearVelocityXY()
        local v = rb.linearVelocity
        assert(math.abs(vx - 3) < 1e-4 and math.abs(vy + 2) < 1e-4 and vx == v.x and vy == v.y, "velocity " .. vx .. " " .. vy)
        rb:setLinearVelocityXY(0, 0)

        local count = rb:getContactCount()
        assert(count >= 1 and count == #rb:getBodyContacts(), "body contacts " .. count .. " against " .. #rb:getBodyContacts())
        assert(rb:getContactCount(0) == #rb:getColliderContacts(0), "collider contacts")
        assert(rb:isTouching() and rb:isTouching(0), "resting on the ground")
        local air = Rigidbody2D(allocScene, FLOATING)
        assert(air:getContactCount() == 0 and not air:isTouching() and not air:isTouching(0), "in the air")
        local probe = Rigidbody2D(allocScene, SENSOR)
        assert(probe:getContactCount(0) == 0 and not probe:isTouching(0), "a sensor has no contacts")
        assert(not pcall(rb.getContactCount, rb, 5), "an index out of range raises")
        assert(not pcall(Rigidbody2D.getPositionXY, allocScene), "a Scene is no Rigidbody2D")

        assert(garbage(function() local a, b = rb:getPositionXY() end) == 0, "getPositionXY")
        assert(garbage(function() local a, b = rb:getLinearVelocityXY() end) == 0, "getLinearVelocityXY")
        assert(garbage(function() rb:setLinearVelocityXY(0, 0) end) == 0, "setLinearVelocityXY")
        assert(garbage(function() rb:applyForceXY(0, 0, x, y) end) == 0, "applyForceXY")
        assert(garbage(function() rb:applyForceToCenterXY(0, 0, false) end) == 0, "applyForceToCenterXY")
        assert(garbage(function() local n = rb:getContactCount() end) == 0, "getContactCount()")
        assert(garbage(function() local n = rb:getContactCount(0) end) == 0, "getContactCount(index)")
        assert(garbage(function() local b = rb:isTouching(0) end) == 0, "isTouching(index)")
        assert(garbage(function() local q = rb.position end) > 0, "the position property makes a Vector2")
        assert(garbage(function() local c = rb:getColliderContacts(0) end) > 0, "the contact list makes a table")
    )lua"), "");

    clearGlobal(L, "allocScene");
}
#endif

#ifdef JASPERENGINE_PHYSICS_3D
// #436: the 3D body's pose and velocity as numbers
TEST(LuaAllocation, RigidbodyNumbersMakeNoGarbage){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    std::unique_ptr<Scene> owner;
    Scene& scene = *test::newPhysicsScene(owner);
    const Entity entity = test::placedEntity(scene, Vector3(1.0f, 2.0f, 3.0f));
    RigidbodyComponent body;
    body.type = BodyType::DYNAMIC;
    body.colliders.resize(1);
    body.colliders[0].type = Collider3DType::SPHERE;
    body.colliders[0].radius = 0.5f;
    scene.addComponent<RigidbodyComponent>(entity, body);
    test::stepScene(scene, 1);
    luabridge::setGlobal(L, &scene, "allocScene");
    setEntityGlobal(L, "BODY", entity);

    EXPECT_EQ(runAllocationLua(L, R"lua(
        local rb = Rigidbody(allocScene, BODY)
        local x, y, z = rb:getPositionXYZ()
        local p = rb.position
        assert(x == p.x and y == p.y and z == p.z and math.abs(x - 1) < 1e-3, "position " .. tostring(x))
        rb:setLinearVelocityXYZ(1, 2, 3)
        local vx, vy, vz = rb:getLinearVelocityXYZ()
        assert(math.abs(vx - 1) < 1e-4 and math.abs(vy - 2) < 1e-4 and math.abs(vz - 3) < 1e-4, "velocity")
        local v = rb.linearVelocity
        assert(vx == v.x and vy == v.y and vz == v.z)
        assert(not pcall(Rigidbody.getPositionXYZ, allocScene), "a Scene is no Rigidbody")

        assert(garbage(function() local a, b, c = rb:getPositionXYZ() end) == 0, "getPositionXYZ")
        assert(garbage(function() local a, b, c = rb:getLinearVelocityXYZ() end) == 0, "getLinearVelocityXYZ")
        assert(garbage(function() rb:setLinearVelocityXYZ(1, 2, 3) end) == 0, "setLinearVelocityXYZ")
        assert(garbage(function() rb:applyForceXYZ(0, 1, 0) end) == 0, "applyForceXYZ at the centre")
        assert(garbage(function() rb:applyForceXYZ(0, 1, 0, x, y, z) end) == 0, "applyForceXYZ at a point")
        assert(garbage(function() local q = rb.position end) > 0, "the position property makes a Vector3")
    )lua"), "");

    clearGlobal(L, "allocScene");
}
#endif

// #104: Scene:setPositions / setRotations / setScales / getPositions over flat arrays
TEST(LuaAllocation, SceneBulkTransforms){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    std::vector<Entity> entities;
    lua_newtable(L);
    for (int i = 0; i < 100; i++){
        entities.push_back(makeTransformEntity(scene));
        scene.getComponent<Transform>(entities.back()).needUpdate = false;
        lua_pushinteger(L, (lua_Integer)entities.back());
        lua_rawseti(L, -2, i + 1);
    }
    lua_setglobal(L, "ENTITIES");
    setEntityGlobal(L, "BARE", scene.createEntity());
    luabridge::setGlobal(L, &scene, "allocScene");

    EXPECT_EQ(runAllocationLua(L, R"lua(
        local scene, ids = allocScene, ENTITIES
        local values, out = {}, {}
        for i = 1, #ids do
            values[3 * i - 2], values[3 * i - 1], values[3 * i] = i, 2 * i, 3 * i
        end
        assert(scene:setPositions(ids, values) == #ids)
        assert(scene:getPositions(ids, out) == #ids and #out == 3 * #ids)
        for i = 1, 3 * #ids do assert(out[i] == values[i], "out[" .. i .. "]") end
        local x, y, z = GameObject(scene, ids[5]):getPositionXYZ()
        assert(x == 5 and y == 10 and z == 15, "the GameObject's position")
        assert(scene:setScales(ids, values) == #ids)
        x, y, z = GameObject(scene, ids[7]):getScaleXYZ()
        assert(x == 7 and y == 14 and z == 21, "the GameObject's scale")
        local tick = scene:getChangeTick()
        assert(scene:setPositions(ids, values) == #ids)
        assert(#scene:findChangedEntities("Transform", tick) == 0, "the same values change nothing")
        values[4] = 99
        scene:setPositions(ids, values)
        local changed = scene:findChangedEntities("Transform", tick)
        assert(#changed == 1 and changed[1] == ids[2], "one changed: " .. #changed)
        values[4] = 2
        scene:setPositions(ids, values)
        assert(scene:setPositions({}, {}) == 0)

        local function fails(pattern, ...)
            local ok, err = pcall(...)
            assert(not ok and tostring(err):find(pattern, 1, true), "expected '" .. pattern .. "', got " .. tostring(err))
        end
        fails("values holds 2 numbers, 100 entities need 300", scene.setPositions, scene, ids, {1, 2})
        fails("entities[1] (" .. BARE .. ") has no Transform", scene.setPositions, scene, {BARE}, {1, 2, 3})
        fails("entities[1] is not an entity id", scene.setRotations, scene, {"one"}, {1, 2, 3})
        fails("values[2] is not a number", scene.setScales, scene, {ids[1]}, {1, "2", 3})
        fails("argument 2 (out) must be a table", scene.getPositions, scene, ids)
        fails("argument 1 (entities) must be a table", scene.setPositions, scene, 5, values)
        fails("call it with ':' on a Scene", scene.setPositions, ids, values)

        assert(garbage(function() scene:setPositions(ids, values) end) == 0, "setPositions")
        assert(garbage(function() scene:setRotations(ids, values) end) == 0, "setRotations")
        assert(garbage(function() scene:setScales(ids, values) end) == 0, "setScales")
        assert(garbage(function() scene:getPositions(ids, out) end) == 0, "getPositions")
        scene:setRotations(ids, values)
    )lua"), "");

    // what GameObject:setRotation(x, y, z) and the setters would have done
    for (size_t i = 0; i < entities.size(); i++){
        const Transform& transform = scene.getComponent<Transform>(entities[i]);
        const float n = (float)(i + 1);
        EXPECT_EQ(transform.rotation, Quaternion(n, 2.0f * n, 3.0f * n)) << i;
        EXPECT_EQ(transform.position, Vector3(n, 2.0f * n, 3.0f * n)) << i;
        EXPECT_TRUE(transform.needUpdate) << i;
    }

    clearGlobal(L, "allocScene");
    clearGlobal(L, "ENTITIES");
}

}  // namespace LuaAllocationTest_cpp
