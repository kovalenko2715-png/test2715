// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// A Rule layer's solve inputs as the editor reads them outside the TilemapSystem (docs/specs/
// S106-level-design.md R3, R4, R11, R17, R25, R27, R28, R104, R121): its Values layer, its Tile
// Rules and rule layer, its own tileset, its Grid's layout, the Values layer's bounds and its seed and
// enabled groups, checked as the TilemapSystem checks them, with the refusal's typed kind. MCP's
// explain, layer check and Rule-layer reads, and the Scene view's status pill, solve through it, so
// they see what the scene draws (tilerules::solve is deterministic, R34).

#pragma once

#include "ecs/Entity.h"
#include "subsystem/TilemapValues.h"
#include "tilemap/TileGridLayout.h"
#include "tilemap/TileRuleSolver.h"
#include "tilemap/TileRules.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TilesetPool.h"

#include <memory>
#include <string>
#include <vector>

namespace jasperengine {
    class Scene;
    struct TilemapLayerComponent;
}

namespace jasperengine::editor::tilemap {

    struct RuleLayerSolve {
        Entity layer = NULL_ENTITY;
        Entity values = NULL_ENTITY;                     // its Value Source
        const TilemapLayerComponent* layerComponent = nullptr;
        const TilemapLayerComponent* valuesComponent = nullptr;
        std::shared_ptr<const TileRulesRuntime> rules;
        int ruleLayer = -1;                              // index into rules->data->layers
        std::shared_ptr<const TilesetRuntime> tileset;   // the Rule layer's own (R25)
        TileGridSpec spec;
        TileLayerBounds bounds;                          // the Values layer's (R4)
        std::shared_ptr<const tilerules::CompiledRuleLayer> compiled;

        // the context tilerules::solve, explain and coverage take; valid while this lives
        tilerules::SolveContext context() const;
        const TileRulesData& data() const { return *rules->data; }
        const TileCells& valueCells() const;
    };

    // why a layer cannot be solved as a Rule layer: `kind` (not_rule_layer, values_layer,
    // unknown_layer, tile_rules_missing, unknown_rule_layer, tileset_missing, layout_mismatch), what is
    // wrong and its fix
    struct RuleLayerRefusal {
        std::string kind;
        std::string message;
        std::string fix;
    };
    // `layer` resolved as a Rule layer, checked as the TilemapSystem checks it; false with why
    bool resolveRuleLayer(Scene* scene, Entity layer, RuleLayerSolve& out, RuleLayerRefusal& why);

    // the Rule layers of the scene that read `values` (their valueSource), in the scene's order
    std::vector<Entity> ruleLayersReading(Scene* scene, Entity values);

    // how a rule is named to a person: its name, else its template piece, else "rule <id>"
    std::string ruleDisplayName(const TileRule& rule);

}
