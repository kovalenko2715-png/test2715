// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// A Grid's layers as the Tile Palette lists them and the brushes choose among them
// (docs/specs/S106-level-design.md R95, R97, R99): their rows in draw order, top first, with a kind,
// the Hierarchy's visibility and pick lock; the drag that reorders them; the Alt+click choice of the
// topmost layer with something under the pointer; the selection that takes the tool keys.
//
// A new kind of layer (S106's values, rules and objects) is one more TileLayerKind, found and told
// apart in forEachLayer alone, and named by kindIcon and kindName; the rows, the pick and the key
// gate follow.

#pragma once

#include "ecs/Entity.h"
#include "tilemap/TileTypes.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace jasperengine {
    class Scene;
    class TileCells;
}

namespace jasperengine::editor {
    class Project;
    struct SceneProject;
}

namespace jasperengine::editor::tilemap {

    // Objects: an Object Layer (S106 R48), whose rows the palette lists with the tile layers and whose
    // tab is the Objects tab (R96). Values: a Tilemap Layer with Tile Rules and no Rule Layer (R2), whose
    // tab is the Values tab; Rules: one with both (R11), painted as a tile layer (its overrides, R26)
    enum class TileLayerKind { Tiles, Values, Rules, Objects };

    // every GameObject of the scene the layers list shows, with its kind, in the order the scene
    // stores their components
    void forEachLayer(Scene* scene, const std::function<void(Entity, TileLayerKind)>& visit);
    // false when `entity` is no layer of the list
    bool layerKindOf(Scene* scene, Entity entity, TileLayerKind& kind);
    const char* kindIcon(TileLayerKind kind);
    const char* kindName(TileLayerKind kind);

    struct TileLayerRow {
        Entity entity = NULL_ENTITY;
        TileLayerKind kind = TileLayerKind::Tiles;
        std::string name;
        int32_t order = 0;           // Order in Layer
        bool hidden = false;         // the Hierarchy's Scene visibility
        bool locked = false;         // the Hierarchy's pick lock
    };

    // the layers under `grid` (NULL_ENTITY: those under no Grid), top first
    std::vector<TileLayerRow> gridLayerRows(const SceneProject& sceneProject, Entity grid);

    // the draw order of layers given their Order in Layer, in the order the scene stores them:
    // indices top first. A higher order draws over; of two equal ones the later draws over.
    std::vector<size_t> topFirst(std::span<const int32_t> orders);

    // the Order in Layer of each layer (bottom first) once the one at `from` takes the place of the
    // one at `to`: renumbered in steps of one from the lowest order they had
    std::vector<int32_t> reorderedOrders(std::span<const int32_t> ordersBottomFirst, size_t from, size_t to);
    // the same written as one undo step; false when nothing changed
    bool reorderLayers(Project* project, uint32_t sceneId, const std::vector<TileLayerRow>& rowsTopFirst, Entity moved, Entity target);

    // Shift+click on a row's eye: that layer shown, the Grid's other layers hidden
    void showOnly(SceneProject& sceneProject, const std::vector<TileLayerRow>& rows, Entity shown);

    // ---- Alt+click (R99): what each layer has under the pointer, top first
    struct LayerProbe {
        bool hidden = false;
        bool locked = false;
        bool occupied = false;
    };
    // the first visible, unlocked layer with something under the pointer; -1 when none
    int topmostPickable(std::span<const LayerProbe> layersTopFirst);
    // a tile at the display cell or a terrain at the logical one
    bool cellOccupied(const TileCells& cells, CellCoord logical, CellCoord display);

    // R97: a Grid or a layer selected in the selected scene, so the tool keys work from the Scene view
    bool selectionTakesToolKeys(const Project& project);

}
