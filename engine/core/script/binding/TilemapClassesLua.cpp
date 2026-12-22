// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT
//
// Grid tilemaps in Lua (docs/specs/S50-grid-tilemap.md R80, §6.4): Grid, TilemapLayer, Tileset,
// TileFlip and TileGridLayout; Values layers and Rule layers (docs/specs/S106-level-design.md R125,
// §6.4). Lua is compiled as C: luaL_error longjmps over C++ frames, so
// functions that raise errors do their work in helpers and raise only from frames holding nothing
// with a destructor.

#include "LuaBinding.h"

#include "lua.hpp"

#include "LuaBridge.h"
#include "script/binding/SceneConstructors.h"
#include "LuaBridgeAddon.h"

#include "Scene.h"
#include "component/GridComponent.h"
#include "component/TilemapLayerComponent.h"
#include "component/Transform.h"
#include "math/Vector3.h"
#include "object/tilemap/Grid.h"
#include "object/tilemap/TilemapLayer.h"
#include "tilemap/TileRules.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace jasperengine;

namespace luabridge {
    template<> struct Stack<TileGridLayout> : Enum<TileGridLayout, TileGridLayout::Rectangle, TileGridLayout::Isometric, TileGridLayout::IsometricStaggered, TileGridLayout::Hexagon> {};
}

static_assert(TILE_FLIP_X == 16777216u && TILE_FLIP_Y == 33554432u && TILE_TRANSPOSE == 67108864u, "TileFlip's literals");

#ifndef DISABLE_LUA_BINDINGS
namespace {

    using TilemapErrorText = char[1024];

    void tilemapCopyError(TilemapErrorText& error, const std::string& text) {
        std::snprintf(error, sizeof(TilemapErrorText), "%s", text.c_str());
    }

    // the layer or Grid at argument 1, with its component: a wrapper of a GameObject without one
    // (removed since, or wrapped by TilemapLayer(scene, entity) on another GameObject) raises a
    // Lua error here, where getComponent would throw through Lua's C frames
    TilemapLayer* tilemapLayerOf(lua_State* L) {
        TilemapLayer* layer = luabridge::detail::Userdata::get<TilemapLayer>(L, 1, false);
        if (!layer || !layer->getScene()->findComponent<TilemapLayerComponent>(layer->getEntity()) || !layer->getScene()->findComponent<Transform>(layer->getEntity()))
            luaL_error(L, "TilemapLayer: the GameObject has no Tilemap Layer (call it on a layer: layer:setCell, not layer.setCell; TilemapLayer(scene) makes one)");
        return layer;
    }

    Grid* tilemapGridOf(lua_State* L) {
        Grid* grid = luabridge::detail::Userdata::get<Grid>(L, 1, false);
        if (!grid || !grid->getScene()->findComponent<GridComponent>(grid->getEntity()) || !grid->getScene()->findComponent<Transform>(grid->getEntity()))
            luaL_error(L, "Grid: the GameObject has no Grid (call it on a Grid: grid:worldToCell, not grid.worldToCell)");
        return grid;
    }

    Vector3 vectorAt(lua_State* L, int index) {
        Vector3 value(0.0f, 0.0f, 0.0f);
        if (auto got = luabridge::Stack<Vector3>::get(L, index))
            value = *got;
        return value;
    }

    // layer:getCell(x, y) -> id, flags
    int layerGetCell(lua_State* L) {
        TilemapLayer* layer = tilemapLayerOf(L);
        uint32_t flags = 0;
        const int tile = layer->getTile((int)luaL_checkinteger(L, 2), (int)luaL_checkinteger(L, 3), &flags);
        lua_pushinteger(L, tile);
        lua_pushinteger(L, (lua_Integer)flags);
        return 2;
    }

    // S106 R2: a Values layer refuses tile and terrain writes with values_layer
    bool tileWriteAllowed(TilemapLayer* layer, const char* what, TilemapErrorText& error) {
        if (!layer->isValuesLayer()) return true;
        tilemapCopyError(error, "TilemapLayer: " + tilemapvalues::valuesLayerError(what));
        return false;
    }

    int layerSetCell(lua_State* L) {
        TilemapLayer* layer = tilemapLayerOf(L);
        TilemapErrorText error;
        if (!tileWriteAllowed(layer, "setCell", error)) return luaL_error(L, "%s", error);
        layer->setCell((int)luaL_checkinteger(L, 2), (int)luaL_checkinteger(L, 3), (int)luaL_checkinteger(L, 4),
                       (uint32_t)luaL_optinteger(L, 5, 0));
        return 0;
    }

    int layerEraseCell(lua_State* L) {
        TilemapLayer* layer = tilemapLayerOf(L);
        TilemapErrorText error;
        if (!tileWriteAllowed(layer, "eraseCell", error)) return luaL_error(L, "%s", error);
        layer->eraseCell((int)luaL_checkinteger(L, 2), (int)luaL_checkinteger(L, 3));
        return 0;
    }

    int layerFill(lua_State* L) {
        TilemapLayer* layer = tilemapLayerOf(L);
        {
            TilemapErrorText error;
            if (!tileWriteAllowed(layer, "fill", error)) return luaL_error(L, "%s", error);
        }
        const CellCoord a{(int32_t)luaL_checkinteger(L, 2), (int32_t)luaL_checkinteger(L, 3)};
        const CellCoord b{(int32_t)luaL_checkinteger(L, 4), (int32_t)luaL_checkinteger(L, 5)};
        const CellRect rect = CellRect::of(a, b);
        if (rect.exceeds(MAX_TILE_REGION_CELLS))
            return luaL_error(L, "TilemapLayer: region_too_large: fill covers %I x %I cells, past the limit of %I cells (fill smaller rectangles)",
                              (lua_Integer)rect.width(), (lua_Integer)rect.height(), (lua_Integer)MAX_TILE_REGION_CELLS);
        layer->fill(a.x, a.y, b.x, b.y, (int)luaL_checkinteger(L, 6), (uint32_t)luaL_optinteger(L, 7, 0));
        return 0;
    }

    int layerWorldToCell(lua_State* L) {
        TilemapLayer* layer = tilemapLayerOf(L);
        const CellCoord cell = layer->worldToCell(vectorAt(L, 2));
        lua_pushinteger(L, cell.x);
        lua_pushinteger(L, cell.y);
        return 2;
    }

    int layerCellToWorld(lua_State* L) {
        TilemapLayer* layer = tilemapLayerOf(L);
        const Vector3 world = layer->cellToWorld((int)luaL_checkinteger(L, 2), (int)luaL_checkinteger(L, 3));
        if (!luabridge::push(L, world)) lua_pushnil(L);
        return 1;
    }

    // layer:getCellAt(point) -> tile (-1 when none), cx, cy
    int layerGetCellAt(lua_State* L) {
        TilemapLayer* layer = tilemapLayerOf(L);
        int tile = NO_TILE;
        CellCoord cell;
        layer->getCellAt(vectorAt(L, 2), tile, cell);
        lua_pushinteger(L, tile);
        lua_pushinteger(L, cell.x);
        lua_pushinteger(L, cell.y);
        return 3;
    }

    // a terrain argument: a name, or a global index (-1: none)
    bool terrainIndexOf(lua_State* L, int index, TilemapLayer* layer, int& out, TilemapErrorText& error) {
        if (lua_isinteger(L, index)) {
            out = (int)lua_tointeger(L, index);
            return true;
        }
        const std::string name = luaL_checkstring(L, index);
        out = layer->getTileset().findTerrain(name);
        if (out == NO_TERRAIN) {
            tilemapCopyError(error, "TilemapLayer: unknown terrain \"" + name + "\" (see Tileset:getTerrainCount and getTerrainName)");
            return false;
        }
        return true;
    }

    bool applyTerrain(lua_State* L, const CellRect& rect, int argument, TilemapErrorText& error) {
        TilemapLayer* layer = tilemapLayerOf(L);
        int terrain = NO_TERRAIN;
        if (!terrainIndexOf(L, argument, layer, terrain, error)) return false;
        std::string failure;
        if (!layer->paintTerrain(rect, terrain, failure)) {
            tilemapCopyError(error, "TilemapLayer: " + failure);
            return false;
        }
        return true;
    }

    int layerSetTerrain(lua_State* L) {
        TilemapErrorText error;
        const CellCoord cell{(int32_t)luaL_checkinteger(L, 2), (int32_t)luaL_checkinteger(L, 3)};
        if (!applyTerrain(L, CellRect::of(cell, cell), 4, error)) return luaL_error(L, "%s", error);
        return 0;
    }

    int layerFillTerrain(lua_State* L) {
        TilemapErrorText error;
        const CellCoord a{(int32_t)luaL_checkinteger(L, 2), (int32_t)luaL_checkinteger(L, 3)};
        const CellCoord b{(int32_t)luaL_checkinteger(L, 4), (int32_t)luaL_checkinteger(L, 5)};
        if (!applyTerrain(L, CellRect::of(a, b), 6, error)) return luaL_error(L, "%s", error);
        return 0;
    }

    bool applyRefresh(lua_State* L, TilemapErrorText& error) {
        TilemapLayer* layer = tilemapLayerOf(L);
        const CellCoord a{(int32_t)luaL_checkinteger(L, 2), (int32_t)luaL_checkinteger(L, 3)};
        const CellCoord b{(int32_t)luaL_checkinteger(L, 4), (int32_t)luaL_checkinteger(L, 5)};
        std::string failure;
        if (!layer->refreshAutotile(CellRect::of(a, b), failure)) {
            tilemapCopyError(error, "TilemapLayer: " + failure);
            return false;
        }
        return true;
    }

    int layerRefresh(lua_State* L) {
        TilemapErrorText error;
        if (!applyRefresh(L, error)) return luaL_error(L, "%s", error);
        return 0;
    }

    // ---- S106 Values layers and Rule layers (R125, §6.4)

    // a value argument: a name, a number, or nil / 0 (erase)
    bool valueArgument(lua_State* L, int index, TilemapLayer* layer, int& out, TilemapErrorText& error) {
        if (lua_isnoneornil(L, index)) {
            out = TILE_VALUE_EMPTY;
            return true;
        }
        if (lua_isinteger(L, index)) {
            out = (int)lua_tointeger(L, index);
            return true;
        }
        if (lua_type(L, index) != LUA_TSTRING) {
            tilemapCopyError(error, "TilemapLayer: a value is a name, a number, or nil to erase");
            return false;
        }
        std::string failure;
        out = tilemapvalues::valueByName(layer->getValueTable(), lua_tostring(L, index), failure);
        if (out == TILE_VALUE_EMPTY) {
            tilemapCopyError(error, "TilemapLayer: " + failure);
            return false;
        }
        return true;
    }

    bool applyValues(lua_State* L, const CellRect& rect, int argument, TileValueWrite& written, TilemapErrorText& error) {
        TilemapLayer* layer = tilemapLayerOf(L);
        int value = TILE_VALUE_EMPTY;
        if (!valueArgument(L, argument, layer, value, error)) return false;
        std::string failure;
        if (!layer->fillValue(rect.minX, rect.minY, rect.maxX, rect.maxY, value, failure, &written)) {
            tilemapCopyError(error, "TilemapLayer: " + failure);
            return false;
        }
        return true;
    }

    // layer:setValue(x, y, value) -> the cells left out by the layer's bounds (clipped_cells)
    int layerSetValue(lua_State* L) {
        TilemapErrorText error;
        TileValueWrite written;
        const CellCoord cell{(int32_t)luaL_checkinteger(L, 2), (int32_t)luaL_checkinteger(L, 3)};
        if (!applyValues(L, CellRect::of(cell, cell), 4, written, error)) return luaL_error(L, "%s", error);
        lua_pushinteger(L, (lua_Integer)written.clipped);
        return 1;
    }

    int layerFillValue(lua_State* L) {
        TilemapErrorText error;
        TileValueWrite written;
        const CellCoord a{(int32_t)luaL_checkinteger(L, 2), (int32_t)luaL_checkinteger(L, 3)};
        const CellCoord b{(int32_t)luaL_checkinteger(L, 4), (int32_t)luaL_checkinteger(L, 5)};
        if (!applyValues(L, CellRect::of(a, b), 6, written, error)) return luaL_error(L, "%s", error);
        lua_pushinteger(L, (lua_Integer)written.clipped);
        return 1;
    }

    // layer.valueTable: {value, name, color, group, collision, direction, navArea} per value
    luabridge::LuaRef layerValueTable(const TilemapLayer* layer, lua_State* L) {
        luabridge::LuaRef list = luabridge::newTable(L);
        const TileValueTableRef table = layer->getValueTable();
        if (!table.known()) return list;
        static const char* const kDirections[] = {"up", "down", "left", "right"};
        int i = 1;
        for (const TileValueDef& def : *table.values) {
            luabridge::LuaRef entry = luabridge::newTable(L);
            entry["value"] = def.value;
            entry["name"] = def.name;
            entry["color"] = def.color;
            if (!def.group.empty()) entry["group"] = def.group;
            entry["collision"] = std::string(tilerules::collisionName(def.collision));
            if (def.collision == TileValueCollision::OneWay) entry["direction"] = std::string(kDirections[(int)def.oneWay & 3]);
            if (def.navArea >= 0) entry["navArea"] = def.navArea;
            list[i++] = entry;
        }
        return list;
    }

    bool applyGroup(lua_State* L, TilemapErrorText& error) {
        TilemapLayer* layer = tilemapLayerOf(L);
        const std::string group = luaL_checkstring(L, 2);
        const bool enabled = lua_isnoneornil(L, 3) ? true : lua_toboolean(L, 3) != 0;
        std::string failure;
        if (!layer->setRuleGroupEnabled(group, enabled, failure)) {
            tilemapCopyError(error, "TilemapLayer: " + failure);
            return false;
        }
        return true;
    }

    int layerSetRuleGroupEnabled(lua_State* L) {
        TilemapErrorText error;
        if (!applyGroup(L, error)) return luaL_error(L, "%s", error);
        return 0;
    }

    bool applyRefreshRules(lua_State* L, TilemapErrorText& error) {
        TilemapLayer* layer = tilemapLayerOf(L);
        std::string failure;
        bool ok = false;
        if (lua_isnoneornil(L, 2)) {
            ok = layer->refreshRules(failure);
        } else {
            const CellCoord a{(int32_t)luaL_checkinteger(L, 2), (int32_t)luaL_checkinteger(L, 3)};
            const CellCoord b{(int32_t)luaL_checkinteger(L, 4), (int32_t)luaL_checkinteger(L, 5)};
            ok = layer->refreshRules(CellRect::of(a, b), failure);
        }
        if (!ok) tilemapCopyError(error, "TilemapLayer: " + failure);
        return ok;
    }

    int layerRefreshRules(lua_State* L) {
        TilemapErrorText error;
        if (!applyRefreshRules(L, error)) return luaL_error(L, "%s", error);
        return 0;
    }

    // layer:getGeneratedTiles(x, y) -> {tile, flags, offsetX, offsetY, alpha, order} per entry, the top first
    int layerGetGeneratedTiles(lua_State* L) {
        TilemapLayer* layer = tilemapLayerOf(L);
        const int x = (int)luaL_checkinteger(L, 2);
        const int y = (int)luaL_checkinteger(L, 3);
        const std::vector<TileEntry> entries = layer->getGeneratedTiles(x, y);
        lua_createtable(L, (int)entries.size(), 0);
        for (size_t i = 0; i < entries.size(); i++) {
            const TileEntry& entry = entries[i];
            lua_createtable(L, 0, 6);
            lua_pushinteger(L, cellValueTile(entry.value));
            lua_setfield(L, -2, "tile");
            lua_pushinteger(L, (lua_Integer)(entry.value & TILE_TRANSFORM_MASK));
            lua_setfield(L, -2, "flags");
            lua_pushinteger(L, entry.offsetX);
            lua_setfield(L, -2, "offsetX");
            lua_pushinteger(L, entry.offsetY);
            lua_setfield(L, -2, "offsetY");
            lua_pushnumber(L, (lua_Number)entry.alpha / 255.0);
            lua_setfield(L, -2, "alpha");
            lua_pushinteger(L, entry.order);
            lua_setfield(L, -2, "order");
            lua_rawseti(L, -2, (lua_Integer)(i + 1));
        }
        return 1;
    }

    int gridWorldToCell(lua_State* L) {
        Grid* grid = tilemapGridOf(L);
        const CellCoord cell = grid->worldToCell(vectorAt(L, 2));
        lua_pushinteger(L, cell.x);
        lua_pushinteger(L, cell.y);
        return 2;
    }

    Vector3 gridCellToWorld(const Grid* grid, int x, int y) {
        return grid->cellToWorld(x, y);
    }

    int tilesetGetProperty(lua_State* L) {
        TilesetHandle* tileset = luabridge::detail::Userdata::get<TilesetHandle>(L, 1, false);
        if (!tileset) return 0;
        const TilePropertyValue* value = tileset->findProperty((int32_t)luaL_checkinteger(L, 2), luaL_checkstring(L, 3));
        if (!value) {
            lua_pushnil(L);
            return 1;
        }
        switch (value->type) {
            case TilePropertyType::Bool: lua_pushboolean(L, value->b ? 1 : 0); break;
            case TilePropertyType::Int: lua_pushinteger(L, (lua_Integer)value->i); break;
            case TilePropertyType::Float: lua_pushnumber(L, value->f); break;
            case TilePropertyType::String: lua_pushlstring(L, value->s.data(), value->s.size()); break;
            case TilePropertyType::Color:
                if (!luabridge::push(L, value->color)) lua_pushnil(L);
                break;
        }
        return 1;
    }

}
#endif //DISABLE_LUA_BINDINGS

void LuaBinding::registerTilemapClasses(lua_State *L){
#ifndef DISABLE_LUA_BINDINGS
    luabridge::getGlobalNamespace(L)
        // (literals: the Lua API extractor reads the values; the static_asserts keep them D3's bits)
        .beginNamespace("TileFlip")
        .addVariable("X", 16777216u)
        .addVariable("Y", 33554432u)
        .addVariable("TRANSPOSE", 67108864u)
        .endNamespace()
        .beginNamespace("TileGridLayout")
        .addVariable("RECTANGLE", TileGridLayout::Rectangle)
        .addVariable("ISOMETRIC", TileGridLayout::Isometric)
        .addVariable("ISOMETRIC_STAGGERED", TileGridLayout::IsometricStaggered)
        .addVariable("HEXAGON", TileGridLayout::Hexagon)
        .endNamespace();

    luabridge::getGlobalNamespace(L)
        .deriveClass<Grid, EntityHandle>("Grid")
        .addConstructor <void (*) (Scene*, Entity)> ()
        .addProperty("layout", &Grid::getLayout, &Grid::setLayout)
        .addProperty("cellSize", &Grid::getCellSize, &Grid::setCellSize)
        .addProperty("cellGap", &Grid::getCellGap, &Grid::setCellGap)
        .addFunction("worldToCell", &gridWorldToCell)
        .addFunction("cellToWorld", &gridCellToWorld)
        .addFunction("getGridComponent", &Grid::getComponent<GridComponent>)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .beginClass<TilesetHandle>("Tileset")
        .addProperty("tileCount", &TilesetHandle::getTileCount)
        .addProperty("terrainCount", &TilesetHandle::getTerrainCount)
        .addProperty("valid", &TilesetHandle::isValid)
        .addFunction("findTile", &TilesetHandle::findTile)
        .addFunction("getTileName", &TilesetHandle::getTileName)
        .addFunction("findTerrain", &TilesetHandle::findTerrain)
        .addFunction("getTerrainName", &TilesetHandle::getTerrainName)
        .addFunction("getNavArea", &TilesetHandle::getNavArea)
        .addFunction("getProperty", &tilesetGetProperty)
        .endClass();

    luabridge::getGlobalNamespace(L)
        .deriveClass<TilemapLayer, Mesh>("TilemapLayer")
        .addConstructor(sceneconstructors::ofScene<TilemapLayer>(), sceneconstructors::ofEntity<TilemapLayer>())
        .addProperty("tileset", &TilemapLayer::getTileset)
        .addProperty("cellCount", &TilemapLayer::getCellCount)
        .addProperty("chunkCount", &TilemapLayer::getChunkCount)
        .addProperty("usedRect", &TilemapLayer::getUsedRectArea)
        .addFunction("getCell", &layerGetCell)
        .addFunction("setCell", &layerSetCell)
        .addFunction("eraseCell", &layerEraseCell)
        .addFunction("fill", &layerFill)
        .addFunction("clear", &TilemapLayer::clear)
        .addFunction("worldToCell", &layerWorldToCell)
        .addFunction("cellToWorld", &layerCellToWorld)
        .addFunction("getCellAt", &layerGetCellAt)
        .addFunction("setTerrain", &layerSetTerrain)
        .addFunction("fillTerrain", &layerFillTerrain)
        .addFunction("getTerrain", &TilemapLayer::getTerrain)
        .addFunction("refreshAutotile", &layerRefresh)
        .addProperty("valueTable", &layerValueTable)
        .addFunction("setValue", &layerSetValue)
        .addFunction("fillValue", &layerFillValue)
        .addFunction("getValue", &TilemapLayer::getValue)
        .addFunction("getValueName", &TilemapLayer::getValueName)
        .addFunction("findValue", &TilemapLayer::findValue)
        .addFunction("setRuleGroupEnabled", &layerSetRuleGroupEnabled)
        .addFunction("refreshRules", &layerRefreshRules)
        .addFunction("getGeneratedTiles", &layerGetGeneratedTiles)
        .addFunction("getTilemapLayerComponent", &TilemapLayer::getComponent<TilemapLayerComponent>)
        .endClass();
#endif //DISABLE_LUA_BINDINGS
}
