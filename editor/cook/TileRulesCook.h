// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Tile Rules in a build (docs/specs/S106-level-design.md R84, R91, R138): the cook step solves every
// Rule layer and stores its entries in the cooked layer's bakedTiles, and stores each Values layer's
// value table in its cooked valueTable, so a player draws, collides and names values without the
// .tilerules. A .tilerules ships only for the Values layers with Runtime Rules on (and the Rule
// layers reading them), with its tilesets named by path. Nothing here is per platform: Compile and
// prebuilt builds read the same cooked scenes.

#pragma once

#include "ecs/Entity.h"

#include <set>
#include <string>

namespace jasperengine {
    class Scene;
    struct TilemapLayerComponent;
}

namespace jasperengine::editor {
    struct ModuleScan;
}

namespace jasperengine::editor::cook {

    // The cooked form of a layer of `scene`, written into `copy` (the component the cook writes):
    // a Rule layer's solved entries (bakedTiles, set even when empty), a Values layer's table
    // (valueTable). A layer without Tile Rules is left as it is. False with `warning` when the
    // layer cannot be cooked (its asset, tileset or Value Source missing, a refused layout): the
    // copy is then left as it is and the player draws or names nothing for it (R136).
    bool cookTilemapLayer(Scene* scene, Entity entity, TilemapLayerComponent& copy, std::string& warning);

    // R138: the .tilerules (assets relative) a build ships: those of Values layers with Runtime
    // Rules on, and of the Rule layers reading such a layer
    std::set<std::string> tileRulesShippedAtRuntime(const ModuleScan& scan);

}
