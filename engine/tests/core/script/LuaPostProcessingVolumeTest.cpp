// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Post-processing Volumes in Lua (docs/specs/scene-rendering-controls.md R13, AC6): the
// PostProcessingVolume GameObject's fields, currentWeight at the main camera, the
// PostProcessingVolumeShape enum and scene.resolvedPostProcessing.

#include "Engine.h"
#include "Scene.h"
#include "component/PostProcessingVolumeComponent.h"
#include "component/Transform.h"
#include "object/environment/PostProcessingVolume.h"
#include "render/PostProcessingProfile.h"
#include "script/LuaBinding.h"
#include "subsystem/RenderSystem.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <gtest/gtest.h>

#include <string>

namespace LuaPostProcessingVolumeTest_cpp {

using namespace jasperengine;

namespace {

    // runs a chunk; "" on success, else the error message
    std::string postVolumeRunLua(lua_State* L, const std::string& code){
        if (luaL_loadstring(L, code.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        return std::string();
    }

    struct RunningScene{
        Scene scene;
        RunningScene(){
            PostProcessingProfileLibrary::clear();
            Engine::setScene(&scene);
        }
        ~RunningScene(){
            Engine::removeScene(&scene);
            PostProcessingProfileLibrary::clear();
        }
    };

}

TEST(LuaPostProcessingVolume, FieldsAndCurrentWeight){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    RunningScene running;
    Scene& scene = running.scene;

    PostProcessingSettings values;
    values.exposure = -2.0f;
    PostProcessingProfileLibrary::set("PostProcessingProfiles/cave.postprofile",
                                      PostProcessingProfileData::fromSettings(values, "Cave"));

    PostProcessingVolume volume(&scene);
    luabridge::setGlobal(L, volume, "volume");

    EXPECT_EQ(postVolumeRunLua(L, R"(
        -- the defaults: Global, every field as the Inspector shows it
        assert(volume.shape == PostProcessingVolumeShape.GLOBAL)
        assert(volume.size.x == 10 and volume.blendDistance == 5 and volume.priority == 0 and volume.weight == 1)
        assert(volume.profile == nil and volume.currentWeight == 0, "no profile: it weighs nothing")

        volume.profile = "PostProcessingProfiles/cave.postprofile"
        assert(volume.profile == "PostProcessingProfiles/cave.postprofile")
        volume.weight = 0.25
        assert(math.abs(volume.currentWeight - 0.25) < 1e-6, "Global weighs its weight everywhere")
        volume.weight = 7
        assert(volume.weight == 1, "the weight is 0..1")

        -- a Box the camera (the origin) is outside of, inside its blend shell
        volume.shape = PostProcessingVolumeShape.BOX
        volume:setSize(2, 2, 2)
        volume.blendDistance = 4
        volume.priority = 3
        assert(volume.shape == PostProcessingVolumeShape.BOX and volume.size.z == 2 and volume.priority == 3)
        assert(volume.blendDistance == 4)
        volume.blendDistance = -1
        assert(volume.blendDistance == 0, "the blend distance is never negative")
        volume.blendDistance = 4
        volume.shape = PostProcessingVolumeShape.SPHERE
        assert(volume.shape == PostProcessingVolumeShape.SPHERE)

        volume.profile = nil
        assert(volume.profile == nil and volume.currentWeight == 0)
        volume.shape = PostProcessingVolumeShape.GLOBAL
        volume.profile = "PostProcessingProfiles/cave.postprofile"
    )"), "");

    // what Lua wrote is the component's
    const PostProcessingVolumeComponent& component = scene.getComponent<PostProcessingVolumeComponent>(volume.getEntity());
    EXPECT_EQ(component.shape, PostProcessingVolumeShape::GLOBAL);
    EXPECT_EQ(component.priority, 3);
    EXPECT_FLOAT_EQ(component.weight, 1.0f);
    EXPECT_EQ(component.size, Vector3(2.0f, 2.0f, 2.0f));
    EXPECT_EQ(component.profile.path, "PostProcessingProfiles/cave.postprofile");

    // a Box placed away from the camera: half way through its blend shell
    Transform& transform = scene.getComponent<Transform>(volume.getEntity());
    transform.position = Vector3(3.0f, 0.0f, 0.0f);
    transform.worldPosition = Vector3(3.0f, 0.0f, 0.0f);
    EXPECT_EQ(postVolumeRunLua(L, R"(
        volume.shape = PostProcessingVolumeShape.BOX
        -- the box spans x 2..4: the origin is 2 m out, half of the 4 m blend distance
        assert(math.abs(volume.currentWeight - 0.5) < 1e-5, "weight " .. volume.currentWeight)
        volume.shape = PostProcessingVolumeShape.GLOBAL
    )"), "");
}

TEST(LuaPostProcessingVolume, ResolvedPostProcessingIsTheCameraLook){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    RunningScene running;
    Scene& scene = running.scene;

    // the base turns the colour curve on, so a volume's exposure blends
    PostProcessingSettings base = scene.getPostProcessing();
    base.tonemap = TonemapMode::ACES;
    base.exposure = 1.0f;
    scene.setPostProcessing(base);

    PostProcessingSettings values;
    values.exposure = -2.0f;
    values.bloomIntensity = 3.0f;
    PostProcessingProfileData profile = PostProcessingProfileData::fromSettings(values, "Cave");
    PostProcessingProfileLibrary::set("PostProcessingProfiles/cave.postprofile", profile);

    luabridge::setGlobal(L, &scene, "postScene");
    EXPECT_EQ(postVolumeRunLua(L, R"(
        -- no volume: the scene's own settings
        local r = postScene.resolvedPostProcessing
        assert(math.abs(r.exposure - 1) < 1e-6, "base " .. r.exposure)
    )"), "");

    PostProcessingVolume volume(&scene);
    volume.setProfile("PostProcessingProfiles/cave.postprofile");
    volume.setWeight(0.5f);
    EXPECT_EQ(postVolumeRunLua(L, R"(
        assert(math.abs(postScene.resolvedPostProcessing.exposure - 1) < 1e-6, "no frame resolved it yet: the scene's own")
    )"), "");
    // the frame's resolve (RenderSystem::update runs it): what the passes read is what Lua reads
    RenderSystem& render = *scene.getSystem<RenderSystem>();
    render.resolvePostProcessingVolumes();
    ASSERT_NE(render.getPostProcessingResolve(), nullptr);
    EXPECT_FLOAT_EQ(render.postSettings().exposure, -0.5f);
    EXPECT_EQ(postVolumeRunLua(L, R"(
        local r = postScene.resolvedPostProcessing
        -- half way from the scene's 1 to the volume's -2
        assert(math.abs(r.exposure - (-0.5)) < 1e-5, "resolved " .. r.exposure)
        -- bloom is off in the scene: the volume's strength turns it on, half way from zero to 3 (R3)
        assert(r.bloomEnabled, "bloom on")
        assert(math.abs(r.bloomIntensity - 1.5) < 1e-4, "bloom " .. r.bloomIntensity)
        assert(not postScene.postProcessing.bloomEnabled, "the scene's own settings keep it off")
        -- a copy: writing it changes nothing
        r.exposure = 5
        assert(math.abs(postScene.resolvedPostProcessing.exposure - (-0.5)) < 1e-5)
        assert(math.abs(postScene.postProcessing.exposure - 1) < 1e-6, "the scene's own settings stay")
    )"), "");
}

}  // namespace LuaPostProcessingVolumeTest_cpp
