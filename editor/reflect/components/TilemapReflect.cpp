// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Grid tilemaps (docs/specs/S50-grid-tilemap.md §6.3): the Grid, Tilemap Layer and Tilemap
// Collider 2D components. Field order is the YAML key order. A layer's cells are one field, its
// "chunks": a map of "<cx>,<cy>" to the chunk's base64 runs (R86), in the save order (cy, cx).
// S106 (docs/specs/S106-level-design.md §6.3, R133-R136): the Tile Rules fields, all optional and
// left out at their defaults (old scenes re-save byte for byte); "bakedTiles" maps "<cx>,<cy>" to a
// chunk of entries in the same way (R135); the value table is a cooked scene's only (R138).

#include "reflect/Components.h"

#include "LoadReport.h"
#include "Log.h"
#include "StreamPreserved.h"
#include "component/GridComponent.h"
#include "component/TilemapCollider2DComponent.h"
#include "component/TilemapLayerComponent.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TilesetPool.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <string>

namespace jasperengine::editor::reflect {

namespace enums {

    namespace {
        constexpr int tileValue(TileGridLayout v) { return static_cast<int>(v); }
        constexpr int tileValue(TileGridPlane v) { return static_cast<int>(v); }
        constexpr int tileValue(StaggerAxis v) { return static_cast<int>(v); }
        constexpr int tileValue(StaggerIndex v) { return static_cast<int>(v); }
        constexpr int tileValue(TilemapRenderMode v) { return static_cast<int>(v); }
        constexpr int tileValue(TilemapGpuResidency v) { return static_cast<int>(v); }
        constexpr int tileValue(TileColliderSource v) { return static_cast<int>(v); }
        constexpr int tileValue(TileColliderGeometry v) { return static_cast<int>(v); }

        constexpr EnumItem kTileGridLayoutItems[] = {
            {tileValue(TileGridLayout::Rectangle), "rectangle", "Rectangle", "TileGridLayout::Rectangle"},
            {tileValue(TileGridLayout::Isometric), "isometric", "Isometric", "TileGridLayout::Isometric"},
            {tileValue(TileGridLayout::IsometricStaggered), "isometric_staggered", "Isometric Staggered", "TileGridLayout::IsometricStaggered"},
            {tileValue(TileGridLayout::Hexagon), "hexagon", "Hexagon", "TileGridLayout::Hexagon"},
        };
        constexpr EnumItem kTileGridPlaneItems[] = {
            {tileValue(TileGridPlane::XY), "xy", "XY", "TileGridPlane::XY"},
            {tileValue(TileGridPlane::XZ), "xz", "XZ", "TileGridPlane::XZ"},
        };
        constexpr EnumItem kStaggerAxisItems[] = {
            {tileValue(StaggerAxis::X), "x", "X", "StaggerAxis::X"},
            {tileValue(StaggerAxis::Y), "y", "Y", "StaggerAxis::Y"},
        };
        constexpr EnumItem kStaggerIndexItems[] = {
            {tileValue(StaggerIndex::Odd), "odd", "Odd", "StaggerIndex::Odd"},
            {tileValue(StaggerIndex::Even), "even", "Even", "StaggerIndex::Even"},
        };
        constexpr EnumItem kTilemapRenderModeItems[] = {
            {tileValue(TilemapRenderMode::Chunk), "chunk", "Chunk", "TilemapRenderMode::Chunk"},
            {tileValue(TilemapRenderMode::Individual), "individual", "Individual", "TilemapRenderMode::Individual"},
        };
        constexpr EnumItem kTilemapGpuResidencyItems[] = {
            {tileValue(TilemapGpuResidency::Visible), "visible", "Visible", "TilemapGpuResidency::Visible"},
            {tileValue(TilemapGpuResidency::Always), "always", "Always", "TilemapGpuResidency::Always"},
        };
        constexpr EnumItem kTileColliderSourceItems[] = {
            {tileValue(TileColliderSource::Tiles), "tiles", "Tiles", "TileColliderSource::Tiles"},
            {tileValue(TileColliderSource::Terrain), "terrain", "Terrain", "TileColliderSource::Terrain"},
            {tileValue(TileColliderSource::Values), "values", "Values", "TileColliderSource::Values"},
        };
        constexpr EnumItem kTileColliderGeometryItems[] = {
            {tileValue(TileColliderGeometry::Outlines), "outlines", "Outlines", "TileColliderGeometry::Outlines"},
            {tileValue(TileColliderGeometry::Polygons), "polygons", "Polygons", "TileColliderGeometry::Polygons"},
        };
    }

    const EnumDesc kTileGridLayout{"TileGridLayout", kTileGridLayoutItems, tileValue(TileGridLayout::Rectangle)};
    const EnumDesc kTileGridPlane{"TileGridPlane", kTileGridPlaneItems, tileValue(TileGridPlane::XY)};
    const EnumDesc kStaggerAxis{"StaggerAxis", kStaggerAxisItems, tileValue(StaggerAxis::Y)};
    const EnumDesc kStaggerIndex{"StaggerIndex", kStaggerIndexItems, tileValue(StaggerIndex::Odd)};
    const EnumDesc kTilemapRenderMode{"TilemapRenderMode", kTilemapRenderModeItems, tileValue(TilemapRenderMode::Chunk)};
    const EnumDesc kTilemapGpuResidency{"TilemapGpuResidency", kTilemapGpuResidencyItems, tileValue(TilemapGpuResidency::Visible)};
    const EnumDesc kTileColliderSource{"TileColliderSource", kTileColliderSourceItems, tileValue(TileColliderSource::Tiles)};
    const EnumDesc kTileColliderGeometry{"TileColliderGeometry", kTileColliderGeometryItems, tileValue(TileColliderGeometry::Outlines)};

}

namespace {

    constexpr uint64_t kTile = UpdateFlags_TileLayer;
    constexpr uint32_t kRuntimeCount = Transient | ReadOnly | NoMcpWrite | NoDefault;

    YAML::Node cellsToYaml(const FieldDesc&, const void* value, const EncodeContext&) {
        const TileCells& cells = static_cast<const TileCellsRef*>(value)->read();
        YAML::Node node(YAML::NodeType::Map);
        for (const ChunkCoord& coord : cells.sortedChunks()) {
            char key[32];
            std::snprintf(key, sizeof(key), "%d,%d", coord.x, coord.y);
            node[key] = cells.encodeChunk(coord);
        }
        return node;
    }

    // "<cx>,<cy>": two decimal int32s and nothing else (from_chars: no overflow, no locale)
    bool chunkKeyOf(const std::string& key, ChunkCoord& coord) {
        const char* begin = key.data();
        const char* end = begin + key.size();
        const char* comma = std::find(begin, end, ',');
        if (comma == end) return false;
        const std::from_chars_result x = std::from_chars(begin, comma, coord.x);
        if (x.ec != std::errc() || x.ptr != comma) return false;
        const std::from_chars_result y = std::from_chars(comma + 1, end, coord.y);
        return y.ec == std::errc() && y.ptr == end;
    }

    // a chunk whose cells lie outside the int32 cell range would wrap onto other cells
    bool chunkInRange(ChunkCoord coord, int chunkSize) {
        int shift = 0;
        while ((1 << shift) < chunkSize) shift++;
        const int32_t low = INT32_MIN >> shift, high = INT32_MAX >> shift;
        return coord.x >= low && coord.x <= high && coord.y >= low && coord.y <= high;
    }

    // a value that does not read: refused whole (S03 keeps its text in the file and says so in
    // the load report), the layer keeps the cells it had
    bool cellsRefused(const YAML::Node& node, const std::string& why, std::string& reason) {
        reason = why;
        StreamLoad::unreadableValue(node, reason);
        return false;
    }

    bool cellsFromYaml(const FieldDesc&, const YAML::Node& node, void* value, const DecodeContext&, std::string& reason) {
        TileCellsRef decoded;
        if (!node.IsMap()) return cellsRefused(node, "chunks is not a map of \"<cx>,<cy>\" to chunk strings", reason);
        bool reservedBits = false;
        for (auto it = node.begin(); it != node.end(); ++it) {
            if (!it->first.IsScalar()) return cellsRefused(node, "a chunk key is not \"<cx>,<cy>\"", reason);
            const std::string key = it->first.Scalar();
            ChunkCoord coord;
            if (!chunkKeyOf(key, coord)) return cellsRefused(node, "chunk key \"" + key + "\" is not \"<cx>,<cy>\" (two 32-bit integers)", reason);
            if (!it->second.IsScalar()) return cellsRefused(node, "chunk \"" + key + "\" is not a base64 string", reason);
            std::string error;
            if (!decoded.edit().decodeChunk(coord, it->second.Scalar(), error)) return cellsRefused(node, "chunk \"" + key + "\": " + error, reason);
            if (!chunkInRange(coord, decoded.read().getChunkSize()))
                return cellsRefused(node, "chunk \"" + key + "\" lies outside the 32-bit cell range", reason);
            if (const TileChunk* chunk = decoded.read().chunk(coord)) {
                for (uint32_t cell : chunk->cells)
                    reservedBits = reservedBits || (cell & TILE_RESERVED_MASK) != 0;
            }
        }
        if (reservedBits)
            Log::warn("A Tilemap Layer has cells with reserved bits set: they are kept as they are");
        *static_cast<TileCellsRef*>(value) = std::move(decoded);
        return true;
    }

    void recordTilemapIssue(const DecodeContext& ctx, const char* field, const std::string& value, std::string message) {
        LoadIssue issue;
        issue.kind = LoadIssueKind::Fallback;
        issue.fate = LoadIssueFate::Info;
        issue.entity = ctx.entity;
        if (ctx.registry && ctx.entity != NULL_ENTITY) issue.entityPath = StreamLoad::entityPath(ctx.registry, ctx.entity);
        issue.component = ctx.component ? ctx.component : "tilemaplayer";
        issue.field = field;
        issue.value = value;
        issue.message = std::move(message);
        recordLoadIssue(std::move(issue));
    }

    // R89: a layer whose tileset does not load keeps its cells (saved as they are) and draws
    // nothing; the load report says which tileset and how many cells wait for it. S106 R136 the
    // same for its Tile Rules: the values stay, no generated tiles, no Values collider or areas
    void tilemapLayerPostDecode(void* comp, const DecodeContext& ctx) {
        const TilemapLayerComponent& layer = *static_cast<const TilemapLayerComponent*>(comp);
        if (!ScopedLoadReport::current()) return;
        if (!layer.tileset.empty() && !TilesetPool::get(layer.tileset.path)) {
            const std::string why = TilesetPool::lastError(layer.tileset.path);
            recordTilemapIssue(ctx, "tileset", layer.tileset.path,
                               "tileset_missing: the tileset did not load" + (why.empty() ? std::string() : " (" + why + ")") + ": the layer keeps its " +
                                   std::to_string(layer.cells.read().cellCount()) + " cells and draws nothing until it does");
        }
        if (!layer.tileRules.empty() && !layer.valueTable.isSet() && !TileRulesPool::get(layer.tileRules)) {
            const std::string why = TileRulesPool::lastError(TileRulesPool::pathOf(layer.tileRules));
            size_t values = 0;
            layer.cells.read().forEachUsed([&](CellCoord, uint32_t, uint8_t value) { values += value != 0 ? 1u : 0u; });
            recordTilemapIssue(ctx, "tileRules", layer.tileRules.path,
                               "tile_rules_missing: the Tile Rules did not load" + (why.empty() ? std::string() : " (" + why + ")") +
                                   (layer.ruleLayer.empty() ? ": the Values layer keeps its " + std::to_string(values) +
                                                                  " values and builds no Values collider or NavGrid areas until it does"
                                                            : ": the Rule layer draws no generated tiles until it does"));
        }
    }

    // ---- S106 bakedTiles (R135): "<cx>,<cy>" -> the chunk's entries, base64, in the save order

    YAML::Node entriesToYaml(const FieldDesc&, const void* value, const EncodeContext&) {
        const TileEntries& entries = static_cast<const TileEntriesRef*>(value)->read();
        YAML::Node node(YAML::NodeType::Map);
        for (const ChunkCoord& coord : entries.sortedChunks()) {
            char key[32];
            std::snprintf(key, sizeof(key), "%d,%d", coord.x, coord.y);
            node[key] = entries.encodeChunk(coord);
        }
        return node;
    }

    bool entriesFromYaml(const FieldDesc&, const YAML::Node& node, void* value, const DecodeContext&, std::string& reason) {
        TileEntriesRef decoded;
        if (!node.IsMap()) return cellsRefused(node, "bakedTiles is not a map of \"<cx>,<cy>\" to chunk strings", reason);
        for (auto it = node.begin(); it != node.end(); ++it) {
            if (!it->first.IsScalar()) return cellsRefused(node, "a bakedTiles key is not \"<cx>,<cy>\"", reason);
            const std::string key = it->first.Scalar();
            ChunkCoord coord;
            if (!chunkKeyOf(key, coord)) return cellsRefused(node, "bakedTiles key \"" + key + "\" is not \"<cx>,<cy>\" (two 32-bit integers)", reason);
            if (!it->second.IsScalar()) return cellsRefused(node, "bakedTiles chunk \"" + key + "\" is not a base64 string", reason);
            std::string error;
            if (!decoded.edit().decodeChunk(coord, it->second.Scalar(), error)) return cellsRefused(node, "bakedTiles chunk \"" + key + "\": " + error, reason);
            if (!chunkInRange(coord, decoded.read().getChunkSize()))
                return cellsRefused(node, "bakedTiles chunk \"" + key + "\" lies outside the 32-bit cell range", reason);
        }
        *static_cast<TileEntriesRef*>(value) = std::move(decoded);
        return true;
    }

    bool entriesEqual(const void* a, const void* b, float) {
        return *static_cast<const TileEntriesRef*>(a) == *static_cast<const TileEntriesRef*>(b);
    }

    bool entriesSkip(const FieldDesc&, const void* value) {
        return static_cast<const TileEntriesRef*>(value)->read().empty();
    }

    constexpr TypeOps kEntriesOps{"TileEntries", Kind::Custom, PropertyType::Custom, sizeof(TileEntriesRef),
        &detail::construct<TileEntriesRef>, &detail::destroy<TileEntriesRef>, &detail::copy<TileEntriesRef>, &entriesEqual,
        &entriesToYaml, &entriesFromYaml, nullptr, nullptr, &entriesSkip, false, &detail::customSchema};

    // ---- S106 valueTable (R138): a cooked scene's; a document has none (the editor never fills it)

    YAML::Node valueTableToYaml(const FieldDesc&, const void* value, const EncodeContext&) {
        const TileValueTable& table = *static_cast<const TileValueTable*>(value);
        YAML::Node node(YAML::NodeType::Sequence);
        for (const TileValueDef& def : table.values) {
            YAML::Node entry(YAML::NodeType::Map);
            entry["value"] = def.value;
            entry["name"] = def.name;
            entry["color"] = def.color;
            if (!def.group.empty()) entry["group"] = def.group;
            entry["collision"] = tilerules::collisionName(def.collision);
            if (def.collision == TileValueCollision::OneWay) entry["direction"] = static_cast<int>(def.oneWay);
            if (def.navArea >= 0) entry["navArea"] = def.navArea;
            node.push_back(entry);
        }
        return node;
    }

    bool valueTableFromYaml(const FieldDesc&, const YAML::Node& node, void* value, const DecodeContext&, std::string& reason) {
        if (!node.IsSequence()) return cellsRefused(node, "valueTable is not a list of values", reason);
        TileValueTable table;
        table.cooked = true;
        try {
            for (const auto& entry : node) {
                TileValueDef def;
                def.value = entry["value"].as<int>();
                def.name = entry["name"].as<std::string>();
                if (entry["color"]) def.color = entry["color"].as<std::string>();
                if (entry["group"]) def.group = entry["group"].as<std::string>();
                const std::string collision = entry["collision"] ? entry["collision"].as<std::string>() : std::string("none");
                for (TileValueCollision kind : {TileValueCollision::None, TileValueCollision::Solid, TileValueCollision::OneWay, TileValueCollision::Sensor})
                    if (collision == tilerules::collisionName(kind)) def.collision = kind;
                if (entry["direction"]) def.oneWay = static_cast<TileOneWayDirection>(std::clamp(entry["direction"].as<int>(), 0, 3));
                if (entry["navArea"]) def.navArea = entry["navArea"].as<int>();
                table.values.push_back(std::move(def));
            }
        } catch (const YAML::Exception& e) {
            return cellsRefused(node, std::string("valueTable: ") + e.what(), reason);
        }
        *static_cast<TileValueTable*>(value) = std::move(table);
        return true;
    }

    bool valueTableEqual(const void* a, const void* b, float) {
        return *static_cast<const TileValueTable*>(a) == *static_cast<const TileValueTable*>(b);
    }

    bool valueTableSkip(const FieldDesc&, const void* value) {
        return !static_cast<const TileValueTable*>(value)->isSet();
    }

    constexpr TypeOps kValueTableOps{"TileValueTable", Kind::Custom, PropertyType::Custom, sizeof(TileValueTable),
        &detail::construct<TileValueTable>, &detail::destroy<TileValueTable>, &detail::copy<TileValueTable>, &valueTableEqual,
        &valueTableToYaml, &valueTableFromYaml, nullptr, nullptr, &valueTableSkip, false, &detail::customSchema};

    bool cellsEqual(const void* a, const void* b, float) {
        return *static_cast<const TileCellsRef*>(a) == *static_cast<const TileCellsRef*>(b);
    }

    bool cellsSkip(const FieldDesc&, const void* value) {
        return static_cast<const TileCellsRef*>(value)->read().empty();
    }

    constexpr TypeOps kCellsOps{"TileCells", Kind::Custom, PropertyType::Custom, sizeof(TileCellsRef),
        &detail::construct<TileCellsRef>, &detail::destroy<TileCellsRef>, &detail::copy<TileCellsRef>, &cellsEqual,
        &cellsToYaml, &cellsFromYaml, nullptr, nullptr, &cellsSkip, false, &detail::customSchema};

    constexpr FieldDesc kGridFields[] = {
        JE_FIELD(GridComponent, layout, .enumDesc = &enums::kTileGridLayout, .updateFlags = kTile),
        JE_FIELD(GridComponent, cellSize, .updateFlags = kTile, .label = "Cell Size"),
        JE_FIELD(GridComponent, cellGap, .updateFlags = kTile, .label = "Cell Gap"),
        JE_FIELD(GridComponent, plane, .enumDesc = &enums::kTileGridPlane, .updateFlags = kTile),
        JE_FIELD(GridComponent, staggerAxis, .enumDesc = &enums::kStaggerAxis, .updateFlags = kTile, .label = "Stagger Axis"),
        JE_FIELD(GridComponent, staggerIndex, .enumDesc = &enums::kStaggerIndex, .updateFlags = kTile, .label = "Stagger Index"),
        JE_FIELD(GridComponent, hexSideLength, .flags = OmitIfDefault, .updateFlags = kTile, .min = 0.0f, .label = "Hex Side Length"),
        JE_FIELD(GridComponent, importSource, .flags = OmitIfDefault, .asset = AssetKind::Any, .label = "Import Source"),
        JE_FIELD(GridComponent, linked, .flags = OmitIfDefault),
    };

    constexpr FieldDesc kTilemapLayerFields[] = {
        JE_FIELD(TilemapLayerComponent, version, .flags = ReadOnly | NoMcpWrite),
        JE_FIELD(TilemapLayerComponent, enabled, .updateFlags = kTile),
        JE_FIELD(TilemapLayerComponent, tileset, .updateFlags = kTile, .asset = AssetKind::Tileset),
        JE_FIELD(TilemapLayerComponent, tileRules, .flags = OmitIfDefault, .updateFlags = kTile, .asset = AssetKind::TileRules, .label = "Tile Rules",
                 .tooltip = "A Tile Rules asset. Without a Rule Layer this layer is a Values layer: its cells hold values and it draws nothing. With one it draws that rule layer's tiles."),
        JE_FIELD(TilemapLayerComponent, ruleLayer, .flags = OmitIfDefault, .updateFlags = kTile, .label = "Rule Layer",
                 .tooltip = "The rule layer of the Tile Rules this layer draws. Empty: a Values layer."),
        JE_FIELD(TilemapLayerComponent, valueSource, .ops = &ops::Entity, .flags = OmitIfDefault, .updateFlags = kTile, .label = "Value Source",
                 .tooltip = "The Values layer whose values the rules read. It must be under the same Grid."),
        JE_FIELD(TilemapLayerComponent, enabledGroups, .flags = OmitIfDefault | ListWhole, .updateFlags = kTile, .label = "Enabled Groups",
                 .tooltip = "The optional rule groups this layer applies."),
        JE_FIELD(TilemapLayerComponent, runtimeRules, .flags = OmitIfDefault, .updateFlags = kTile, .label = "Runtime Rules",
                 .tooltip = "Values layers: value changes in Play re-tile the Rule layers reading this layer, and its Tile Rules ship with the game. Off: the game draws the tiles solved when it was built."),
        JE_FIELD(TilemapLayerComponent, tint, .updateFlags = kTile),
        JE_FIELD(TilemapLayerComponent, mode, .enumDesc = &enums::kTilemapRenderMode, .updateFlags = kTile),
        JE_FIELD(TilemapLayerComponent, chunkSize, .updateFlags = kTile, .min = 8.0f, .max = 64.0f, .label = "Chunk Size"),
        JE_FIELD(TilemapLayerComponent, tileAnchor, .flags = OmitIfDefault, .updateFlags = kTile, .label = "Tile Anchor"),
        JE_FIELD(TilemapLayerComponent, animationSpeed, .flags = OmitIfDefault, .min = 0.0f, .label = "Animation Speed"),
        JE_FIELD(TilemapLayerComponent, dualGrid, .updateFlags = kTile, .label = "Dual Grid"),
        JE_FIELD(TilemapLayerComponent, seed, .updateFlags = kTile),
        JE_FIELD(TilemapLayerComponent, gpuResidency, .enumDesc = &enums::kTilemapGpuResidency, .flags = OmitIfDefault, .label = "GPU Residency"),
        JE_FIELD_NAMED(TilemapLayerComponent, cells, "chunks", .ops = &kCellsOps),
        JE_FIELD(TilemapLayerComponent, bakedTiles, .ops = &kEntriesOps, .flags = Hidden | NoMcpWrite, .updateFlags = kTile, .label = "Baked Tiles"),
        JE_FIELD(TilemapLayerComponent, valueTable, .ops = &kValueTableOps, .flags = Hidden | NoMcpWrite, .updateFlags = kTile, .label = "Value Table"),
        JE_FIELD(TilemapLayerComponent, cellCount, .flags = kRuntimeCount, .label = "Cells"),
        JE_FIELD(TilemapLayerComponent, chunkCount, .flags = kRuntimeCount, .label = "Chunks"),
        JE_FIELD(TilemapLayerComponent, generatedTiles, .flags = kRuntimeCount, .label = "Generated Tiles"),
        JE_FIELD(TilemapLayerComponent, ruleSolves, .flags = kRuntimeCount, .label = "Rule Solves"),
    };

    constexpr FieldDesc kTilemapColliderFields[] = {
        JE_FIELD(TilemapCollider2DComponent, enabled, .updateFlags = kTile),
        JE_FIELD(TilemapCollider2DComponent, source, .enumDesc = &enums::kTileColliderSource, .updateFlags = kTile),
        JE_FIELD(TilemapCollider2DComponent, solidTerrains, .flags = OmitIfDefault | ListWhole, .updateFlags = kTile, .label = "Solid Terrains"),
        JE_FIELD(TilemapCollider2DComponent, geometry, .enumDesc = &enums::kTileColliderGeometry, .updateFlags = kTile,
                 .tooltip = "Outlines: one-sided chains, smooth to slide along; a fast body, or one meeting a sharp corner, can get inside "
                            "them and through. Polygons: solid convex pieces, for fast bodies and point queries inside walls."),
        JE_FIELD(TilemapCollider2DComponent, merge, .updateFlags = kTile),
        JE_FIELD(TilemapCollider2DComponent, offset, .flags = OmitIfDefault, .updateFlags = kTile),
        JE_FIELD(TilemapCollider2DComponent, friction, .updateFlags = kTile, .min = 0.0f),
        JE_FIELD(TilemapCollider2DComponent, restitution, .updateFlags = kTile, .min = 0.0f),
        // a .physicsmaterial path as Collider2D's and Rigidbody2D's: a string with .asset needs a "<name>Guid" sibling
        JE_FIELD(TilemapCollider2DComponent, material, .flags = OmitIfDefault, .updateFlags = kTile),
        // Box2D's 16-bit filter (the generated colliders clamp a wider value too)
        JE_FIELD(TilemapCollider2DComponent, categoryBits, .flags = OmitIfDefault, .updateFlags = kTile, .min = 0.0f, .max = 65535.0f),
        JE_FIELD(TilemapCollider2DComponent, maskBits, .flags = OmitIfDefault, .updateFlags = kTile, .min = 0.0f, .max = 65535.0f),
        JE_FIELD(TilemapCollider2DComponent, groupIndex, .flags = OmitIfDefault, .updateFlags = kTile, .min = -32768.0f, .max = 32767.0f),
        JE_FIELD(TilemapCollider2DComponent, contactEvents, .flags = OmitIfDefault, .updateFlags = kTile),
        JE_FIELD(TilemapCollider2DComponent, sensorEvents, .flags = OmitIfDefault, .updateFlags = kTile),
        JE_FIELD(TilemapCollider2DComponent, enableHitEvents, .flags = OmitIfDefault, .updateFlags = kTile),
        JE_FIELD(TilemapCollider2DComponent, generatedChains, .flags = kRuntimeCount, .label = "Chains"),
        JE_FIELD(TilemapCollider2DComponent, generatedPolygons, .flags = kRuntimeCount, .label = "Polygons"),
    };

}

const ComponentDesc kGridDesc{
    .type = ComponentType::GridComponent, .cppName = "GridComponent", .key = "grid",
    .displayName = "Grid", .icon = ICON_FA_TABLE_CELLS,
    .body = JE_STRUCT_DESC(GridComponent, "GridComponent", kGridFields),
    .hasEnabled = false, .structural = false, JE_COMPONENT_ACCESS(GridComponent),
};

const ComponentDesc kTilemapLayerDesc{
    .type = ComponentType::TilemapLayerComponent, .cppName = "TilemapLayerComponent", .key = "tilemaplayer",
    .displayName = "Tilemap Layer", .icon = ICON_FA_BORDER_ALL,
    .body = JE_STRUCT_DESC(TilemapLayerComponent, "TilemapLayerComponent", kTilemapLayerFields),
    .hasEnabled = true, .structural = false, JE_COMPONENT_ACCESS(TilemapLayerComponent),
    .postDecode = &tilemapLayerPostDecode,
};

const ComponentDesc kTilemapCollider2DDesc{
    .type = ComponentType::TilemapCollider2DComponent, .cppName = "TilemapCollider2DComponent", .key = "tilemapcollider2d",
    .displayName = "Tilemap Collider 2D", .icon = ICON_FA_BORDER_ALL,
    .body = JE_STRUCT_DESC(TilemapCollider2DComponent, "TilemapCollider2DComponent", kTilemapColliderFields),
    .hasEnabled = true, .structural = false, JE_COMPONENT_ACCESS(TilemapCollider2DComponent),
};

}
