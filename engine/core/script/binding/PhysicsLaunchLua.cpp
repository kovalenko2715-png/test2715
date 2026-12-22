// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Physics.solveLaunch / predictTrajectory and their Physics2D twins
// (docs/specs/physics-gameplay-volumes.md R4): the launch solver and the arc's first hit in Lua.
// Plain lua_CFunctions, as the other queries; an optional Scene first.

#include "script/binding/PhysicsQueriesLua.h"

#include "LuaBinding.h"
#include "lua.hpp"
#include "LuaBridge.h"
#include "LuaBridgeAddon.h"

#include "Engine.h"
#include "Scene.h"
#include "math/Ray.h"
#include "math/Vector2.h"
#include "math/Vector3.h"
#include "physics/LaunchSolver.h"
#include "physics/PhysicsVolumes.h"
#include "registry/PhysicsLayers.h"
#include "subsystem/PhysicsSystem.h"

#ifdef JASPERENGINE_PHYSICS_3D
#include "object/physics/Rigidbody.h"
#include "physics/PhysicsQueries3D.h"
#endif
#ifdef JASPERENGINE_PHYSICS_2D
#include "object/physics/Rigidbody2D.h"
#include "physics/PhysicsQueries2D.h"
#endif

#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

using namespace jasperengine;

namespace jasperengine::launchlua {

    // [scene,] at 1: the scene and the index of the first argument after it
    Scene* optionalScene(lua_State* L, int& first){
        first = 1;
        if (luabridge::isInstance<Scene*>(L, 1)){
            auto result = luabridge::get<Scene*>(L, 1);
            first = 2;
            if (result && result.value()){
                return result.value();
            }
        }
        return nullptr;
    }

    Vector3 vectorArg(lua_State* L, int index, const char* function, const char* name, bool is2D){
        if (is2D){
            if (luabridge::isInstance<Vector2>(L, index)){
                const Vector2 value = luabridge::get<Vector2>(L, index).value();
                return Vector3(value.x, value.y, 0.0f);
            }
            luaL_error(L, "%s: argument %d (%s) must be a Vector2", function, index, name);
            return Vector3();
        }
        if (luabridge::isInstance<Vector3>(L, index)){
            return luabridge::get<Vector3>(L, index).value();
        }
        luaL_error(L, "%s: argument %d (%s) must be a Vector3", function, index, name);
        return Vector3();
    }

    bool numberField(lua_State* L, int table, const char* field, const char* function, float& out){
        lua_getfield(L, table, field);
        if (lua_isnil(L, -1)){
            lua_pop(L, 1);
            return false;
        }
        if (!lua_isnumber(L, -1)){
            lua_pop(L, 1);
            luaL_error(L, "%s: options.%s must be a number", function, field);
            return false;
        }
        out = (float)lua_tonumber(L, -1);
        lua_pop(L, 1);
        return true;
    }

    bool vectorField(lua_State* L, int table, const char* field, const char* function, bool is2D, Vector3& out){
        lua_getfield(L, table, field);
        if (lua_isnil(L, -1)){
            lua_pop(L, 1);
            return false;
        }
        const int index = lua_gettop(L);
        if (is2D ? !luabridge::isInstance<Vector2>(L, index) : !luabridge::isInstance<Vector3>(L, index)){
            lua_pop(L, 1);
            luaL_error(L, "%s: options.%s must be a %s", function, field, is2D ? "Vector2" : "Vector3");
            return false;
        }
        out = vectorArg(L, index, function, field, is2D);
        lua_pop(L, 1);
        return true;
    }

    // what the integration of a body brings: gravity, drag, steps (PhysicsVolumes' rule)
    struct BodyDefaults{
        bool found = false;
        Scene* scene = nullptr;
        Vector3 gravity;
        LaunchBodyIntegration integration;
    };

    BodyDefaults rigidbodyField(lua_State* L, int table, const char* function, bool is2D){
        BodyDefaults defaults;
        lua_getfield(L, table, "rigidbody");
        const int index = lua_gettop(L);
        if (!lua_isnil(L, index)){
#ifdef JASPERENGINE_PHYSICS_2D
            if (is2D && luabridge::isInstance<Rigidbody2D>(L, index)){
                auto body = luabridge::get<Rigidbody2D*>(L, index);
                if (body && body.value() && body.value()->getScene()){
                    defaults.found = true;
                    defaults.scene = body.value()->getScene();
                    defaults.integration = PhysicsVolumes::bodyIntegration2D(defaults.scene, body.value()->getEntity(), defaults.gravity);
                }
            }
#endif
#ifdef JASPERENGINE_PHYSICS_3D
            if (!is2D && luabridge::isInstance<Rigidbody>(L, index)){
                auto body = luabridge::get<Rigidbody*>(L, index);
                if (body && body.value() && body.value()->getScene()){
                    defaults.found = true;
                    defaults.scene = body.value()->getScene();
                    defaults.integration = PhysicsVolumes::bodyIntegration3D(defaults.scene, body.value()->getEntity(), defaults.gravity);
                }
            }
#endif
            if (!defaults.found){
                lua_pop(L, 1);
                luaL_error(L, "%s: options.rigidbody must be a %s", function, is2D ? "Rigidbody2D" : "Rigidbody");
                return defaults;
            }
        }
        lua_pop(L, 1);
        return defaults;
    }

    // the scene's gravity (2D in points per second squared), or Earth's without a scene
    Vector3 sceneGravity(Scene* scene, bool is2D){
        std::shared_ptr<PhysicsSystem> physics = scene ? scene->getSystem<PhysicsSystem>() : nullptr;
        if (!physics){
            return is2D ? Vector3(0.0f, -9.81f * 64.0f, 0.0f) : Vector3(0.0f, -9.81f, 0.0f);
        }
        if (is2D){
#ifdef JASPERENGINE_PHYSICS_2D
            const Vector2 gravity = physics->getGravity2D() * physics->getPointsToMeterScale2D();
            return Vector3(gravity.x, gravity.y, 0.0f);
#else
            const Vector2 gravity = physics->getGravity2D();
            return Vector3(gravity.x * 64.0f, gravity.y * 64.0f, 0.0f);
#endif
        }
        return physics->getGravity3D();
    }

    Vector3 flatten(const Vector3& v, bool is2D){
        return is2D ? Vector3(v.x, v.y, 0.0f) : v;
    }

    int pushVector(lua_State* L, const Vector3& v, bool is2D){
        const bool pushed = is2D ? static_cast<bool>(luabridge::push(L, Vector2(v.x, v.y))) : static_cast<bool>(luabridge::push(L, v));
        if (!pushed){
            lua_pushnil(L);
        }
        return 1;
    }

    // solveLaunch([scene,] from, to, options) -> velocity, flightTime | nil, minSpeed
    template<bool is2D>
    int solveLaunch(lua_State* L){
        const char* function = is2D ? "Physics2D.solveLaunch" : "Physics.solveLaunch";
        int first = 1;
        Scene* scene = optionalScene(L, first);
        const Vector3 from = vectorArg(L, first, function, "from", is2D);
        const Vector3 to = vectorArg(L, first + 1, function, "to", is2D);
        const int table = first + 2;
        if (!lua_istable(L, table)){
            return luaL_error(L, "%s: argument %d (options) must be a table: {flightTime = seconds} or {speed = n, arc = \"low\"|\"high\"}",
                              function, table);
        }
        LaunchSolveOptions options;
        const BodyDefaults body = rigidbodyField(L, table, function, is2D);
        if (!scene) scene = body.scene ? body.scene : Engine::getScene();
        Vector3 gravity = body.found ? body.gravity : sceneGravity(scene, is2D);
        if (body.found){
            options.drag = body.integration.drag;
            options.timeStep = body.integration.timeStep;
            options.subSteps = body.integration.subSteps;
            options.damping = body.integration.damping;
        }
        vectorField(L, table, "gravity", function, is2D, gravity);
        numberField(L, table, "drag", function, options.drag);
        numberField(L, table, "timeStep", function, options.timeStep);

        float value = 0.0f;
        const bool hasTime = numberField(L, table, "flightTime", function, value);
        if (hasTime){
            options.mode = LaunchMode::FIXED_FLIGHT_TIME;
            options.flightTime = value;
        }
        const bool hasSpeed = numberField(L, table, "speed", function, options.speed);
        if (hasTime == hasSpeed){
            return luaL_error(L, "%s: give options.flightTime or options.speed (with arc = \"low\" or \"high\"), one of them", function);
        }
        if (hasSpeed){
            options.mode = LaunchMode::FIXED_SPEED_LOW_ARC;
            lua_getfield(L, table, "arc");
            if (!lua_isnil(L, -1)){
                const char* arc = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
                if (std::strcmp(arc, "high") == 0){
                    options.mode = LaunchMode::FIXED_SPEED_HIGH_ARC;
                }else if (std::strcmp(arc, "low") != 0){
                    lua_pop(L, 1);
                    return luaL_error(L, "%s: options.arc must be \"low\" or \"high\"", function);
                }
            }
            lua_pop(L, 1);
        }
        if (const char* why = LaunchSolver::invalidOptions(options)){
            return luaL_error(L, "%s: %s", function, why);
        }
        const LaunchSolution solution = LaunchSolver::solve(from, to, flatten(gravity, is2D), options);
        if (!solution.reachable){
            lua_pushnil(L);
            lua_pushnumber(L, solution.minSpeed);
            return 2;
        }
        pushVector(L, solution.velocity, is2D);
        lua_pushnumber(L, solution.flightTime);
        return 2;
    }

    // predictTrajectory([scene,] position, velocity [, options]) -> points, hit, time
    template<bool is2D>
    int predictTrajectory(lua_State* L){
        const char* function = is2D ? "Physics2D.predictTrajectory" : "Physics.predictTrajectory";
        int first = 1;
        Scene* scene = optionalScene(L, first);
        const Vector3 position = vectorArg(L, first, function, "position", is2D);
        const Vector3 velocity = vectorArg(L, first + 1, function, "velocity", is2D);
        const int table = first + 2;
        TrajectoryOptions trajectory;
        trajectory.timeStep = Engine::getUpdateTime() > 0.0f ? Engine::getUpdateTime() : 1.0f / 60.0f;
        float radius = 0.0f;
        QueryOptions query;
        // a trajectory looks past triggers unless asked (the pad it starts in is one)
        query.triggers = QueryTriggerInteraction::IGNORE;
        std::vector<Entity> ignore;
        Vector3 gravity;
        bool hasGravity = false;
        if (!lua_isnoneornil(L, table)){
            if (!lua_istable(L, table)){
                return luaL_error(L, "%s: argument %d (options) must be a table", function, table);
            }
            const BodyDefaults body = rigidbodyField(L, table, function, is2D);
            if (body.found){
                if (!scene) scene = body.scene;
                gravity = body.gravity;
                hasGravity = true;
                trajectory.drag = body.integration.drag;
                if (body.integration.timeStep > 0.0f) trajectory.timeStep = body.integration.timeStep;
                trajectory.subSteps = body.integration.subSteps;
                trajectory.damping = body.integration.damping;
            }
            hasGravity = vectorField(L, table, "gravity", function, is2D, gravity) || hasGravity;
            numberField(L, table, "radius", function, radius);
            numberField(L, table, "drag", function, trajectory.drag);
            numberField(L, table, "timeStep", function, trajectory.timeStep);
            numberField(L, table, "maxTime", function, trajectory.maxTime);
            float maxPoints = 0.0f;
            if (numberField(L, table, "maxPoints", function, maxPoints)){
                if (!(maxPoints >= 2.0f)) return luaL_error(L, "%s: options.maxPoints must be 2 or more", function);
                trajectory.maxPoints = (size_t)maxPoints;
            }
            lua_getfield(L, table, "layerMask");
            if (!lua_isnil(L, -1)){
                if (!lua_isinteger(L, -1)){
                    lua_pop(L, 1);
                    return luaL_error(L, "%s: options.layerMask must be an integer", function);
                }
                query.layerMask = (uint32_t)lua_tointeger(L, -1);
            }
            lua_pop(L, 1);
            luaphysics::readQueryOptions(L, table, function, is2D, query, ignore);
        }
        if (!scene) scene = Engine::getScene();
        if (!hasGravity) gravity = sceneGravity(scene, is2D);
        const char* invalid = !(radius >= 0.0f) || !std::isfinite(radius) ? "options.radius must be 0 or more"
                            : !(trajectory.timeStep > 0.0f) ? "options.timeStep must be positive"
                            : !(trajectory.maxTime > 0.0f) ? "options.maxTime must be positive" : nullptr;
        if (invalid){
            // the ignore list's buffer first: luaL_error longjmps over its destructor (Lua is built as C)
            std::vector<Entity>().swap(ignore);
            return luaL_error(L, "%s: %s", function, invalid);
        }

        std::vector<Vector3> points;
        float hitTime = 0.0f;
        RayReturn hit = Ray::NO_HIT;
        bool swept = false;
        if (scene){
#ifdef JASPERENGINE_PHYSICS_2D
            if (is2D){
                hit = PhysicsQueries2D::predictTrajectory(scene, Vector2(position.x, position.y), Vector2(velocity.x, velocity.y),
                                                          Vector2(gravity.x, gravity.y), radius, trajectory, points, hitTime, query);
                swept = true;
            }
#endif
#ifdef JASPERENGINE_PHYSICS_3D
            if (!is2D){
                hit = PhysicsQueries3D::predictTrajectory(scene, position, velocity, gravity, radius, trajectory, points, hitTime, query);
                swept = true;
            }
#endif
        }
        if (!swept){
            const float step = LaunchSolver::predict(flatten(position, is2D), flatten(velocity, is2D), flatten(gravity, is2D), trajectory, points);
            hitTime = step * (float)(points.empty() ? 0 : points.size() - 1);
        }

        lua_createtable(L, (int)points.size(), 0);
        for (size_t i = 0; i < points.size(); i++){
            pushVector(L, points[i], is2D);
            lua_rawseti(L, -2, (lua_Integer)(i + 1));
        }
        if (!hit.hit || !luabridge::push(L, hit)){
            lua_pushnil(L);
        }
        lua_pushnumber(L, hitTime);
        return 3;
    }

}

void luaphysics::registerLaunch(lua_State* L){
    using namespace jasperengine::launchlua;
    luabridge::getGlobalNamespace(L)
        .beginClass<Physics>("Physics")
        .addStaticFunction("solveLaunch", &solveLaunch<false>)
        .addStaticFunction("predictTrajectory", &predictTrajectory<false>)
        .endClass();
    luabridge::getGlobalNamespace(L)
        .beginClass<Physics2D>("Physics2D")
        .addStaticFunction("solveLaunch", &solveLaunch<true>)
        .addStaticFunction("predictTrajectory", &predictTrajectory<true>)
        .endClass();
}
