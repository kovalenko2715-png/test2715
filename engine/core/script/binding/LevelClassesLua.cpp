// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT
//
// Levels and Level Worlds in Lua (docs/specs/S106-level-design.md R60-R63, R125, §6.4): LevelWorld,
// WorldLevel (not Level: games have script classes of that name, D15), LevelNeighbour, LevelLayout
// and LevelStreaming. Lua is compiled as C: luaL_error longjmps over C++ frames, so the functions
// that raise errors hold nothing with a destructor when they do.

#include "LuaBinding.h"

#include "lua.hpp"

#include "LuaBridge.h"
#include "script/binding/SceneConstructors.h"
#include "LuaBridgeAddon.h"

#include "Scene.h"
#include "component/Transform.h"
#include "math/Rect.h"
#include "math/Vector2.h"
#include "math/Vector3.h"
#include "math/Vector4.h"
#include "object/level/LevelWorld.h"
#include "object/level/WorldLevel.h"

#include <optional>
#include <string>
#include <vector>

using namespace jasperengine;

namespace luabridge {
    template<> struct Stack<LevelLayout> : Enum<LevelLayout, LevelLayout::Free, LevelLayout::Grid, LevelLayout::Horizontal, LevelLayout::Vertical> {};
    template<> struct Stack<LevelStreaming> : Enum<LevelStreaming, LevelStreaming::Off, LevelStreaming::Neighbours> {};
}

#ifndef DISABLE_LUA_BINDINGS
namespace {

    LevelWorld* levelWorldArg(lua_State* L) {
        LevelWorld* world = luabridge::detail::Userdata::get<LevelWorld>(L, 1, false);
        if (!world || !world->isLevelWorld())
            luaL_error(L, "LevelWorld: the GameObject has no Level World (call it on a world: world:addFocus(obj), not world.addFocus(obj))");
        return world;
    }

    // a focus argument: a GameObject handle of the world's scene, a script instance (its self) or
    // an entity number
    bool levelFocusArg(lua_State* L, int index, Scene* scene, Entity& entity) {
        if (lua_isinteger(L, index)) {
            entity = static_cast<Entity>(lua_tointeger(L, index));
            return scene->isEntityCreated(entity);
        }
        Scene* owner = nullptr;
        if (luabridge::isInstance<EntityHandle>(L, index)) {
            auto handle = luabridge::get<EntityHandle*>(L, index);
            if (!handle || !handle.value()) return false;
            owner = handle.value()->getScene();
            entity = handle.value()->getEntity();
        } else if (lua_istable(L, index)) {
            lua_getfield(L, index, "scene");
            lua_getfield(L, index, "entity");
            const bool ok = luabridge::isInstance<Scene*>(L, -2) && lua_isinteger(L, -1);
            if (ok) {
                auto got = luabridge::get<Scene*>(L, -2);
                owner = got ? got.value() : nullptr;
                entity = static_cast<Entity>(lua_tointeger(L, -1));
            }
            lua_pop(L, 2);
            if (!ok) return false;
        } else {
            return false;
        }
        return owner == scene && scene->isEntityCreated(entity);
    }

    // world:addFocus(obj) / world:removeFocus(obj)
    int levelWorldFocus(lua_State* L, bool add) {
        LevelWorld* world = levelWorldArg(L);
        Entity focus = NULL_ENTITY;
        if (!levelFocusArg(L, 2, world->getScene(), focus))
            return luaL_error(L, "LevelWorld:%s takes a GameObject of the world's scene, a script's self or an entity number",
                              add ? "addFocus" : "removeFocus");
        if (add) world->addFocus(focus);
        else world->removeFocus(focus);
        return 0;
    }

    int levelWorldAddFocus(lua_State* L) {
        return levelWorldFocus(L, true);
    }

    int levelWorldRemoveFocus(lua_State* L) {
        return levelWorldFocus(L, false);
    }

    std::optional<WorldLevel> levelOrNil(const WorldLevel& level) {
        if (!level.isLevel()) return std::nullopt;
        return level;
    }

}
#endif //DISABLE_LUA_BINDINGS

void LuaBinding::registerLevelClasses(lua_State *L){
#ifndef DISABLE_LUA_BINDINGS
    luabridge::getGlobalNamespace(L)
        .beginNamespace("LevelLayout")
        .addVariable("FREE", LevelLayout::Free)
        .addVariable("GRID", LevelLayout::Grid)
        .addVariable("HORIZONTAL", LevelLayout::Horizontal)
        .addVariable("VERTICAL", LevelLayout::Vertical)
        .endNamespace()
        .beginNamespace("LevelStreaming")
        .addVariable("OFF", LevelStreaming::Off)
        .addVariable("NEIGHBOURS", LevelStreaming::Neighbours)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .beginClass<FunctionSubscribe<void(WorldLevel)>>("FunctionSubscribe_V_WorldLevel")
        .addFunction("add", (bool (FunctionSubscribe<void(WorldLevel)>::*)(const std::string&, lua_State*))&FunctionSubscribe<void(WorldLevel)>::add)
        .addFunction("remove", &FunctionSubscribe<void(WorldLevel)>::remove)
        .endClass()
        .beginClass<FunctionSubscribe<void(WorldLevel, WorldLevel)>>("FunctionSubscribe_V_WorldLevelWorldLevel")
        .addFunction("add", (bool (FunctionSubscribe<void(WorldLevel, WorldLevel)>::*)(const std::string&, lua_State*))&FunctionSubscribe<void(WorldLevel, WorldLevel)>::add)
        .addFunction("remove", &FunctionSubscribe<void(WorldLevel, WorldLevel)>::remove)
        .endClass();

    // A Level: a rectangle of the world holding its children
    luabridge::getGlobalNamespace(L)
        .deriveClass<WorldLevel, GameObject>("WorldLevel")
        .addConstructor(sceneconstructors::ofScene<WorldLevel>(), sceneconstructors::ofEntity<WorldLevel>())
        // world units: x, y the bottom-left corner
        .addProperty("rect", &WorldLevel::getRect)
        .addProperty("size", &WorldLevel::getSize, &WorldLevel::setSize)
        .addProperty("depth", &WorldLevel::getDepth, &WorldLevel::setDepth)
        .addProperty("color", &WorldLevel::getColor, &WorldLevel::setColor)
        // its own active flag (a Level World's streaming switches it)
        .addProperty("active", &WorldLevel::isLevelActive)
        // the Level World it is a Level of, or nil
        .addProperty("world", [](const WorldLevel* self) -> std::optional<LevelWorld> {
            const Transform* transform = self->isLevel() ? self->getScene()->findComponent<Transform>(self->getEntity()) : nullptr;
            if (!transform || transform->parent == NULL_ENTITY) return std::nullopt;
            LevelWorld world(self->getScene(), transform->parent);
            if (!world.isLevelWorld()) return std::nullopt;
            return world;
        })
        .addFunction("contains", &WorldLevel::contains)
        // the cells of a Grid whose centres lie inside it: x, y, width, height in cells
        .addFunction("cellRect", [](const WorldLevel* self, const EntityHandle* grid) -> Rect {
            return grid ? self->getCellRect(grid->getEntity()) : Rect(0.0f, 0.0f, 0.0f, 0.0f);
        })
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<LevelNeighbourInfo>("LevelNeighbour")
        .addProperty("level", [](const LevelNeighbourInfo* self) -> WorldLevel { return self->level; })
        // "n", "e", "s", "w", "ne", "nw", "se", "sw", "overlap", "above" or "below"
        .addProperty("side", [](const LevelNeighbourInfo* self) -> std::string { return self->side; })
        // a side: the span they share along it, world units (0 otherwise)
        .addProperty("from", [](const LevelNeighbourInfo* self) -> float { return self->from; })
        .addProperty("to", [](const LevelNeighbourInfo* self) -> float { return self->to; })
        .endClass();

    // The parent of Levels: their layout and, in Play, the Levels kept active around its focuses
    luabridge::getGlobalNamespace(L)
        .deriveClass<LevelWorld, GameObject>("LevelWorld")
        .addConstructor(sceneconstructors::ofScene<LevelWorld>(), sceneconstructors::ofEntity<LevelWorld>())
        .addProperty("layout", &LevelWorld::getLayout)
        .addProperty("cellSize", &LevelWorld::getCellSize)
        .addProperty("spacing", &LevelWorld::getSpacing)
        .addProperty("streaming", &LevelWorld::getStreaming, &LevelWorld::setStreaming)
        .addProperty("neighbourSteps", &LevelWorld::getNeighbourSteps, &LevelWorld::setNeighbourSteps)
        .addProperty("confineCamera", &LevelWorld::isConfineCamera, &LevelWorld::setConfineCamera)
        .addFunction("addFocus", &levelWorldAddFocus)
        .addFunction("removeFocus", &levelWorldRemoveFocus)
        // its Levels in sibling order
        .addProperty("levels", [](const LevelWorld* self) -> std::vector<WorldLevel> { return self->getLevels(); })
        // the Level holding the first focus, or nil
        .addProperty("currentLevel", [](const LevelWorld* self) -> std::optional<WorldLevel> { return levelOrNil(self->getCurrentLevel()); })
        // the Level at a world point (at `depth` when given), or nil
        .addFunction("levelAt", [](const LevelWorld* self, const Vector3& point, std::optional<int> depth) -> std::optional<WorldLevel> {
            return levelOrNil(self->levelAt(point, depth));
        })
        .addFunction("neighbours", [](const LevelWorld* self, const WorldLevel* level) -> std::vector<LevelNeighbourInfo> {
            return level ? self->getNeighbours(level->getEntity()) : std::vector<LevelNeighbourInfo>();
        })
        .addProperty("onLevelEntered",
            [](LevelWorld* self, lua_State*) { return self->getOnLevelEntered(); },
            [](LevelWorld* self, lua_State* state) { if (auto* event = self->getOnLevelEntered()) *event = state; })
        .addProperty("onLevelActivated",
            [](LevelWorld* self, lua_State*) { return self->getOnLevelActivated(); },
            [](LevelWorld* self, lua_State* state) { if (auto* event = self->getOnLevelActivated()) *event = state; })
        .addProperty("onLevelDeactivated",
            [](LevelWorld* self, lua_State*) { return self->getOnLevelDeactivated(); },
            [](LevelWorld* self, lua_State* state) { if (auto* event = self->getOnLevelDeactivated()) *event = state; })
        .endClass();
#endif //DISABLE_LUA_BINDINGS
}
