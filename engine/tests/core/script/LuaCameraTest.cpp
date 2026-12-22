// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// A render-to-texture camera's Update Mode in Lua (docs/specs/scene-rendering-controls.md R23, AC11):
// CameraUpdateMode's values, camera.updateMode, updateInterval (kept above 0), renderShadows and
// camera:render(), which asks the RenderSystem for one render; a new camera's defaults are an old
// scene's (Every Frame, 1 s, shadows on).

#include "Scene.h"
#include "component/CameraComponent.h"
#include "object/Camera.h"
#include "script/LuaBinding.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <gtest/gtest.h>

#include <string>

namespace LuaCameraTest_cpp {

using namespace jasperengine;

namespace {

    std::string runCameraLua(lua_State* L, const std::string& code){
        if (luaL_loadstring(L, code.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        return std::string();
    }

}

TEST(LuaCamera, UpdateModeFieldsRoundTrip){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    Scene scene;
    Camera monitorCamera(&scene);
    luabridge::setGlobal(L, &monitorCamera, "cam");

    EXPECT_EQ(runCameraLua(L,
        "assert(CameraUpdateMode.EVERY_FRAME == 0 and CameraUpdateMode.WHEN_VISIBLE == 1)\n"
        "assert(CameraUpdateMode.INTERVAL == 2 and CameraUpdateMode.VIA_SCRIPTING == 3)\n"
        "assert(cam.updateMode == CameraUpdateMode.EVERY_FRAME, 'the default')\n"
        "assert(cam.updateInterval == 1 and cam.renderShadows == true)\n"
        "cam.renderToTexture = true\n"
        "cam.updateMode = CameraUpdateMode.INTERVAL\n"
        "cam.updateInterval = 0.25\n"
        "cam.renderShadows = false\n"
        "assert(cam.updateMode == CameraUpdateMode.INTERVAL)\n"
        "assert(cam.updateInterval == 0.25 and cam.renderShadows == false)\n"
        // never 0 or below: Interval would mean every frame
        "cam.updateInterval = -3\n"
        "assert(cam.updateInterval > 0 and cam.updateInterval < 0.01)\n"
        "cam.updateMode = CameraUpdateMode.VIA_SCRIPTING\n"
        "assert(cam.updateMode == CameraUpdateMode.VIA_SCRIPTING)\n"
        "cam:render()\ncam:render()\n"),
        "");

    const CameraComponent& component = scene.getComponent<CameraComponent>(monitorCamera.getEntity());
    EXPECT_EQ(component.updateMode, CameraUpdateMode::VIA_SCRIPTING);
    EXPECT_FALSE(component.renderShadows);
    EXPECT_GT(component.updateInterval, 0.0f);

    lua_pushnil(L);
    lua_setglobal(L, "cam");
}

}  // namespace LuaCameraTest_cpp
