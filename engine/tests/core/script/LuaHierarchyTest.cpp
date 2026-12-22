// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Unity's Transform hierarchy on GameObject, C++ and Lua (scripting catch-up, Doriax 04501b15b
// field gaps): parent, setParent(p, worldPositionStays), childCount, getChild, getChildren,
// findChild("a/b"), and the parents a GameObject refuses. S95: the transform members of an
// entity without a Transform (REQ-3), lookups among children of the same name (S16), and world
// getters that are current after a move (REQ-6).

#include "Scene.h"
#include "action/Action.h"
#include "component/CameraComponent.h"
#include "component/Transform.h"
#include "Export.h"
#include "dialogue/DialogueSwitch.h"
#if JASPERENGINE_HTMLUI
#include "component/UIDocumentComponent.h"
#endif
#if JASPERENGINE_VOXEL
#include "component/VoxelVolumeComponent.h"
#endif
#if JASPERENGINE_TERRAIN_WORLD
#include "component/TerrainWorldComponent.h"
#endif
#if JASPERENGINE_DIALOGUE_ENABLED
#include "component/DialogueRunnerComponent.h"
#endif
#ifdef JASPERENGINE_PHYSICS_2D
#include "component/CharacterController2DComponent.h"
#include "component/Joint2DComponent.h"
#include "component/Rigidbody2DComponent.h"
#endif
#ifdef JASPERENGINE_PHYSICS_3D
#include "component/BuoyancyComponent.h"
#include "component/CharacterControllerComponent.h"
#include "component/Joint3DComponent.h"
#include "component/RagdollComponent.h"
#include "component/RigidbodyComponent.h"
#include "component/VehicleDrivetrainComponent.h"
#include "component/WheelColliderComponent.h"
#endif
#include "component/ActionComponent.h"
#include "component/AlphaTweenComponent.h"
#include "component/AnimationComponent.h"
#include "component/AnimationPlayerComponent.h"
#include "component/AnimatorComponent.h"
#include "component/AudioSourceComponent.h"
#include "component/BoneComponent.h"
#include "component/ButtonComponent.h"
#include "component/CameraFollowComponent.h"
#include "component/CameraShakerComponent.h"
#include "component/CanvasGroupComponent.h"
#include "component/CapsuleShadowCasterComponent.h"
#include "component/ColorTweenComponent.h"
#include "component/DecalProjectorComponent.h"
#include "component/FluidSimulationComponent.h"
#include "component/FogComponent.h"
#include "component/FogZoneComponent.h"
#include "component/GridComponent.h"
#include "component/HitStopExemptComponent.h"
#include "component/ImageComponent.h"
#include "component/InputFieldComponent.h"
#include "component/KeyframeTracksComponent.h"
#include "component/LatticeComponent.h"
#include "component/LatticeTracksComponent.h"
#include "component/LayoutGroupComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "component/Light2DComponent.h"
#include "component/LightComponent.h"
#include "component/LineRendererComponent.h"
#include "component/LocalVolumetricFogComponent.h"
#include "component/MeshComponent.h"
#include "component/MeshPolygonComponent.h"
#include "component/MirrorComponent.h"
#include "component/ModelComponent.h"
#include "component/MorphTracksComponent.h"
#include "component/NavGridComponent.h"
#include "component/NavMeshAgentComponent.h"
#include "component/NavMeshLinkComponent.h"
#include "component/NavMeshModifierComponent.h"
#include "component/NavMeshObstacleComponent.h"
#include "component/NavMeshSurfaceComponent.h"
#include "component/OnScreenControlComponents.h"
#include "component/OutlineComponent.h"
#include "component/PanelComponent.h"
#include "component/ParticleSystemComponent.h"
#include "component/PixelPerfectCameraComponent.h"
#include "component/PointsComponent.h"
#include "component/PolygonComponent.h"
#include "component/PoseAnimatorComponent.h"
#include "component/PositionTweenComponent.h"
#include "component/PostProcessingVolumeComponent.h"
#include "component/ProgressbarComponent.h"
#include "component/RectTransformComponent.h"
#include "component/ReflectionProbeComponent.h"
#include "component/RotateTracksComponent.h"
#include "component/RotationTweenComponent.h"
#include "component/ScaleTracksComponent.h"
#include "component/ScaleTweenComponent.h"
#include "component/ScrollbarComponent.h"
#include "component/ShadowCaster2DComponent.h"
#include "component/SliderComponent.h"
#include "component/SimulationCullingComponent.h"
#include "component/SkyboxComponent.h"
#include "component/SortingGroupComponent.h"
#include "component/SplineAnimateComponent.h"
#include "component/SplineComponent.h"
#include "component/SplineExtrudeComponent.h"
#include "component/SplineInstantiateComponent.h"
#include "component/SpriteAnimationComponent.h"
#include "component/SpriteBatchComponent.h"
#include "component/SpriteComponent.h"
#include "component/SpriteSkinComponent.h"
#include "component/SpringBonesComponent.h"
#include "component/TerrainComponent.h"
#include "component/TextComponent.h"
#include "component/TextMeshComponent.h"
#include "component/UIComponent.h"
#include "component/TilemapComponent.h"
#include "component/TilemapLayerComponent.h"
#include "component/TitleArtRendererComponent.h"
#include "component/TrailRendererComponent.h"
#include "component/TranslateTracksComponent.h"
#include "component/TweenComponent.h"
#include "component/VertexAnimatorComponent.h"
#include "component/VertexColorsComponent.h"
#include "component/VideoPlayerComponent.h"
#include "component/VisualEffectComponent.h"
#include "component/VolumetricCloudsComponent.h"
#include "component/WaterExcluderComponent.h"
#include "component/WaterVolumeComponent.h"
#include "component/WaterWakeComponent.h"
#include "component/WorldMarkerComponent.h"
#include "object/Camera.h"
#include "object/GameObject.h"
#include "subsystem/RenderSystem.h"
#include "subsystem/TransformPropagation.h"
#include "Engine.h"
#include "script/LuaBinding.h"
#include "../ecs/EcsTestUtil.h"
#include "LogCapture.h"
#include "TestSystem.h"
#include "support/TestTempDir.h"

#include "lua.hpp"
#include "LuaBridge.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace LuaHierarchyTest_cpp {

using namespace jasperengine;
using jasperengine::test::makeTransformEntity;

namespace {

    std::string runHierarchyLua(lua_State* L, const std::string& code){
        if (luaL_loadstring(L, code.c_str()) != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK){
            std::string error = lua_tostring(L, -1) ? lua_tostring(L, -1) : "(error)";
            lua_pop(L, 1);
            return error;
        }
        return std::string();
    }

    Entity named(Scene& scene, const std::string& name, Entity parent = NULL_ENTITY){
        const Entity entity = makeTransformEntity(scene, parent);
        scene.setEntityName(entity, name);
        return entity;
    }

    // the component a wrapper class wraps: the test's own list, checked against the bound classes
    struct WrapperCase {
        const char* name;
        void (*add)(Scene& scene, Entity entity);
        bool (*has)(Scene& scene, Entity entity);
    };

    template<typename C>
    void addWrapperComponent(Scene& scene, Entity entity){
        scene.addComponent<C>(entity, {});
    }

    template<typename C>
    bool hasWrapperComponent(Scene& scene, Entity entity){
        return scene.findComponent<C>(entity) != nullptr;
    }

    // every class bound in the global namespace whose LuaBridge parents reach EntityHandle (the
    // wrapper classes over a GameObject), EntityHandle included
    std::vector<std::string> boundWrapperClasses(lua_State* L){
        std::vector<std::string> names;
        lua_rawgetp(L, LUA_REGISTRYINDEX, luabridge::detail::getStaticRegistryKey<EntityHandle>());
        const int base = lua_gettop(L);
        lua_pushglobaltable(L);
        lua_pushnil(L);
        while (lua_next(L, -2)){
            if (lua_type(L, -2) == LUA_TSTRING && lua_istable(L, -1) && lua_getmetatable(L, -1)){
                bool derived = false;
                for (int depth = 0; depth < 32 && lua_istable(L, -1); depth++){
                    if (lua_rawequal(L, -1, base)){
                        derived = true;
                        break;
                    }
                    lua_rawgetp(L, -1, luabridge::detail::getParentKey());
                    lua_remove(L, -2);
                }
                lua_pop(L, 1);
                if (derived){
                    names.push_back(lua_tostring(L, -2));
                }
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 2);
        return names;
    }

    // whether the value on top of the stack is an object of the bound class `name` itself (not
    // of a base class); pops it
    bool popIsInstanceOf(lua_State* L, const std::string& name){
        bool same = false;
        if (lua_getmetatable(L, -1)){
            lua_getglobal(L, name.c_str());
            if (lua_istable(L, -1) && lua_getmetatable(L, -1)){
                lua_rawgetp(L, -1, luabridge::detail::getClassKey());
                same = lua_rawequal(L, -1, -4) != 0;
                lua_pop(L, 2);
            }
            lua_pop(L, 2);
        }
        lua_pop(L, 1);
        return same;
    }

    // the world matrices as a frame computes them
    void updateWorld(Scene& scene){
        auto transforms = scene.getComponentArray<Transform>();
        for (size_t i = 0; i < transforms->size(); i++){
            const Entity entity = transforms->getEntity(i);
            scene.getSystem<RenderSystem>()->updateTransform(scene.getComponent<Transform>(entity), entity);
        }
    }

}

TEST(LuaHierarchy, ParentChildrenFind){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

    Scene scene;
    const Entity root = named(scene, "Root");
    const Entity arm = named(scene, "Arm", root);
    const Entity leg = named(scene, "Leg", root);
    const Entity hand = named(scene, "Hand", arm);

    // C++
    GameObject rootObject(&scene, root);
    EXPECT_FALSE(rootObject.getParent().has_value());
    EXPECT_EQ(GameObject(&scene, hand).getParent()->getEntity(), arm);
    EXPECT_EQ(rootObject.getChildCount(), 2u);
    EXPECT_EQ(rootObject.getChild(0)->getEntity(), arm);
    EXPECT_EQ(rootObject.getChild(1)->getEntity(), leg);
    EXPECT_FALSE(rootObject.getChild(2).has_value());
    ASSERT_EQ(rootObject.getChildren().size(), 2u);
    EXPECT_EQ(rootObject.findChild("Arm/Hand")->getEntity(), hand);
    EXPECT_FALSE(rootObject.findChild("Hand").has_value());  // children only, not any descendant
    EXPECT_FALSE(rootObject.findChild("Arm//Hand").has_value());

    // Lua
    luabridge::setGlobal(L, rootObject, "hierRoot");
    lua_pushinteger(L, arm); lua_setglobal(L, "ARM");
    lua_pushinteger(L, leg); lua_setglobal(L, "LEG");
    lua_pushinteger(L, hand); lua_setglobal(L, "HAND");
    EXPECT_EQ(runHierarchyLua(L, R"(
        local root = hierRoot
        assert(root.parent == nil, "a root has no parent")
        assert(root.childCount == 2, "two children, got " .. tostring(root.childCount))
        assert(root:getChild(0).entity == ARM and root:getChild(1).entity == LEG, "Hierarchy order")
        assert(root:getChild(5) == nil, "out of range")
        local children = root:getChildren()
        assert(#children == 2 and children[2].entity == LEG, "getChildren")
        local found = root:findChild("Arm/Hand")
        assert(found and found.entity == HAND, "findChild path")
        assert(found.parent.entity == ARM, "parent")
        assert(root:findChild("Nope") == nil, "missing child")
    )"), "");
}

TEST(LuaHierarchy, SetParentKeepsWorldOrLocal){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

    Scene scene;
    const Entity holder = named(scene, "Holder");
    const Entity item = named(scene, "Item");
    scene.getComponent<Transform>(holder).position = Vector3(10, 0, 0);
    scene.getComponent<Transform>(item).position = Vector3(1, 2, 3);
    updateWorld(scene);

    luabridge::setGlobal(L, GameObject(&scene, holder), "holder");
    luabridge::setGlobal(L, GameObject(&scene, item), "item");
    EXPECT_EQ(runHierarchyLua(L, R"(
        -- moved this frame: the world matrix catches up only at the transform update
        holder.position = Vector3(20, 0, 0)
        item:setParent(holder)
        assert(item.parent.entity == holder.entity, "reparented")
        assert(item.position == Vector3(-19, 2, 3), "world kept against where the holder is now: local " .. tostring(item.position))
        item.parent = nil
        assert(item.parent == nil, "back to the root")
        assert(item.position == Vector3(1, 2, 3), "world kept at the root: " .. tostring(item.position))
        item:setParent(holder, false)
        assert(item.position == Vector3(1, 2, 3), "local kept")
    )"), "");
}

TEST(LuaHierarchy, SetParentRefusesCycleAndOtherScene){
    Scene scene;
    Scene other;
    const Entity parent = named(scene, "Parent");
    const Entity child = named(scene, "Child", parent);
    const Entity stranger = named(other, "Stranger");

    GameObject parentObject(&scene, parent);
    const GameObject childObject(&scene, child);
    parentObject.setParent(&childObject);
    EXPECT_FALSE(parentObject.getParent().has_value());  // its own child: refused
    parentObject.setParent(&parentObject);
    EXPECT_FALSE(parentObject.getParent().has_value());  // itself: refused

    const GameObject strangerObject(&other, stranger);
    GameObject(&scene, child).setParent(&strangerObject);
    EXPECT_EQ(scene.getComponent<Transform>(child).parent, parent);  // another scene: refused
}

// S95 REQ-3 (S17): an action has no Transform. The getters give nil and log nothing; the setters
// raise an error naming the GameObject
TEST(LuaHierarchy, NoTransformGivesNil){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

    Scene scene;
    Action action(&scene);
    scene.setEntityName(action.getEntity(), "Fade");
    ASSERT_EQ(scene.findComponent<Transform>(action.getEntity()), nullptr);

    luabridge::setGlobal(L, GameObject(&scene, action.getEntity()), "noTransform");
    EXPECT_EQ(runHierarchyLua(L, R"lua(
        local go = noTransform
        for _, name in ipairs({"getWorldPosition", "getWorldRotation", "getWorldScale"}) do
            assert(go[name](go) == nil, name .. " is nil")
        end
        for _, name in ipairs({"position", "rotation", "scale", "parent", "localMatrix", "modelMatrix", "normalMatrix"}) do
            assert(go[name] == nil, name .. " is nil")
        end
        local setters = {
            function() go.position = Vector3(1, 2, 3) end,
            function() go:setPosition(1, 2) end,
            function() go:setPosition(1, 2, 3) end,
            function() go.rotation = Quaternion() end,
            function() go:setRotation(0, 90, 0) end,
            function() go.scale = Vector3(2, 2, 2) end,
            function() go:setScale(2) end,
            function() go.localMatrix = Matrix4() end,
            function() go.parent = nil end,
            function() go:setParent(nil) end,
        }
        for i, setter in ipairs(setters) do
            local ok, message = pcall(setter)
            assert(not ok, "setter " .. i .. " raises")
            assert(tostring(message):find("GameObject 'Fade' has no Transform", 1, true),
                "setter " .. i .. " names it: " .. tostring(message))
        end
    )lua"), "");
    EXPECT_NO_ENGINE_ERRORS();
}

// with a Transform the same members read and write it (the optional getters keep the values)
TEST(LuaHierarchy, TransformMembersReadAndWrite){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

    Scene scene;
    const Entity mover = named(scene, "Mover");
    luabridge::setGlobal(L, GameObject(&scene, mover), "mover");
    EXPECT_EQ(runHierarchyLua(L, R"lua(
        mover:setPosition(1, 2)
        assert(mover.position == Vector3(1, 2, 0), "(x, y): z is 0")
        mover:setPosition(1, 2, 3)
        assert(mover.position == Vector3(1, 2, 3), "(x, y, z)")
        mover.scale = Vector3(2, 3, 4)
        assert(mover.scale == Vector3(2, 3, 4), "scale")
        mover:setScale(5)
        assert(mover.scale == Vector3(5, 5, 5), "uniform scale")
        mover:setRotation(0, 0, 90)
        assert(mover.rotation == Quaternion(0, 0, 90), "rotation")
        assert(mover:getWorldPosition() ~= nil and mover.modelMatrix ~= nil, "world values")
    )lua"), "");
    EXPECT_NO_ENGINE_ERRORS();
}

// S95 AC-5 (S16): two children named alike under different parents are told apart by the parent
TEST(LuaHierarchy, FindEntityUnderParent){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

    Scene scene;
    const Entity a = named(scene, "A");
    const Entity b = named(scene, "B");
    const Entity blueA = named(scene, "Blue", a);
    const Entity blueB = named(scene, "Blue", b);
    EXPECT_EQ(scene.findEntity("Blue", b), blueB);
    EXPECT_EQ(scene.findEntity("Blue", a), blueA);

    luabridge::setGlobal(L, &scene, "hierScene");
    luabridge::setGlobal(L, GameObject(&scene, b), "hierB");
    lua_pushinteger(L, a); lua_setglobal(L, "A_ID");
    lua_pushinteger(L, b); lua_setglobal(L, "B_ID");
    lua_pushinteger(L, blueA); lua_setglobal(L, "BLUE_A");
    lua_pushinteger(L, blueB); lua_setglobal(L, "BLUE_B");
    EXPECT_EQ(runHierarchyLua(L, R"lua(
        assert(hierScene:findEntity("Blue", B_ID) == BLUE_B, "B's Blue")
        assert(hierScene:findEntity("Blue", A_ID) == BLUE_A, "A's Blue")
        local found = hierB:findChild("Blue")
        assert(found and found.entity == BLUE_B, "findChild agrees")
        assert(found.parent.entity == B_ID, "its parent is B")
    )lua"), "");
}

// #1025: scene:findEntity takes GameObject.find's paths (inactive objects too, exact names
// first); GameObject.find's own forms are pinned here as they were (one path rule for both)
TEST(LuaHierarchy, FindByPath){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

    Scene scene;
    const Entity menu = named(scene, "MainMenu");
    const Entity hud = named(scene, "GameplayHUD");
    const Entity menuSafe = named(scene, "SafeArea", menu);
    const Entity hudSafe = named(scene, "SafeArea", hud);
    const Entity hudScore = named(scene, "Score", hudSafe);
    const Entity off = named(scene, "Off");
    const Entity offScore = named(scene, "Score", off);
    scene.setEntityActive(off, false);
    const Entity slashed = named(scene, "Menu/Item");
    Engine::setScene(&scene);

    luabridge::setGlobal(L, &scene, "pathScene");
    lua_pushinteger(L, hud); lua_setglobal(L, "HUD");
    lua_pushinteger(L, menuSafe); lua_setglobal(L, "MENU_SAFE");
    lua_pushinteger(L, hudSafe); lua_setglobal(L, "HUD_SAFE");
    lua_pushinteger(L, hudScore); lua_setglobal(L, "HUD_SCORE");
    lua_pushinteger(L, offScore); lua_setglobal(L, "OFF_SCORE");
    lua_pushinteger(L, slashed); lua_setglobal(L, "SLASHED");
    const std::string result = runHierarchyLua(L, R"lua(
        local s = pathScene
        assert(s:findEntity("SafeArea") == MENU_SAFE, "a bare name: the first, as before")
        assert(s:findEntity("GameplayHUD/SafeArea") == HUD_SAFE, "Parent/Child")
        assert(s:findEntity("/GameplayHUD/SafeArea/Score") == HUD_SCORE, "from a root, three levels")
        assert(s:findEntity("SafeArea/Score") == HUD_SCORE, "from any depth")
        assert(s:findEntity("Off/Score") == OFF_SCORE, "inactive objects too")
        assert(s:findEntity("Menu/Item") == SLASHED, "an entity's own name first")
        assert(s:findEntity("MainMenu/Score") == 0, "a miss is 0")
        assert(s:findEntity("SafeArea/Score", HUD) == HUD_SCORE, "below a parent")
        assert(s:findEntity("/Score", HUD) == 0, "a leading '/': a direct child of the parent")

        -- GameObject.find, unchanged: active objects only, a path from any depth or from a root
        assert(GameObject.find("SafeArea").entity == MENU_SAFE, "find: bare name")
        assert(GameObject.find("GameplayHUD/SafeArea").entity == HUD_SAFE, "find: Parent/Child")
        assert(GameObject.find("SafeArea/Score").entity == HUD_SCORE, "find: from any depth")
        assert(GameObject.find("/GameplayHUD/SafeArea/Score").entity == HUD_SCORE, "find: from a root")
        assert(GameObject.find("/SafeArea/Score") == nil, "find: SafeArea is not a root")
        assert(GameObject.find("Off/Score") == nil, "find: inactive skipped")
        assert(GameObject.find("Nope") == nil and GameObject.find("SafeArea/") == nil, "find: misses")
    )lua");
    Engine::setScene(nullptr);
    EXPECT_EQ(result, "");
}

namespace {

    // the world values a frame's transform pass computes, its flags cleared after (as
    // RenderSystem::update leaves them)
    void propagateAndClear(Scene& scene){
        auto transforms = scene.getComponentArray<Transform>();
        propagateTransforms(scene, [&scene](Transform& transform, Entity entity){
            computeWorldTransform(scene, transform, entity);
        });
        for (size_t i = 0; i < transforms->size(); i++){
            transforms->getComponentFromIndex(i).needUpdate = false;
        }
    }

    bool sameWorldBits(const void* a, const void* b, size_t size){
        return std::memcmp(a, b, size) == 0;
    }

}

// S95 AC-10 (REQ-6, S26): a parent moved in onUpdate; its child's getWorldPosition, Rotation,
// Scale and modelMatrix read in the same call are the values the transform pass gives after it,
// bit for bit, and reading them changes nothing (no flag, no stored value). Red: last frame's
TEST(LuaHierarchy, WorldPoseFreshAfterParentMove){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

    Scene scene;
    const Entity root = named(scene, "Root");
    const Entity parent = named(scene, "Parent", root);
    const Entity child = named(scene, "Child", parent);
    Transform& rootTransform = scene.getComponent<Transform>(root);
    rootTransform.position = Vector3(-4.0f, 1.5f, 2.0f);
    rootTransform.rotation = Quaternion(20.0f, Vector3(0.0f, 1.0f, 0.0f));
    Transform& childTransform = scene.getComponent<Transform>(child);
    childTransform.position = Vector3(1.0f, 2.0f, -3.0f);
    childTransform.rotation = Quaternion(35.0f, Vector3(0.3f, 1.0f, 0.2f).normalize());
    childTransform.scale = Vector3(1.5f, 0.5f, 2.0f);
    propagateAndClear(scene);

    luabridge::setGlobal(L, GameObject(&scene, parent), "poseParent");
    luabridge::setGlobal(L, GameObject(&scene, child), "poseChild");
    ASSERT_EQ(runHierarchyLua(L, R"lua(
        Engine.onUpdate:add("worldPoseFresh", function()
            poseParent.position = Vector3(7, -2, 5)
            poseParent:setRotation(10, 70, -30)
            poseParent.scale = Vector3(2, 3, 0.5)
            poseSeen = {
                position = poseChild:getWorldPosition(),
                rotation = poseChild:getWorldRotation(),
                scale = poseChild:getWorldScale(),
                model = poseChild.modelMatrix,
            }
        end)
    )lua"), "");
    const Transform before = scene.getComponent<Transform>(child);
    Engine::onUpdate.call();
    Engine::onUpdate.remove("worldPoseFresh");

    // nothing written: the child is as it was, its parent still waits for the pass
    const Transform& after = scene.getComponent<Transform>(child);
    EXPECT_FALSE(after.needUpdate);
    EXPECT_TRUE(scene.getComponent<Transform>(parent).needUpdate);
    EXPECT_TRUE(sameWorldBits(&after.worldPosition, &before.worldPosition, sizeof(Vector3)));
    EXPECT_TRUE(sameWorldBits(&after.modelMatrix, &before.modelMatrix, sizeof(Matrix4)));

    ASSERT_EQ(runHierarchyLua(L, "poseSeenPosition = poseSeen.position; poseSeenRotation = poseSeen.rotation; "
                        "poseSeenScale = poseSeen.scale; poseSeenModel = poseSeen.model; poseSeen = nil"), "");
    const Vector3 seenPosition = luabridge::getGlobal(L, "poseSeenPosition").cast<Vector3>().value();
    const Quaternion seenRotation = luabridge::getGlobal(L, "poseSeenRotation").cast<Quaternion>().value();
    const Vector3 seenScale = luabridge::getGlobal(L, "poseSeenScale").cast<Vector3>().value();
    const Matrix4 seenModel = luabridge::getGlobal(L, "poseSeenModel").cast<Matrix4>().value();

    propagateAndClear(scene);
    const Transform& world = scene.getComponent<Transform>(child);
    EXPECT_TRUE(sameWorldBits(&seenPosition, &world.worldPosition, sizeof(Vector3)))
        << "position " << seenPosition.x << " " << seenPosition.y << " " << seenPosition.z << " after the pass "
        << world.worldPosition.x << " " << world.worldPosition.y << " " << world.worldPosition.z;
    EXPECT_TRUE(sameWorldBits(&seenRotation, &world.worldRotation, sizeof(Quaternion))) << "rotation";
    EXPECT_TRUE(sameWorldBits(&seenScale, &world.worldScale, sizeof(Vector3))) << "scale";
    EXPECT_TRUE(sameWorldBits(&seenModel, &world.modelMatrix, sizeof(Matrix4))) << "modelMatrix";
    // the values did move: the check compares this frame's pose, not two stale ones
    EXPECT_FALSE(sameWorldBits(&before.worldPosition, &world.worldPosition, sizeof(Vector3)));

    ASSERT_EQ(runHierarchyLua(L, "poseParent = nil; poseChild = nil; poseSeenPosition = nil; poseSeenRotation = nil; "
                        "poseSeenScale = nil; poseSeenModel = nil"), "");
    EXPECT_NO_ENGINE_ERRORS();
}

// S95 REQ-11: Camera(scene) keeps target mode, as before (old scripts that look at the origin keep
// their view); useTarget = false aims it with its Transform rotation, as the editor's
// GameObject > Camera; setTarget and assigning target turn target mode on again
TEST(LuaHierarchy, CameraUseTargetSwitchesToRotation){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

    Scene scene;
    luabridge::setGlobal(L, &scene, "cameraTestScene");
    ASSERT_EQ(runHierarchyLua(L, R"(
        cameraTest = Camera(cameraTestScene)
        assert(cameraTest.useTarget == true, "a new camera keeps target mode, as before")
        assert(cameraTest:isUsingTarget() == true)
        cameraTest.useTarget = false
        assert(cameraTest:isUsingTarget() == false, "useTarget = false aims it with its rotation")
        cameraTest.position = Vector3(0, 0, 5)
        cameraTest.rotation = Quaternion(90, Vector3(0, 1, 0))
        cameraTestEntity = cameraTest.entity
    )"), "");

    lua_getglobal(L, "cameraTestEntity");
    const Entity entity = static_cast<Entity>(lua_tointeger(L, -1));
    lua_pop(L, 1);
    ASSERT_TRUE(scene.findComponent<CameraComponent>(entity));
    Camera camera(&scene, entity);
    camera.updateTransform();
    camera.updateCamera();
    // the point one unit ahead along rotation * -Z is straight ahead in view space (a look-at of
    // the origin from (0, 0, 5) would put it to the side)
    const Transform& transform = scene.getComponent<Transform>(camera.getEntity());
    const Vector3 ahead = camera.getViewMatrix() * (transform.worldPosition + transform.worldRotation * Vector3(0, 0, -1));
    EXPECT_NEAR(ahead.x, 0.0f, 1e-4f);
    EXPECT_NEAR(ahead.y, 0.0f, 1e-4f);
    EXPECT_NEAR(ahead.z, -1.0f, 1e-4f);

    EXPECT_EQ(runHierarchyLua(L, R"(
        cameraTest:setTarget(0, 0, 0)
        assert(cameraTest.useTarget == true, "setTarget turns target mode on")
        cameraTest.useTarget = false
        assert(cameraTest.useTarget == false)
        cameraTest.target = Vector3(1, 2, 3)
        assert(cameraTest.useTarget == true, "assigning target turns it on")
        cameraTest = nil
        cameraTestEntity = nil
        cameraTestScene = nil
    )"), "");
    camera.updateCamera();
    EXPECT_EQ(camera.getViewMatrix(), Matrix4::lookAtMatrix(transform.worldPosition, Vector3(1, 2, 3), Vector3(0, 1, 0)));
}

// #1062: getWorldDirection is the view's +Z axis, pointing back at the eye (editor code and games
// rely on it); getWorldForward is the way the camera looks, Unity's transform.forward
TEST(LuaHierarchy, CameraWorldForwardIsTheViewDirection){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

    Scene scene;
    Camera camera(&scene);
    camera.setUseTarget(false);
    camera.setPosition(0.0f, 0.0f, 5.0f);
    camera.updateTransform();
    camera.updateCamera();
    luabridge::setGlobal(L, &scene, "forwardScene");
    lua_pushinteger(L, camera.getEntity()); lua_setglobal(L, "FORWARD_CAMERA");
    // not turned: it looks down -Z
    ASSERT_EQ(runHierarchyLua(L, R"(
        local camera = Camera(forwardScene, FORWARD_CAMERA)
        local f = camera:getWorldForward()
        local d = camera:getWorldDirection()
        assert(math.abs(f.x) < 1e-5 and math.abs(f.y) < 1e-5 and math.abs(f.z + 1) < 1e-5, "forward " .. f.x .. " " .. f.y .. " " .. f.z)
        assert(math.abs(d.x) < 1e-5 and math.abs(d.y) < 1e-5 and math.abs(d.z - 1) < 1e-5, "direction " .. d.x .. " " .. d.y .. " " .. d.z)
        camera.rotation = Quaternion(90, Vector3(0, 1, 0))
    )"), "");

    // turned a quarter round Y: forward is where a point ahead of the eye lies, rotation * -Z
    camera.updateTransform();
    camera.updateCamera();
    const Transform& transform = scene.getComponent<Transform>(camera.getEntity());
    const Vector3 ahead = transform.worldRotation * Vector3(0, 0, -1);
    EXPECT_NEAR(std::fabs(ahead.x), 1.0f, 1e-4f) << "the turn puts the view along X";
    lua_pushnumber(L, ahead.x); lua_setglobal(L, "AHEAD_X");
    lua_pushnumber(L, ahead.z); lua_setglobal(L, "AHEAD_Z");
    EXPECT_EQ(runHierarchyLua(L, R"(
        local camera = Camera(forwardScene, FORWARD_CAMERA)
        local f = camera:getWorldForward()
        local d = camera:getWorldDirection()
        assert(math.abs(f.x - AHEAD_X) < 1e-4 and math.abs(f.z - AHEAD_Z) < 1e-4, "forward " .. f.x .. " " .. f.z)
        assert(math.abs(d.x + AHEAD_X) < 1e-4 and math.abs(d.z + AHEAD_Z) < 1e-4, "direction " .. d.x .. " " .. d.z)
        forwardScene = nil; FORWARD_CAMERA = nil; AHEAD_X = nil; AHEAD_Z = nil
    )"), "");
}

// #400, #411: Unity's WorldToScreenPoint / ScreenToWorldPoint from the camera's pose now: after
// the camera or its rig moved in the frame (its matrices still the last update's), the projection
// and screenToRay follow the move, in C++ and Lua
TEST(LuaHierarchy, CameraWorldToScreenPointUsesTheCurrentPose){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    if (Engine::getCanvasWidth() <= 0 || Engine::getCanvasHeight() <= 0){
        Engine::setCanvasSize(640, 360);
    }
    const float width = (float)Engine::getCanvasWidth();
    const float height = (float)Engine::getCanvasHeight();

    Scene scene;
    const Entity rig = named(scene, "Rig");
    Camera camera(&scene);
    camera.setUseTarget(false);
    camera.setAspect(width / height);
    camera.setPosition(0.0f, 0.0f, 5.0f);
    updateWorld(scene);
    camera.updateCamera();
    scene.getComponent<CameraComponent>(camera.getEntity()).needUpdate = false;
    scene.getComponent<Transform>(camera.getEntity()).needUpdate = false;

    // straight ahead: the canvas centre, 5 units in front; a point projects and comes back
    Vector3 screen = camera.worldToScreenPoint(Vector3(0.0f, 0.0f, 0.0f));
    EXPECT_NEAR(screen.x, width * 0.5f, 1e-3f);
    EXPECT_NEAR(screen.y, height * 0.5f, 1e-3f);
    EXPECT_NEAR(screen.z, 5.0f, 1e-4f);
    const Vector3 point(1.0f, 0.5f, -2.0f);
    screen = camera.worldToScreenPoint(point);
    EXPECT_GT(screen.x, width * 0.5f);
    EXPECT_LT(screen.y, height * 0.5f) << "y grows down the canvas";
    const Vector3 back = camera.screenToWorldPoint(screen);
    EXPECT_NEAR(back.x, point.x, 1e-3f);
    EXPECT_NEAR(back.y, point.y, 1e-3f);
    EXPECT_NEAR(back.z, point.z, 1e-3f);
    EXPECT_LT(camera.worldToScreenPoint(Vector3(0.0f, 0.0f, 9.0f)).z, 0.0f) << "behind the camera";

    // moved this frame: the stored matrices are the last update's, the projection is not
    camera.setPosition(2.0f, 0.0f, 5.0f);
    const Vector4 stale = camera.getViewProjectionMatrix() * Vector4(2.0f, 0.0f, 0.0f, 1.0f);
    EXPECT_GT(std::fabs(stale.x / stale.w), 0.1f) << "the stored matrices are last frame's";
    screen = camera.worldToScreenPoint(Vector3(2.0f, 0.0f, 0.0f));
    EXPECT_NEAR(screen.x, width * 0.5f, 1e-3f);
    EXPECT_NEAR(screen.y, height * 0.5f, 1e-3f);
    const Ray ray = camera.screenToRay(width * 0.5f, height * 0.5f);
    EXPECT_NEAR(ray.getOrigin().x, 2.0f, 1e-3f);
    EXPECT_NEAR(ray.getDirection().normalize().z, -1.0f, 1e-4f);

    // a parent moved: the world pose now
    GameObject rigObject(&scene, rig);
    camera.setParent(&rigObject, false);
    scene.getComponent<Transform>(rig).position = Vector3(0.0f, 3.0f, 0.0f);
    scene.getComponent<Transform>(rig).needUpdate = true;
    screen = camera.worldToScreenPoint(Vector3(2.0f, 3.0f, 0.0f));
    EXPECT_NEAR(screen.x, width * 0.5f, 1e-3f);
    EXPECT_NEAR(screen.y, height * 0.5f, 1e-3f);

    luabridge::setGlobal(L, &scene, "projectionScene");
    lua_pushinteger(L, camera.getEntity()); lua_setglobal(L, "PROJECTION_CAMERA");
    lua_pushnumber(L, width); lua_setglobal(L, "CANVAS_W");
    lua_pushnumber(L, height); lua_setglobal(L, "CANVAS_H");
    EXPECT_EQ(runHierarchyLua(L, R"(
        local camera = Camera(projectionScene, PROJECTION_CAMERA)
        local p = camera:worldToScreenPoint(Vector3(2, 3, -1))
        assert(math.abs(p.x - CANVAS_W / 2) < 1e-3 and math.abs(p.y - CANVAS_H / 2) < 1e-3, p.x .. " " .. p.y)
        assert(math.abs(p.z - 6) < 1e-3, "6 units in front: " .. p.z)
        local w = camera:screenToWorldPoint(p)
        assert(math.abs(w.x - 2) < 1e-3 and math.abs(w.y - 3) < 1e-3 and math.abs(w.z + 1) < 1e-3)
        projectionScene = nil; PROJECTION_CAMERA = nil; CANVAS_W = nil; CANVAS_H = nil
    )"), "");
}

// #409: Unity's GetComponent<T>() by a wrapper's name: whether a GameObject has a component, its
// wrapper or nil (no error on first use), Scene:hasComponent for a bare entity; an unknown name is an
// error naming the fix, and the error of a wrapper over a missing component names the component
TEST(LuaHierarchy, HasComponentAndGetComponent){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

    Scene scene;
    const Entity plain = named(scene, "Plain");
    const Entity viewer = named(scene, "Viewer");
    scene.addComponent<CameraComponent>(viewer, {});
    luabridge::setGlobal(L, &scene, "componentScene");
    lua_pushinteger(L, plain); lua_setglobal(L, "PLAIN");
    lua_pushinteger(L, viewer); lua_setglobal(L, "VIEWER");
    EXPECT_EQ(runHierarchyLua(L, R"(
        local plain = GameObject(componentScene, PLAIN)
        local viewer = GameObject(componentScene, VIEWER)
        assert(viewer:hasComponent("Camera") == true and viewer:hasComponent("Mesh") == false)
        assert(plain:hasComponent("Camera") == false)
        assert(plain:getComponent("Camera") == nil, "nil, not an error, without the component")
        local camera = viewer:getComponent("Camera")
        assert(camera ~= nil and camera.entity == VIEWER and camera.yfov > 0, "the Camera wrapper")
        assert(componentScene:hasComponent(VIEWER, "Camera") == true)
        assert(componentScene:hasComponent(PLAIN, "Camera") == false)
        assert(componentScene:hasComponent(0, "Camera") == false, "the null entity has none")
    )"), "");

    std::string error = runHierarchyLua(L, "GameObject(componentScene, VIEWER):hasComponent('camera')");
    EXPECT_NE(error.find("did you mean \"Camera\""), std::string::npos) << error;
    error = runHierarchyLua(L, "componentScene:hasComponent(VIEWER, 'Enemy')");
    EXPECT_NE(error.find("'Enemy' is not a component type"), std::string::npos) << error;
    EXPECT_NE(error.find("getScript"), std::string::npos) << error;

    // the engine error of a wrapper over an entity without its component names both
    error = runHierarchyLua(L, "local fov = Camera(componentScene, PLAIN).yfov");
    EXPECT_NE(error.find("CameraComponent"), std::string::npos) << error;
    EXPECT_NE(error.find("entity " + std::to_string(plain)), std::string::npos) << error;

    ASSERT_EQ(runHierarchyLua(L, "componentScene = nil; PLAIN = nil; VIEWER = nil"), "");
}

// #987: every wrapper class bound over a GameObject is a getComponent name: getComponent("Animator")
// was refused because the names were hand-kept lists apart from the bound classes. A bound class
// without a case here fails; each component wrapper finds its component (getComponent,
// hasComponent, Scene:hasComponent, a typed reference) as an object of its own class, and adds
// nothing to a GameObject without it, a typed reference included (its constructor would)
TEST(LuaHierarchy, EveryWrapperClassIsAComponentType){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

#define JASPER_WRAPPER_CASE(Type, Component) WrapperCase{#Type, &addWrapperComponent<Component>, &hasWrapperComponent<Component>}
    const std::vector<WrapperCase> cases = {
        JASPER_WRAPPER_CASE(Camera, CameraComponent),
        JASPER_WRAPPER_CASE(CameraFollow, CameraFollowComponent),
        JASPER_WRAPPER_CASE(CameraShaker, CameraShakerComponent),
        JASPER_WRAPPER_CASE(PixelPerfectCamera, PixelPerfectCameraComponent),
        JASPER_WRAPPER_CASE(Light, LightComponent),
        JASPER_WRAPPER_CASE(Light2D, Light2DComponent),
        JASPER_WRAPPER_CASE(ShadowCaster2D, ShadowCaster2DComponent),
        JASPER_WRAPPER_CASE(CapsuleShadowCaster, CapsuleShadowCasterComponent),
        JASPER_WRAPPER_CASE(Mesh, MeshComponent),
        JASPER_WRAPPER_CASE(Mirror, MirrorComponent),
        JASPER_WRAPPER_CASE(Model, ModelComponent),
        JASPER_WRAPPER_CASE(MeshPolygon, MeshPolygonComponent),
        JASPER_WRAPPER_CASE(Sprite, SpriteComponent),
        JASPER_WRAPPER_CASE(SpriteSkin, SpriteSkinComponent),
        JASPER_WRAPPER_CASE(SpriteBatch, SpriteBatchComponent),
        JASPER_WRAPPER_CASE(SortingGroup, SortingGroupComponent),
        JASPER_WRAPPER_CASE(Terrain, TerrainComponent),
        JASPER_WRAPPER_CASE(Tilemap, TilemapComponent),
        JASPER_WRAPPER_CASE(TilemapLayer, TilemapLayerComponent),
        JASPER_WRAPPER_CASE(Grid, GridComponent),
        JASPER_WRAPPER_CASE(Lattice, LatticeComponent),
        JASPER_WRAPPER_CASE(SpringBones, SpringBonesComponent),
        JASPER_WRAPPER_CASE(Points, PointsComponent),
        JASPER_WRAPPER_CASE(LineRenderer, LineRendererComponent),
        JASPER_WRAPPER_CASE(TrailRenderer, TrailRendererComponent),
        JASPER_WRAPPER_CASE(DecalProjector, DecalProjectorComponent),
        JASPER_WRAPPER_CASE(Outline, OutlineComponent),
        JASPER_WRAPPER_CASE(VertexColors, VertexColorsComponent),
        JASPER_WRAPPER_CASE(VisualEffect, VisualEffectComponent),
        JASPER_WRAPPER_CASE(TitleArt, TitleArtRendererComponent),
        JASPER_WRAPPER_CASE(Bone, BoneComponent),
        JASPER_WRAPPER_CASE(Fog, FogComponent),
        JASPER_WRAPPER_CASE(FogZone, FogZoneComponent),
        JASPER_WRAPPER_CASE(LocalVolumetricFog, LocalVolumetricFogComponent),
        JASPER_WRAPPER_CASE(PostProcessingVolume, PostProcessingVolumeComponent),
        JASPER_WRAPPER_CASE(VolumetricClouds, VolumetricCloudsComponent),
        JASPER_WRAPPER_CASE(Skybox, SkyboxComponent),
        JASPER_WRAPPER_CASE(ReflectionProbe, ReflectionProbeComponent),
        JASPER_WRAPPER_CASE(WaterVolume, WaterVolumeComponent),
        JASPER_WRAPPER_CASE(WaterExcluder, WaterExcluderComponent),
        JASPER_WRAPPER_CASE(WaterWake, WaterWakeComponent),
        JASPER_WRAPPER_CASE(FluidSimulation, FluidSimulationComponent),
        JASPER_WRAPPER_CASE(AudioSource, AudioSourceComponent),
        JASPER_WRAPPER_CASE(VideoPlayer, VideoPlayerComponent),
        JASPER_WRAPPER_CASE(RectTransform, RectTransformComponent),
        JASPER_WRAPPER_CASE(CanvasGroup, CanvasGroupComponent),
        JASPER_WRAPPER_CASE(LayoutGroup, LayoutGroupComponent),
        JASPER_WRAPPER_CASE(Polygon, PolygonComponent),
        JASPER_WRAPPER_CASE(Text, TextComponent),
        JASPER_WRAPPER_CASE(TextMesh, TextMeshComponent),
        JASPER_WRAPPER_CASE(Image, ImageComponent),
        JASPER_WRAPPER_CASE(Button, ButtonComponent),
        JASPER_WRAPPER_CASE(Panel, PanelComponent),
        JASPER_WRAPPER_CASE(Scrollbar, ScrollbarComponent),
        JASPER_WRAPPER_CASE(Slider, SliderComponent),
        JASPER_WRAPPER_CASE(Progressbar, ProgressbarComponent),
        JASPER_WRAPPER_CASE(InputField, InputFieldComponent),
        JASPER_WRAPPER_CASE(OnScreenStick, OnScreenStickComponent),
        JASPER_WRAPPER_CASE(OnScreenButton, OnScreenButtonComponent),
        JASPER_WRAPPER_CASE(TouchArea, TouchAreaComponent),
        JASPER_WRAPPER_CASE(WorldMarker, WorldMarkerComponent),
#if JASPERENGINE_HTMLUI
        JASPER_WRAPPER_CASE(UIDocument, UIDocumentComponent),
#endif
        JASPER_WRAPPER_CASE(Spline, SplineComponent),
        JASPER_WRAPPER_CASE(SplineExtrude, SplineExtrudeComponent),
        JASPER_WRAPPER_CASE(SplineInstantiate, SplineInstantiateComponent),
        JASPER_WRAPPER_CASE(SplineAnimate, SplineAnimateComponent),
#if JASPERENGINE_VOXEL
        JASPER_WRAPPER_CASE(VoxelVolume, VoxelVolumeComponent),
#endif
#if JASPERENGINE_TERRAIN_WORLD
        JASPER_WRAPPER_CASE(TerrainWorld, TerrainWorldComponent),
#endif
        JASPER_WRAPPER_CASE(WorldLevel, LevelComponent),
        JASPER_WRAPPER_CASE(LevelWorld, LevelWorldComponent),
        JASPER_WRAPPER_CASE(NavMeshAgent, NavMeshAgentComponent),
        JASPER_WRAPPER_CASE(NavMeshSurface, NavMeshSurfaceComponent),
        JASPER_WRAPPER_CASE(NavMeshObstacle, NavMeshObstacleComponent),
        JASPER_WRAPPER_CASE(NavMeshLink, NavMeshLinkComponent),
        JASPER_WRAPPER_CASE(NavMeshModifier, NavMeshModifierComponent),
        JASPER_WRAPPER_CASE(NavGrid, NavGridComponent),
        JASPER_WRAPPER_CASE(HitStopExempt, HitStopExemptComponent),
        JASPER_WRAPPER_CASE(SimulationCulling, SimulationCullingComponent),
#if JASPERENGINE_DIALOGUE_ENABLED
        JASPER_WRAPPER_CASE(DialogueRunner, DialogueRunnerComponent),
#endif
#ifdef JASPERENGINE_PHYSICS_2D
        JASPER_WRAPPER_CASE(Rigidbody2D, Rigidbody2DComponent),
        JASPER_WRAPPER_CASE(Joint2D, Joint2DComponent),
        JASPER_WRAPPER_CASE(CharacterController2D, CharacterController2DComponent),
#endif
#ifdef JASPERENGINE_PHYSICS_3D
        JASPER_WRAPPER_CASE(Rigidbody, RigidbodyComponent),
        JASPER_WRAPPER_CASE(Joint3D, Joint3DComponent),
        JASPER_WRAPPER_CASE(CharacterController, CharacterControllerComponent),
        JASPER_WRAPPER_CASE(Buoyancy, BuoyancyComponent),
        JASPER_WRAPPER_CASE(Ragdoll, RagdollComponent),
        JASPER_WRAPPER_CASE(WheelCollider, WheelColliderComponent),
        JASPER_WRAPPER_CASE(VehicleDrivetrain, VehicleDrivetrainComponent),
#endif
        JASPER_WRAPPER_CASE(Animator, AnimatorComponent),
        JASPER_WRAPPER_CASE(AnimationPlayer, AnimationPlayerComponent),
        JASPER_WRAPPER_CASE(PoseAnimator, PoseAnimatorComponent),
        JASPER_WRAPPER_CASE(VertexAnimator, VertexAnimatorComponent),
        JASPER_WRAPPER_CASE(ParticleSystem, ParticleSystemComponent),
        JASPER_WRAPPER_CASE(Action, ActionComponent),
        JASPER_WRAPPER_CASE(Tween, TweenComponent),
        JASPER_WRAPPER_CASE(AlphaTween, AlphaTweenComponent),
        JASPER_WRAPPER_CASE(ColorTween, ColorTweenComponent),
        JASPER_WRAPPER_CASE(PositionTween, PositionTweenComponent),
        JASPER_WRAPPER_CASE(RotationTween, RotationTweenComponent),
        JASPER_WRAPPER_CASE(ScaleTween, ScaleTweenComponent),
        JASPER_WRAPPER_CASE(Animation, AnimationComponent),
        JASPER_WRAPPER_CASE(SpriteAnimation, SpriteAnimationComponent),
        JASPER_WRAPPER_CASE(KeyframeTracks, KeyframeTracksComponent),
        JASPER_WRAPPER_CASE(MorphTracks, MorphTracksComponent),
        JASPER_WRAPPER_CASE(LatticeTracks, LatticeTracksComponent),
        JASPER_WRAPPER_CASE(RotateTracks, RotateTracksComponent),
        JASPER_WRAPPER_CASE(ScaleTracks, ScaleTracksComponent),
        JASPER_WRAPPER_CASE(TranslateTracks, TranslateTracksComponent),
    };
#undef JASPER_WRAPPER_CASE
    // the wrappers of the GameObject itself
    const std::set<std::string> objectWrappers = {"EntityHandle", "GameObject", "Primitive"};

    const std::vector<std::string> bound = boundWrapperClasses(L);
    ASSERT_GT(bound.size(), objectWrappers.size()) << "no wrapper class found: the walk over the bound classes is broken";
    const std::set<std::string> boundSet(bound.begin(), bound.end());
    std::set<std::string> caseNames;
    for (const WrapperCase& c : cases){
        caseNames.insert(c.name);
        EXPECT_TRUE(boundSet.count(c.name)) << c.name << " is not a bound wrapper class in this build (its guard differs)";
    }
    std::string missing;
    for (const std::string& name : bound){
        if (!objectWrappers.count(name) && !caseNames.count(name)){
            missing += " " + name;
        }
    }
    EXPECT_EQ(missing, "") << "bound wrapper classes without a case here: add each to this test and to LuaBinding::getWrapperTypes() "
                              "(binding/ComponentWrappersLua.cpp)";

    Scene scene;
    luabridge::setGlobal(L, &scene, "wrapperScene");
    std::string refused;
    for (const WrapperCase& c : cases){
        SCOPED_TRACE(c.name);
        const Entity without = named(scene, std::string("Without") + c.name);
        const Entity with = named(scene, std::string("With") + c.name);
        c.add(scene, with);

        lua_pushinteger(L, without); lua_setglobal(L, "WITHOUT");
        lua_pushinteger(L, with); lua_setglobal(L, "WITH");
        lua_pushstring(L, c.name); lua_setglobal(L, "WRAPPER");
        const std::string error = runHierarchyLua(L, R"(
            local without = GameObject(wrapperScene, WITHOUT)
            assert(without:getComponent(WRAPPER) == nil and without:hasComponent(WRAPPER) == false, "nil without the component")
            assert(wrapperScene:hasComponent(WITHOUT, WRAPPER) == false)
            local with = GameObject(wrapperScene, WITH)
            assert(with:hasComponent(WRAPPER) == true and wrapperScene:hasComponent(WITH, WRAPPER) == true)
            WRAPPED = with:getComponent(WRAPPER)
            assert(WRAPPED ~= nil and WRAPPED.entity == WITH, "the wrapper of the GameObject")
        )");
        EXPECT_FALSE(c.has(scene, without)) << "a call added the component";
        // a typed script reference to a GameObject without the component reads, never adds
        const Signature before = scene.getSignature(without);
        if (LuaBinding::pushEntityHandleByType(L, &scene, without, c.name)){
            lua_pop(L, 1);
        } else {
            refused += std::string("\n") + c.name + ": a typed reference to a GameObject without the component pushed nothing";
        }
        if (!(scene.getSignature(without) == before)){
            refused += std::string("\n") + c.name + ": a typed reference added components to a GameObject without its component";
        }
        if (!error.empty()){
            refused += std::string("\n") + c.name + ": " + error;
            continue;
        }
        lua_getglobal(L, "WRAPPED");
        if (!popIsInstanceOf(L, c.name)){
            refused += std::string("\n") + c.name + ": getComponent gives an object of another class";
        }
        ASSERT_TRUE(LuaBinding::pushEntityHandleByType(L, &scene, with, c.name));
        if (!popIsInstanceOf(L, c.name)){
            refused += std::string("\n") + c.name + ": a typed reference gives an object of another class";
        }
    }
    EXPECT_EQ(refused, "") << "component wrappers getComponent refuses or gets wrong";

    // a wrapper of the GameObject itself is not a component; a suggestion is a name that works
    lua_pushinteger(L, named(scene, "Holder")); lua_setglobal(L, "WITH");
    for (const std::string& name : objectWrappers){
        const std::string error = runHierarchyLua(L, "GameObject(wrapperScene, WITH):getComponent('" + name + "')");
        EXPECT_NE(error.find("is not a component type"), std::string::npos) << name << ": " << error;
    }
    std::string error = runHierarchyLua(L, "GameObject(wrapperScene, WITH):getComponent('animator')");
    EXPECT_NE(error.find("did you mean \"Animator\""), std::string::npos) << error;
    error = runHierarchyLua(L, "GameObject(wrapperScene, WITH):getComponent('gameobject')");
    EXPECT_EQ(error.find("did you mean"), std::string::npos) << error;

    ASSERT_EQ(runHierarchyLua(L, "wrapperScene = nil; WITHOUT = nil; WITH = nil; WRAPPER = nil; WRAPPED = nil"), "");
    lua_gc(L, LUA_GCCOLLECT, 0);
}

// main.lua runs before the game's init sets a scene, so Engine.getScene() is nil there: an object
// made with it is a Lua error naming the fix, not an entity written through a null Scene (a crash
// here; on the web a page that hung before its first frame)
TEST(LuaHierarchy, ObjectsMadeWithoutASceneFail){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    for (const char* code : {"GameObject(nil)", "GameObject(nil, 1)", "Sprite(nil)", "Camera(nil)", "AudioSource(nil, true)",
                             "PositionTween(nil)", "CullingGroup(nil)"}) {
        const std::string error = runHierarchyLua(L, std::string("local object = ") + code);
        EXPECT_NE(error.find("the scene is nil"), std::string::npos) << code << ": " << error;
    }

    // a scene still makes them, over a new entity or one it has
    Scene scene;
    const Entity existing = named(scene, "Existing");
    luabridge::setGlobal(L, &scene, "testScene");
    EXPECT_EQ(runHierarchyLua(L, "local made = GameObject(testScene); assert(made.entity ~= nil)\n"
                        "local over = GameObject(testScene, " + std::to_string(existing) + "); assert(over.entity == " +
                        std::to_string(existing) + ")\n"
                        "local sound = AudioSource(testScene, false); assert(sound.entity ~= nil)"), "");
    lua_pushnil(L);
    lua_setglobal(L, "testScene");
}

// S107 R26: a Text Mesh (a Text without a RectTransform) is a TextMesh, never a Text: the Text
// handle reads the RectTransform, so getComponent finds it as a TextMesh only and Text(scene,
// entity) refuses it naming the class to use; TextMesh refuses a UI Text the other way
TEST(LuaHierarchy, TextMeshIsNotAText){
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);

    Scene scene;
    const Entity card = named(scene, "Card");
    scene.addComponent<UIComponent>(card, {});
    scene.addComponent<TextComponent>(card, {});
    scene.addComponent<TextMeshComponent>(card, {});
    const Entity label = named(scene, "Label");
    scene.addComponent<RectTransformComponent>(label, {});
    scene.addComponent<UIComponent>(label, {});
    scene.addComponent<TextComponent>(label, {});
    luabridge::setGlobal(L, &scene, "textScene");
    lua_pushinteger(L, card); lua_setglobal(L, "CARD");
    lua_pushinteger(L, label); lua_setglobal(L, "LABEL");
    EXPECT_EQ(runHierarchyLua(L, R"(
        local card = GameObject(textScene, CARD)
        assert(card:hasComponent("Text") == false and card:getComponent("Text") == nil, "a Text Mesh is no Text")
        assert(card:hasComponent("TextMesh") == true and card:getComponent("TextMesh").entity == CARD)
        local label = GameObject(textScene, LABEL)
        assert(label:hasComponent("Text") == true and label:hasComponent("TextMesh") == false, "a UI Text is no TextMesh")
        assert(TextMesh(textScene, CARD).boxWidth == 200)
    )"), "");
    std::string error = runHierarchyLua(L, "local text = Text(textScene, CARD)");
    EXPECT_NE(error.find("is a Text Mesh"), std::string::npos) << error;
    EXPECT_NE(error.find("TextMesh(scene, entity)"), std::string::npos) << error;
    error = runHierarchyLua(L, "local text = TextMesh(textScene, LABEL)");
    EXPECT_NE(error.find("is not a Text Mesh"), std::string::npos) << error;
    EXPECT_NE(error.find("Text(scene, entity)"), std::string::npos) << error;

    ASSERT_EQ(runHierarchyLua(L, "textScene = nil; CARD = nil; LABEL = nil"), "");
}

// main.lua's error (here the object of the test above, made at init) is logged and the game runs
// on in the same state: closing it left the binding's state pointer dangling, which every later
// script and frame then used (a crash on desktop, a hung web page)
TEST(LuaHierarchy, AFailingMainLuaKeepsTheState){
    test::TestTempDir dir("lua-main-error");
    test::TestTempDir::write(dir / "main.lua", "Before = 1\nlocal menu = UIDocument(Engine.getScene())\nAfter = 2\n");
    const std::string luaDir = dir.path().string();
    test::TestSystem::get().setPathProvider({nullptr, [luaDir]() { return luaDir; }, nullptr});
    LuaBinding::recreateLuaState();
    LuaBinding::init();
    lua_State* L = LuaBinding::getLuaState();
    ASSERT_NE(L, nullptr);
    EXPECT_EQ(runHierarchyLua(L, "assert(Before == 1, 'what main.lua ran before its error stays')\n"
                        "assert(After == nil, 'nothing after it ran')\n"
                        "local scene = GameObject ~= nil\nassert(scene, 'the bindings are still there')"), "");
    test::TestSystem::get().clearPathProvider();
    LuaBinding::recreateLuaState();
}

}  // namespace LuaHierarchyTest_cpp
