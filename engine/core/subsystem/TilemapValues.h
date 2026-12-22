// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef SUBSYSTEM_TILEMAP_VALUES_H
#define SUBSYSTEM_TILEMAP_VALUES_H

// Values layers in a scene (docs/specs/S106-level-design.md R2, R4, R5, R9, R134, R136): a Tilemap
// Layer with tileRules set and ruleLayer empty, whose terrain plane holds values of its Tile Rules
// asset's table (D1). Here: what kind a layer is, the ONE function that gives a layer's bounds
// (R4), the value table a layer reads (the cooked one, else the asset's), and the value writes every
// API goes through (refusals, clipping, the R9 warning, and the exact rectangles the TilemapSystem
// re-solves by, R88). Main thread (ECS).

#include "Export.h"
#include "ecs/Entity.h"
#include "tilemap/TileRules.h"
#include "tilemap/TileTypes.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine{

    class Scene;
    struct TilemapLayerComponent;
    struct TileRulesRuntime;

    // R4: the cells a Values layer's values are read and written in: a rectangle, or unbounded
    struct TileLayerBounds{
        bool bounded = false;
        CellRect cells;
        bool operator==(const TileLayerBounds& o) const { return bounded == o.bounded && (!bounded || cells == o.cells); }
        bool operator!=(const TileLayerBounds& o) const { return !(*this == o); }
    };

    using TileLayerBoundsProvider = std::function<TileLayerBounds(Scene* scene, Entity layer)>;

    // the value table a Values layer reads: the cooked one (R138) or its asset's; `values` null when
    // there is neither (R136: a missing .tilerules, the kinds unknown)
    struct TileValueTableRef{
        std::shared_ptr<const TileRulesRuntime> rules;   // keeps the asset's table alive
        const std::vector<TileValueDef>* values = nullptr;
        bool known() const { return values != nullptr; }
        JASPERENGINE_API const TileValueDef* find(int value) const;
        JASPERENGINE_API int findByName(std::string_view name) const;     // 0 when none
    };

    // what a value write did (R4): cells written, cells dropped outside the bounds (`clipped_cells`)
    struct TileValueWrite{
        uint64_t written = 0;
        uint64_t clipped = 0;
    };

    namespace tilemapvalues{

        // tileRules set and ruleLayer empty
        JASPERENGINE_API bool isValuesLayer(const TilemapLayerComponent& layer);
        // tileRules set and ruleLayer naming a rule layer
        JASPERENGINE_API bool isRuleLayer(const TilemapLayerComponent& layer);

        // R4: the bounds of a layer's values. Every read and write R4 bounds goes through here:
        // writeValues, readValue, the Tile Rules solver's context, the Values collider and the
        // NavGrid's Values source. A layer under a Level (levels::levelOf) is bounded to the cells
        // of its Grid whose centre lies inside the Level's rectangle (levels::cellRect; on a
        // non-rectangle Grid the rectangle around those cells); without one it is unbounded. Read
        // each time, so it follows a moved or resized Level.
        JASPERENGINE_API TileLayerBounds layerBounds(Scene* scene, Entity layer);
        // tests: answers layerBounds in place of the Level lookup (null: back to it)
        JASPERENGINE_API void setBoundsProvider(TileLayerBoundsProvider provider);

        // the layer's value table (a cooked one first; else its asset through TileRulesPool)
        JASPERENGINE_API TileValueTableRef tableOf(const TilemapLayerComponent& layer);

        // the R124 error of a tile or terrain write on a Values layer
        JASPERENGINE_API std::string valuesLayerError(std::string_view what);
        // R134: why `tileRules` may not be set on this layer now ("" when it may): a layer
        // without Tile Rules whose plane holds terrains cannot become a Values layer
        JASPERENGINE_API std::string tileRulesRefusal(const TilemapLayerComponent& layer);

        // Writes `value` (0 erases; 1-254 a value of the layer's table) to every cell of `rect` that
        // lies inside the layer's bounds; the others are counted in `result.clipped`. False with
        // `error` (and nothing written) on a layer that is not a Values layer, a value the table
        // lacks ("unknown_value: ..."), or a rectangle past MAX_TILE_REGION_CELLS. In a game (the
        // TilemapSystem out of Edit mode) the first write to a layer whose Runtime Rules is off and
        // that Rule layers read logs one warning naming the checkbox (R9).
        JASPERENGINE_API bool writeValues(Scene* scene, Entity entity, const CellRect& rect, int value, TileValueWrite& result, std::string& error);
        // the value a layer's readers see at a cell: 0 when empty or outside its bounds
        JASPERENGINE_API int readValue(Scene* scene, Entity entity, CellCoord cell);
        // a value's number by name; 0 with `error` ("unknown_value: ...") when the table lacks it
        JASPERENGINE_API int valueByName(const TileValueTableRef& table, std::string_view name, std::string& error);

    }

}

#endif // SUBSYSTEM_TILEMAP_VALUES_H
