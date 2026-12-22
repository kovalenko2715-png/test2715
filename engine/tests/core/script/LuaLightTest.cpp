// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Baked dynamic lighting in Lua (docs/specs/S105-baked-dynamic-lighting.md R79, AC22): a Light's
// Mode, effect, pattern and bounce fields round-trip (clamped to their ranges), effectValue and
// bakeBounce read only, applyPreset, the four enum namespaces (LightBakeState.OVERFLOW is C++'s
// OVERFLOWED), a Mesh's read-only contributeBakedLighting and lightmapScale, and Light.bakeState
// read only, from the scene's bake (NOT_BAKED for a Mixed light without one).

#include "Scene.h"
#include "component/LightComponent.h"
#include "component/MeshComponent.h"
#include "lighting/BakedLightingRuntime.h"
#include "object/Light.h"
#include "object/Mesh.h"
#include "script/LuaBinding.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace LuaLightTest_cpp {

using namespace jasperengine;

namespace {

    std::string runLightLua(lua_State* L, const std::string& code){
        if (luaL_loadstring(L, code.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        return std::string();
    }

}

TEST(LuaLightTest, EffectAndBakeStateRoundTrip){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    Light lamp(&scene);
    lamp.setType(LightType::POINT);
    luabridge::setGlobal(L, &lamp, "lamp");

    EXPECT_EQ(runLightLua(L,
        "assert(LightBakeMode.REALTIME == 0 and LightBakeMode.MIXED == 1)\n"
        "assert(LightBakeState.NONE == 0 and LightBakeState.NOT_BAKED == 1 and LightBakeState.BAKED == 2)\n"
        "assert(LightBakeState.STALE == 3 and LightBakeState.OVERFLOW == 4)\n"
        "assert(LightEffect.NONE == 0 and LightEffect.CANDLE == 5 and LightEffect.OVERCAST == 14)\n"
        "assert(LightPattern.NONE == 0 and LightPattern.DISCOBALL == 6 and LightPattern.FIRE_SHIMMER == 8)\n"
        "local function near(a, b) return math.abs(a - b) < 1e-5 end\n"
        "assert(lamp.bakeMode == LightBakeMode.REALTIME)\n"
        "assert(lamp.effect == LightEffect.NONE and lamp.effectValue == 1)\n"
        "assert(near(lamp.effectSpeed, 1) and near(lamp.effectMinimum, 0.25) and lamp.effectPhase == 0)\n"
        "assert(lamp.effectRate == 30 and lamp.effectSeed == 0)\n"
        "lamp.bakeMode = LightBakeMode.MIXED\n"
        "lamp.effect = LightEffect.FLUORESCENT_STARTER\n"
        "lamp.effectSpeed = 1.5\n"
        "lamp.effectMinimum = 0.1\n"
        "lamp.effectPhase = 0.75\n"
        "lamp.effectRate = 12\n"
        "lamp.effectSeed = 4000000000\n"
        "lamp.pattern = LightPattern.ROTOR\n"
        "lamp.patternSpeed = -2\n"
        "lamp.patternFrequency = 3\n"
        "lamp.patternPhase = 0.5\n"
        "lamp.rotorCenter = -0.02\n"
        "lamp.discoVerticalSpeed = 0.5\n"
        "lamp.shimmerScale = 6\n"
        "lamp.shimmerMinimum = 0.6\n"
        "lamp.indirectMultiplier = 2\n"
        "lamp.bounceTint = Vector3(0.5, 0.75, 1)\n"
        "assert(lamp.bakeMode == LightBakeMode.MIXED)\n"
        "assert(lamp.effect == LightEffect.FLUORESCENT_STARTER)\n"
        "assert(near(lamp.effectSpeed, 1.5) and near(lamp.effectMinimum, 0.1) and near(lamp.effectPhase, 0.75))\n"
        "assert(lamp.effectRate == 12 and lamp.effectSeed == 4000000000)\n"
        "assert(lamp.pattern == LightPattern.ROTOR and lamp.patternSpeed == -2 and lamp.patternFrequency == 3)\n"
        "assert(lamp.patternPhase == 0.5 and near(lamp.rotorCenter, -0.02) and lamp.discoVerticalSpeed == 0.5)\n"
        "assert(lamp.shimmerScale == 6 and near(lamp.shimmerMinimum, 0.6) and lamp.indirectMultiplier == 2)\n"
        "assert(lamp.bounceTint.x == 0.5 and lamp.bounceTint.y == 0.75 and lamp.bounceTint.z == 1)\n"
        "assert(lamp.bakeBounce == false)\n"
        // out of range: clamped, a negative speed refused as 0
        "lamp.effectSpeed = -3\n"
        "lamp.effectMinimum = 2\n"
        "lamp.effectRate = 1000\n"
        "lamp.rotorCenter = -5\n"
        "assert(lamp.effectSpeed == 0 and lamp.effectMinimum == 1 and lamp.effectRate == 120 and lamp.rotorCenter == -1)\n"
        // read only
        "assert(not pcall(function() lamp.effectValue = 0.5 end))\n"
        "assert(not pcall(function() lamp.bakeBounce = true end))\n"
        // a preset sets its fields; an unknown one returns false
        "assert(lamp:applyPreset('candle') == true)\n"
        "assert(lamp.effect == LightEffect.CANDLE)\n"
        "assert(lamp:applyPreset('torch') == false)\n"
        "assert(lamp.effect == LightEffect.CANDLE)\n"), "");

    const LightComponent& light = scene.getComponent<LightComponent>(lamp.getEntity());
    EXPECT_EQ(light.bakeMode, LightBakeMode::MIXED);
    EXPECT_EQ(light.effect, LightEffect::CANDLE);
    EXPECT_EQ(light.effectSeed, 4000000000u);
    EXPECT_EQ(light.pattern, LightPattern::ROTOR);
    EXPECT_EQ(light.bounceTint, Vector3(0.5f, 0.75f, 1.0f));

    // effectValue reads the component's runtime value; bakeBounce the editor's flag
    scene.getComponent<LightComponent>(lamp.getEntity()).effectValue = 0.5f;
    scene.getComponent<LightComponent>(lamp.getEntity()).bakeBounce = true;
    EXPECT_EQ(runLightLua(L, "assert(lamp.effectValue == 0.5 and lamp.bakeBounce == true)\n"), "");

    // Mixed only on point and spot lights; a type that cannot be Mixed goes back to Realtime
    EXPECT_EQ(runLightLua(L,
        "lamp.type = LightType.DIRECTIONAL\n"
        "assert(lamp.bakeMode == LightBakeMode.REALTIME)\n"
        "lamp.bakeMode = LightBakeMode.MIXED\n"
        "assert(lamp.bakeMode == LightBakeMode.REALTIME)\n"
        "lamp.type = LightType.SPOT\n"
        "lamp.pattern = LightPattern.NONE\n"
        "lamp.pattern = LightPattern.DISCOBALL\n"
        "assert(lamp.pattern == LightPattern.NONE)\n"), "");

    Mesh mesh(&scene);
    luabridge::setGlobal(L, &mesh, "wall");
    EXPECT_EQ(runLightLua(L, "assert(wall.contributeBakedLighting == false and wall.lightmapScale == 1)\n"), "");
    MeshComponent& meshComponent = scene.getComponent<MeshComponent>(mesh.getEntity());
    meshComponent.contributeBakedLighting = true;
    meshComponent.lightmapScale = 2.5f;
    EXPECT_EQ(runLightLua(L,
        "assert(wall.contributeBakedLighting == true and wall.lightmapScale == 2.5)\n"
        "assert(not pcall(function() wall.lightmapScale = 1 end))\n"), "");

    // bakeState (R12, R79): read only; NONE for Realtime, NOT_BAKED without a bake, BAKED from it
    Light bulb(&scene);
    bulb.setType(LightType::POINT);
    luabridge::setGlobal(L, &bulb, "bulb");
    EXPECT_EQ(runLightLua(L,
        "assert(bulb.bakeState == LightBakeState.NONE)\n"
        "bulb.bakeMode = LightBakeMode.MIXED\n"
        "assert(bulb.bakeState == LightBakeState.NOT_BAKED)\n"
        "assert(not pcall(function() bulb.bakeState = LightBakeState.BAKED end))\n"), "");
    auto data = std::make_shared<BakedLightingData>();
    BakedLight baked;
    baked.entity = bulb.getEntity();
    baked.maskChannel = 0;
    data->lights.push_back(baked);
    scene.getBakedLightingRuntime().setData(data);
    EXPECT_EQ(runLightLua(L, "assert(bulb.bakeState == LightBakeState.BAKED)\n"), "");
    data->lights[0].state = LightBakeState::OVERFLOWED;
    scene.getBakedLightingRuntime().setData(data);
    EXPECT_EQ(runLightLua(L, "assert(bulb.bakeState == LightBakeState.OVERFLOW)\n"), "");

    luabridge::setGlobal(L, luabridge::LuaRef(L), "lamp");
    luabridge::setGlobal(L, luabridge::LuaRef(L), "wall");
    luabridge::setGlobal(L, luabridge::LuaRef(L), "bulb");
}

TEST(LuaLightTest, SceneAmbientOcclusionRoundTrips){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    luabridge::setGlobal(L, &scene, "aoScene");
    EXPECT_EQ(runLightLua(L,
        "local s = aoScene\n"
        "assert(SSAOMethod.CLASSIC == 0 and SSAOMethod.CORTAO == 1)\n"
        "assert(SSAOQuality.LOW == 0 and SSAOQuality.MEDIUM == 1 and SSAOQuality.HIGH == 2)\n"
        "assert(SSAOCombine.MULTIPLY == 0 and SSAOCombine.MINIMUM == 1)\n"
        "assert(s.ssaoEnabled == false and s.ssaoMethod == SSAOMethod.CLASSIC)\n"
        "assert(s.ssaoQuality == SSAOQuality.MEDIUM and s.ssaoCombine == SSAOCombine.MULTIPLY)\n"
        "assert(s.ssaoBentNormals == false and s.ssaoTemporal == false)\n"
        "assert(s.ssaoHalfResolution == false and s.ssaoDepthPyramid == false)\n"
        "s.ssaoRadius = 0.75\n"
        "s.ssaoIntensity = 1.25\n"
        "s.ssaoBias = 0.125\n"
        "s.ssaoMethod = SSAOMethod.CORTAO\n"
        "assert(s.ssaoEnabled == false)\n"
        "s.ssaoEnabled = true\n"
        "s.ssaoQuality = SSAOQuality.LOW\n"
        "s.ssaoCombine = SSAOCombine.MINIMUM\n"
        "s.ssaoBentNormals = true\n"
        "s.ssaoHalfResolution = true\n"
        "assert(s.ssaoBentNormals and not s.ssaoTemporal and s.ssaoHalfResolution and not s.ssaoDepthPyramid)\n"
        "s.ssaoTemporal = true\n"
        "s.ssaoDepthPyramid = true\n"
        "s.ssaoHalfResolution = false\n"
        "assert(s.ssaoBentNormals and s.ssaoTemporal and not s.ssaoHalfResolution and s.ssaoDepthPyramid)\n"
        "assert(not pcall(function() s.ssaoMethod = 'classic' end))\n"
        "s.ssaoMethod = 7\n"
        "s.ssaoQuality = 7\n"
        "s.ssaoCombine = 7\n"
        "assert(s.ssaoMethod == SSAOMethod.CORTAO and s.ssaoQuality == SSAOQuality.LOW)\n"
        "assert(s.ssaoCombine == SSAOCombine.MINIMUM)\n"
        "s.ssaoQuality = SSAOQuality.HIGH\n"
        "s.ssaoMethod = SSAOMethod.CLASSIC\n"
        "assert(s.ssaoMethod == SSAOMethod.CLASSIC and s.ssaoEnabled and s.ssaoQuality == SSAOQuality.HIGH)\n"
        "s.ssaoDebug = true\n"
        "assert(s.ssaoDebug)\n"
        "assert(s.ssaoRadius == 0.75 and s.ssaoIntensity == 1.25 and s.ssaoBias == 0.125)\n"), "");
    EXPECT_TRUE(scene.isSSAOEnabled());
    EXPECT_TRUE(scene.isSSAODebug());
    EXPECT_FLOAT_EQ(scene.getSSAORadius(), 0.75f);
    EXPECT_FLOAT_EQ(scene.getSSAOIntensity(), 1.25f);
    EXPECT_FLOAT_EQ(scene.getSSAOBias(), 0.125f);
    luabridge::setGlobal(L, luabridge::LuaRef(L), "aoScene");
}

}  // namespace LuaLightTest_cpp
