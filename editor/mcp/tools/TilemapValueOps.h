// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// edit_tilemap's values work and get_tilemap's Values and Rule layers (docs/specs/S106-level-design.md
// R2, R4, R119, R121, R124, R127; agent guide docs/mcp/guide/tilemaps.md "Values and Tile Rules").
// TilemapGridTools.cpp hands these the `values` op, a `tileset` naming a .tilerules on a create, and
// the Values and Rule layer parts of its reads; the writes are tilemap/ValueBrush.h's (the Scene
// tools' own) and the creation tilemap/RuleTilemapCreate.h's (the Create Tilemap dialog's).
//
// As every op of a call, the values op writes a private copy of the layer's store; the call's commit
// applies it in its one undo step, or nothing is written.

#include "ecs/Entity.h"
#include "mcp/McpJson.h"
#include "pixelart/PixelProblem.h"
#include "subsystem/TilemapValues.h"
#include "tilemap/RuleTilemapCreate.h"
#include "tilemap/TileEntries.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TilemapBrush.h"
#include "tilemap/TilesetPool.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine {
    class Scene;
    struct TilemapLayerComponent;
}

namespace jasperengine::editor {
    class Project;
    struct SceneProject;
}

namespace jasperengine::editor::mcp::tilemapvalueops {

    using Problem = pixelart::PixelProblem;

    // the values work of one edit_tilemap call
    class ValueEdit {
    public:
        // ---- R119: a top-level `tileset` naming a .tilerules
        static bool namesTileRules(const Json& args);
        // resolves it (false with the error: tile_rules_missing, or invalid_value on a call that
        // does not create)
        bool resolveCreate(Project* project, const Json& args, bool create, Problem& error);
        bool creating() const { return rules != nullptr; }
        // the Grid's cell size the asset's first rule layer's tileset gives (false: none has one)
        bool cellSize(double& width, double& height) const;
        // the new Values layer's table
        const std::vector<TileValueDef>* createdValues() const;
        // the commit's Grid, Values layer, Rule layers and Values collider (ungrouped commands on the
        // scene's history: the caller's step groups them)
        bool commitCreate(Project* project, SceneProject* sceneProject, const Json& create, const TileGridSpec& spec, Entity& grid, Entity& values,
                          Problem& error);
        // the new Values layer made: the private copy's values outside its Level go back (R4, counted)
        void clipToBounds(Scene* scene, Entity values, TileCells& cells, tilemap::BrushEdit& edit);

        // ---- R119: {"op": "values", grid + legend (+ at, blank), or value + from/to, or value +
        // cells; erase}. `layer` is NULL_ENTITY for the Values layer a create makes (bounded at the
        // commit); `table` the layer's values (null: unknown, numbers only)
        bool runValues(Scene* scene, Entity layer, bool valuesLayer, const std::string& layerName, Entity valueSource,
                       const std::vector<TileValueDef>* table, TileCells& cells, const TileGridSpec& spec, const Json& op, const std::string& where,
                       tilemap::BrushEdit& edit, Problem& error);
        // the refusal of a tile or terrain op on a Values layer, naming the values op
        // a values op ran (and wrote, once the call is applied)
        bool ranValues() const { return ran; }
        static Problem tileOpOnValuesLayer(const std::string& kind, const std::string& layerName, const std::string& where);

        // the result's clipped_cells, values_written, the create's rule_layers and collider, and
        // R127's next hint when a Rule layer reading the values reports no_tile_for_value
        void report(Project* project, SceneProject* sceneProject, Entity valuesLayer, const TileCells& cells, const TileGridSpec& spec,
                    bool preview, Json& result) const;

    private:
        std::string rulesPath;                           // assets-relative
        std::shared_ptr<const TileRulesRuntime> rules;
        tilemap::RuleTilemapResult made;
        bool ran = false;
        uint64_t clipped = 0;
        uint64_t written = 0;
        CellRect touched;
    };

    // ---- get_tilemap (R121)
    // "tiles", "values" or "rules"
    const char* layerKind(const TilemapLayerComponent& layer);
    // a layers entry's kind, and a Rule layer's tile_rules, rule_layer and value_source
    void describeLayer(Project* project, SceneProject* sceneProject, const TilemapLayerComponent& layer, Json& item);
    // a Values layer's region as text with a legend of value names ('.' empty), the shape of the
    // tile grid's (columns, rows, lines, legend, lines_note)
    Json valueGrid(const TileCells& cells, const TileValueTableRef& table, const CellRect& region, int maxCells);

    // a Rule layer's output, solved now from its inputs as the scene draws it (R34)
    struct RuleOutput {
        TileEntries entries;
        TileCells shown;                                 // per cell: the painted tile, else the top generated one
        std::shared_ptr<const TilesetRuntime> tileset;
        CellRect solved;                                 // every cell that can hold entries
    };
    // false with values_layer / unknown_layer / tile_rules_missing / unknown_rule_layer /
    // tileset_missing / layout_mismatch when the layer cannot be solved; `region` empty: the cells
    // the rules can reach (out.solved) and the painted ones
    bool ruleOutput(Scene* scene, Entity layer, CellRect& region, RuleOutput& out, Problem& error);
    // every entry anchored in `region`: {cell, tile, name, flags, order, offset, alpha}, at most `limit`
    Json entriesJson(const TileEntries& entries, const CellRect& region, size_t limit, const TilesetData* tileset);
    // `image` on a Values layer: it draws nothing; the fix names its Rule layers
    Problem valuesImageError(Scene* scene, Entity values);

}
