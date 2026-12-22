// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/RuleLayerContext.h"

#include "Scene.h"
#include "component/TilemapLayerComponent.h"
#include "subsystem/TilemapSystem.h"

namespace jasperengine::editor::tilemap {

namespace {

    // the compiled rule layers last asked for: a hover or a pointer event of a stroke resolves a Rule
    // layer each time, and compiling costs about as much as solving a few hundred cells (R92)
    struct CompiledRuleEntry {
        const TileRulesData* data = nullptr;
        uint64_t generation = 0;
        int ruleLayer = -1;
        std::vector<std::string> groups;
        std::shared_ptr<const tilerules::CompiledRuleLayer> compiled;
    };

    std::shared_ptr<const tilerules::CompiledRuleLayer> compiledRuleLayer(const TileRulesRuntime& rules, int ruleLayer, const std::vector<std::string>& groups) {
        static std::vector<CompiledRuleEntry> cache;
        for (const CompiledRuleEntry& entry : cache) {
            if (entry.data == rules.data.get() && entry.generation == rules.generation && entry.ruleLayer == ruleLayer && entry.groups == groups) return entry.compiled;
        }
        constexpr size_t kCompiledKept = 8;
        if (cache.size() >= kCompiledKept) cache.erase(cache.begin());
        CompiledRuleEntry entry{rules.data.get(), rules.generation, ruleLayer, groups, tilerules::compile(*rules.data, ruleLayer, groups)};
        cache.push_back(entry);
        return entry.compiled;
    }

}

tilerules::SolveContext RuleLayerSolve::context() const {
    tilerules::SolveContext context{*rules->data, ruleLayer, *tileset->data};
    context.seed = layerComponent->seed;
    context.enabledGroups = std::span<const std::string>(layerComponent->enabledGroups);
    context.bounds = bounds.cells;
    context.bounded = bounds.bounded;
    context.layout = spec.layout;
    context.opaque = std::span<const uint8_t>(tileset->opaque);
    context.compiled = compiled.get();
    return context;
}

const TileCells& RuleLayerSolve::valueCells() const {
    return valuesComponent->cells.read();
}

bool resolveRuleLayer(Scene* scene, Entity layer, RuleLayerSolve& out, RuleLayerRefusal& why) {
    out = RuleLayerSolve();
    const auto refuse = [&](const char* kind, std::string message, std::string fix) {
        why = RuleLayerRefusal{kind, std::move(message), std::move(fix)};
        return false;
    };
    const TilemapLayerComponent* component = scene ? scene->findComponent<TilemapLayerComponent>(layer) : nullptr;
    if (!component) return refuse("unknown_layer", "the GameObject has no Tilemap Layer", "name a Rule layer (a Tilemap Layer with Tile Rules and a Rule Layer)");
    const std::string name = scene->getEntityName(layer);
    if (tilemapvalues::isValuesLayer(*component)) {
        const std::vector<Entity> readers = ruleLayersReading(scene, layer);
        return refuse("values_layer", "\"" + name + "\" is a Values layer: its tiles are drawn by the Rule layers that read it",
                      readers.empty() ? std::string("add a Rule layer reading it (create the tilemap from its .tilerules)")
                                      : "name one of its Rule layers, e.g. \"" + scene->getEntityName(readers.front()) + "\"");
    }
    if (!tilemapvalues::isRuleLayer(*component)) return refuse("not_rule_layer", "\"" + name + "\" has no Tile Rules", "name a Rule layer, or set Tile Rules and a Rule Layer on it");
    out.layer = layer;
    out.layerComponent = component;
    const TilemapLayerComponent* values = component->valueSource != NULL_ENTITY ? scene->findComponent<TilemapLayerComponent>(component->valueSource) : nullptr;
    if (!values || !tilemapvalues::isValuesLayer(*values))
        return refuse("unknown_layer", "the Value Source of \"" + name + "\" is not a Values layer", "set its Value Source to the Values layer it reads");
    std::shared_ptr<TilemapSystem> system = scene->findSystem<TilemapSystem>();
    if (system && system->findGrid(component->valueSource) != system->findGrid(layer))
        return refuse("unknown_layer", "the Value Source of \"" + name + "\" is under another Grid, so their cells do not agree (R3)", "put both layers under one Grid");
    out.values = component->valueSource;
    out.valuesComponent = values;
    out.rules = TileRulesPool::get(component->tileRules);
    if (!out.rules || !out.rules->data) {
        const std::string reason = TileRulesPool::lastError(TileRulesPool::pathOf(component->tileRules));
        return refuse("tile_rules_missing", "the Tile Rules \"" + component->tileRules.path + "\" of \"" + name + "\" did not load" + (reason.empty() ? std::string() : " (" + reason + ")"),
                      "fix or restore the file (edit_tile_rules check: true)");
    }
    out.ruleLayer = out.rules->data->findLayer(component->ruleLayer);
    if (out.ruleLayer < 0) {
        std::string names;
        for (const TileRuleLayer& each : out.rules->data->layers) names += (names.empty() ? "" : ", ") + each.name;
        return refuse("unknown_rule_layer", "\"" + component->ruleLayer + "\" is not a rule layer of \"" + component->tileRules.path + "\"",
                      names.empty() ? std::string("add a rule layer to the asset (edit_tile_rules layers)") : "set Rule Layer to one of: " + names);
    }
    out.tileset = component->tileset.path.empty() ? nullptr : TilesetPool::get(component->tileset.path);
    if (!out.tileset || !out.tileset->data)
        return refuse("tileset_missing", "\"" + name + "\" has no loaded tileset to draw its rules with (R25)", "assign its rule layer's tileset to the layer's Tileset");
    out.spec = system ? system->layerSpec(layer, *component) : TileGridSpec();
    if (!tilerules::supportsLayout(out.spec.layout))
        return refuse("layout_mismatch", "Tile Rules need a Rectangle or Isometric Grid, where a square pattern has one meaning (R17)",
                      "use a Rectangle or Isometric Grid for \"" + name + "\"");
    out.bounds = tilemapvalues::layerBounds(scene, out.values);
    out.compiled = compiledRuleLayer(*out.rules, out.ruleLayer, component->enabledGroups);
    return true;
}

std::vector<Entity> ruleLayersReading(Scene* scene, Entity values) {
    std::vector<Entity> out;
    if (!scene || values == NULL_ENTITY) return out;
    auto layers = scene->getComponentArray<TilemapLayerComponent>();
    for (size_t i = 0; i < layers->size(); i++) {
        const TilemapLayerComponent& layer = layers->getComponentFromIndex(i);
        if (tilemapvalues::isRuleLayer(layer) && layer.valueSource == values) out.push_back(layers->getEntity(i));
    }
    return out;
}

std::string ruleDisplayName(const TileRule& rule) {
    if (!rule.name.empty()) return rule.name;
    if (!rule.piece.empty()) return rule.piece;
    return "rule " + std::to_string(rule.id);
}

}  // namespace jasperengine::editor::tilemap
