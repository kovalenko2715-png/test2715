// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Particle System module views in Lua (script/binding/ParticleClassesLua.cpp): a MinMaxCurve
// field takes the {min = a, max = b} table its stub and the guide offer (two constants; radians
// for an angle), and Unity's main.cullingMode reaches the effect's Culling Mode.

#include "Scene.h"
#include "object/ParticleSystem.h"
#include "particles/ParticleEffect.h"
#include "script/LuaBinding.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include "LogCapture.h"

#include <gtest/gtest.h>

#include <string>

namespace LuaParticleModulesTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    std::string runParticleLua(lua_State* L, const std::string& code){
        if (luaL_loadstring(L, code.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        return std::string();
    }

}

TEST(LuaParticleModules, MinMaxCurveFieldsTakeAMinMaxTable){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    ParticleSystem system(&scene);
    luabridge::setGlobal(L, &scene, "particleScene");
    luabridge::setGlobal(L, (unsigned int)system.getEntity(), "particleEntity");
    const LogCapture log;
    EXPECT_EQ(runParticleLua(L,
        "local ps = ParticleSystem(particleScene, particleEntity)\n"
        "ps.main.startSpeed = {min = 2, max = 5}\n"
        "ps.textureSheetAnimation.startFrame = {min = 0, max = 8}\n"
        "ps.main.startRotation = {min = 0, max = math.pi}\n"), "");
    EXPECT_EQ(log.count(D_LOG_ERROR), 0u) << log.describeErrors();
    const particles::ParticleEffectDocument d = system.getEffectDocument();
    EXPECT_EQ(d.main.startSpeed.mode, particles::CurveMode::TwoConstants);
    EXPECT_FLOAT_EQ(d.main.startSpeed.constant, 2.0f);
    EXPECT_FLOAT_EQ(d.main.startSpeed.constantMax, 5.0f);
    EXPECT_EQ(d.textureSheetAnimation.startFrame.mode, particles::CurveMode::TwoConstants);
    EXPECT_FLOAT_EQ(d.textureSheetAnimation.startFrame.constant, 0.0f);
    EXPECT_FLOAT_EQ(d.textureSheetAnimation.startFrame.constantMax, 8.0f);
    EXPECT_TRUE(d.textureSheetAnimation.present) << "a module set from a script shows";
    // radians in Lua, degrees in the effect
    EXPECT_NEAR(d.main.startRotation.constantMax, 180.0f, 1e-3f);

    // a table without both ends is refused, naming the form it takes
    const LogCapture refused;
    EXPECT_EQ(runParticleLua(L, "ParticleSystem(particleScene, particleEntity).main.startSpeed = {min = 1}\n"), "");
    EXPECT_EQ(refused.count(D_LOG_ERROR, "{min = a, max = b}"), 1u) << refused.describeErrors();
    EXPECT_FLOAT_EQ(system.getEffectDocument().main.startSpeed.constantMax, 5.0f) << "a refused value changes nothing";
}

TEST(LuaParticleModules, MainCullingModeIsTheEffects){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    ParticleSystem system(&scene);
    luabridge::setGlobal(L, &scene, "particleScene");
    luabridge::setGlobal(L, (unsigned int)system.getEntity(), "particleEntity");
    const LogCapture log;
    EXPECT_EQ(runParticleLua(L,
        "local ps = ParticleSystem(particleScene, particleEntity)\n"
        "assert(ps.main.cullingMode == ParticleSystemCullingMode.Automatic, tostring(ps.main.cullingMode))\n"
        "ps.main.cullingMode = ParticleSystemCullingMode.AlwaysSimulate\n"
        "assert(ps.main.cullingMode == 'alwaysSimulate')\n"), "");
    EXPECT_EQ(log.count(D_LOG_ERROR), 0u) << log.describeErrors();
    EXPECT_EQ(system.getEffectDocument().cullingMode, particles::CullingMode::AlwaysSimulate);
}

}  // namespace LuaParticleModulesTest_cpp
