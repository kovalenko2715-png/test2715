// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Level checks (docs/specs/S106-level-design.md R123, R124, R128, R129, §6.7, AC23; tilemap/LevelCheck.h):
// each rule's finding on a scene built to trip it, and PASS once fixed: references (required unset, a
// destroyed GameObject, another scene, into and from a prefab instance), fields (enum, range), bounds
// (an object, a value and a tile outside a Level without a Level World; an object in a solid cell),
// coverage (no tile for a value, a painted override, a missing tile), collision, seams (side
// neighbours, corner-touching ones ignored), limits per Level; the typed errors; an empty scene; stable
// ids and order. §6.7's model on hand-made grids: exact jump height and distance, one-wide gaps on a
// platformer and a top-down grid, ceilings, one-way platforms, a start in the air, a target in the air;
// and reachable on a scene with a Player. Each test runs a headless project of its own.

#include <gtest/gtest.h>

#include "support/EditorTestSupport.h"

#include "Engine.h"
#include "Project.h"
#include "Stream.h"
#include "TempDir.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/CreatePrefabCmd.h"
#include "command/type/DeleteEntityCmd.h"
#include "command/type/MultiPropertyCmd.h"
#include "component/GridComponent.h"
#include "component/MeshComponent.h"
#include "component/SpriteComponent.h"
#include "component/ParticleSystemComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "component/ObjectLayerComponent.h"
#include "component/ScriptComponent.h"
#include "component/TilemapCollider2DComponent.h"
#include "component/TilemapLayerComponent.h"
#include "component/Transform.h"
#include "tilemap/LevelCheck.h"
#include "tilemap/ObjectPlacement.h"
#include "tilemap/TileRules.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/Tileset.h"
#include "tilemap/TilesetPool.h"
#include "window/SceneCheckWindow.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace LevelCheckTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;
namespace lc = jasperengine::editor::levelcheck;
namespace op = jasperengine::editor::objectplacement;

namespace {

    const char* const kRules = "level-check-test.tilerules";
    const char* const kWaterRules = "level-check-test-water.tilerules";
    const char* const kTileset = "level-check-test.tileset";
    constexpr float kCell = 16.0f;

    const char* kGuard =
        "return { properties = {\n"
        "  { name = 'door', type = 'entity', required = true },\n"
        "  { name = 'speed', type = 'float', default = 1, min = 0, max = 10 },\n"
        "  { name = 'kind', type = 'enum', options = {'Key', 'Coin'}, default = 'Key' },\n"
        "  { name = 'waypoints', type = 'list', of = 'entity' },\n"
        "} }\n";

    // values 1 Solid (solid), 2 Water (sensor), 3 Platform (one way); rule layer "Walls": Solid
    // draws tile 0, Platform draws tile 9 (the tileset has 0 to 3: a missing tile); Water has no rule
    std::shared_ptr<TileRulesData> checkRules(bool platformTileMissing) {
        auto data = std::make_shared<TileRulesData>();
        data->name = "LevelCheck";
        data->addValue("Solid")->collision = TileValueCollision::Solid;
        data->addValue("Water")->collision = TileValueCollision::Sensor;
        data->addValue("Platform")->collision = TileValueCollision::OneWay;
        TileRuleLayer layer;
        layer.name = "Walls";
        TileRuleGroup group;
        group.name = "Main";
        layer.groups.push_back(group);
        data->layers.push_back(layer);
        TileRule* solid = data->addRule(0, 0, 0x1234u);
        solid->pattern.cells[0] = TilePatternCell{TilePatternKind::Value, 1, ""};
        solid->tiles.push_back(TileRuleTile{TileRef{0, ""}, 1.0f});
        TileRule* platform = data->addRule(0, 0, 0x5678u);
        platform->pattern.cells[0] = TilePatternCell{TilePatternKind::Value, 3, ""};
        platform->tiles.push_back(TileRuleTile{TileRef{platformTileMissing ? 9 : 1, ""}, 1.0f});
        return data;
    }

    // a table with only a sensor value: nothing to collide with
    std::shared_ptr<TileRulesData> waterRules() {
        auto data = std::make_shared<TileRulesData>();
        data->name = "Water";
        data->addValue("Water")->collision = TileValueCollision::Sensor;
        return data;
    }

    std::shared_ptr<TilesetData> checkTileset() {
        auto data = std::make_shared<TilesetData>();
        data->tileWidth = 16;
        data->tileHeight = 16;
        TilesetSource source;
        source.id = 0;
        data->sources.push_back(source);
        for (int i = 0; i < 4; i++) data->addTile(0, i, 0);
        return data;
    }

    ScriptEntry luaEntry(const std::string& file) {
        ScriptEntry entry;
        entry.type = ScriptType::LUA;
        entry.enabled = true;
        entry.path = file;
        entry.className = fs::path(file).stem().string();
        return entry;
    }

    Vector3 cellCenter(int x, int y) {
        return Vector3(x * kCell + kCell / 2, y * kCell + kCell / 2, 0.0f);
    }

    class LevelCheck : public ::testing::Test {
    protected:
        jasperengine::test::TempDir dir;
        fs::path root;
        std::unique_ptr<Project> project;
        uint32_t sceneId = NULL_PROJECT_SCENE;

        void SetUp() override {
            jasperengine::editor::test::ensureEngine();
            Engine::pauseGameEvents(true);
            Engine::setAsyncLoading(false);
            root = dir.path() / "project";
            fs::create_directories(root / ".jasperengine");
            fs::create_directories(root / "lua");
            fs::create_directories(root / "prefabs");
            std::ofstream(root / "project.yaml") << "name: levelcheck\nluaDir: lua\n";
            std::ofstream(root / "lua" / "guard.lua", std::ios::binary) << kGuard;
            // the files the layers name are there (their data comes from the pools): the Scene
            // Check's missing_asset rule finds a reference to a file the project lacks
            for (const char* file : {kRules, kWaterRules, kTileset}) std::ofstream(root / file, std::ios::binary) << "{}\n";
            project = std::make_unique<Project>();
            project->setSkipProjectLock(true);
            ASSERT_TRUE(project->loadProject(root, false));
            std::string error;
            sceneId = project->createSceneNow("Level", SceneType::SCENE_2D, {}, false, UnsavedChoice::Discard, &error);
            ASSERT_NE(project->getScene(sceneId), nullptr) << error;
            TileRulesPool::set(kRules, checkRules(true));
            TileRulesPool::set(kWaterRules, waterRules());
            TilesetPool::set(kTileset, checkTileset());
        }

        void TearDown() override {
            TileRulesPool::invalidate(kRules);
            TileRulesPool::invalidate(kWaterRules);
            TilesetPool::invalidate(kTileset);
            if (project) jasperengine::editor::test::closeProject(*project);
        }

        SceneProject* sceneProject() { return project->getScene(sceneId); }
        Scene* scene() { return sceneProject()->scene; }
        CommandHistory* history() { return CommandHandle::get(sceneId); }

        Entity make(const std::string& name, Entity parent = NULL_ENTITY, Vector3 position = Vector3(0, 0, 0)) {
            Scene* s = scene();
            const Entity entity = s->createEntity();
            s->setEntityName(entity, name);
            s->addComponent<Transform>(entity, Transform{});
            if (parent != NULL_ENTITY) s->addEntityChild(parent, entity, false);
            Transform& transform = s->getComponent<Transform>(entity);
            transform.position = position;
            transform.needUpdate = true;
            sceneProject()->entities.push_back(entity);
            return entity;
        }

        Entity makeGrid(const std::string& name, Entity parent = NULL_ENTITY, Vector3 position = Vector3(0, 0, 0)) {
            const Entity grid = make(name, parent, position);
            GridComponent component;
            component.cellSize = Vector2(kCell, kCell);
            scene()->addComponent<GridComponent>(grid, component);
            return grid;
        }

        Entity makeValues(const std::string& name, Entity grid, const char* rules = kRules) {
            const Entity layer = make(name, grid);
            TilemapLayerComponent component;
            component.tileRules = AssetRef(rules);
            scene()->addComponent<TilemapLayerComponent>(layer, component);
            return layer;
        }

        Entity makeRuleLayer(const std::string& name, Entity grid, Entity source) {
            const Entity layer = make(name, grid);
            TilemapLayerComponent component;
            component.tileset = AssetRef(kTileset);
            component.tileRules = AssetRef(kRules);
            component.ruleLayer = "Walls";
            component.valueSource = source;
            scene()->addComponent<TilemapLayerComponent>(layer, component);
            return layer;
        }

        Entity makeTiles(const std::string& name, Entity grid) {
            const Entity layer = make(name, grid);
            TilemapLayerComponent component;
            component.tileset = AssetRef(kTileset);
            scene()->addComponent<TilemapLayerComponent>(layer, component);
            return layer;
        }

        Entity makeObjectLayer(const std::string& name, Entity grid) {
            const Entity layer = make(name, grid);
            scene()->addComponent<ObjectLayerComponent>(layer, ObjectLayerComponent{});
            return layer;
        }

        Entity makeLevel(const std::string& name, Entity world, Vector3 position, Vector2 size) {
            const Entity level = make(name, world, position);
            LevelComponent component;
            component.size = size;
            scene()->addComponent<LevelComponent>(level, component);
            return level;
        }

        Entity makeWorld(const std::string& name) {
            const Entity world = make(name);
            scene()->addComponent<LevelWorldComponent>(world, LevelWorldComponent{});
            return world;
        }

        void addCollider(Entity layer, TileColliderSource source) {
            TilemapCollider2DComponent collider;
            collider.source = source;
            scene()->addComponent<TilemapCollider2DComponent>(layer, collider);
        }

        void setValue(Entity layer, int x, int y, int value) {
            scene()->getComponent<TilemapLayerComponent>(layer).cells.edit().setTerrainValue(CellCoord{x, y}, (uint8_t)value);
        }

        void move(Entity entity, Vector3 position) {
            Transform& transform = scene()->getComponent<Transform>(entity);
            transform.position = position;
            transform.needUpdate = true;
        }

        // a GameObject with guard.lua, its properties read from the file
        Entity makeGuard(const std::string& name, Entity parent = NULL_ENTITY) {
            const Entity entity = make(name, parent);
            std::vector<ScriptEntry> scripts = {luaEntry("guard.lua")};
            project->updateScriptProperties(sceneProject(), entity, scripts);
            ScriptComponent component;
            component.scripts = scripts;
            scene()->addComponent<ScriptComponent>(entity, component);
            return entity;
        }

        ScriptProperty& prop(Entity entity, const std::string& name) {
            for (ScriptEntry& entry : scene()->getComponent<ScriptComponent>(entity).scripts) {
                for (ScriptProperty& property : entry.properties) {
                    if (property.name == name) return property;
                }
            }
            ADD_FAILURE() << "no property " << name;
            static ScriptProperty none;
            return none;
        }

        // a prefab of a root and one child (the root with `files` as scripts), its scene source deleted
        fs::path makePrefab(const std::string& name, const std::vector<std::string>& files, std::optional<PrefabPlacement> placement) {
            Scene* s = scene();
            const Entity entity = make(name);
            make(name + " Part", entity);
            if (!files.empty()) {
                std::vector<ScriptEntry> scripts;
                for (const std::string& file : files) scripts.push_back(luaEntry(file));
                project->updateScriptProperties(sceneProject(), entity, scripts);
                ScriptComponent component;
                component.scripts = scripts;
                s->addComponent<ScriptComponent>(entity, component);
            }
            const fs::path path = fs::path("prefabs") / (name + ".prefab");
            EXPECT_TRUE(history()->addCommandNoMerge(new CreatePrefabCmd(project.get(), sceneId, path, Stream::encodeEntity(entity, s, project.get(), sceneProject()))));
            EXPECT_TRUE(history()->addCommandNoMerge(new DeleteEntityCmd(project.get(), sceneId, entity)));
            if (placement) {
                std::string error;
                EXPECT_TRUE(op::setPlacement(project.get(), path, placement, "Set Placement", error)) << error;
            }
            return path;
        }

        std::vector<Entity> place(const fs::path& prefab, Entity layer, std::vector<CellCoord> cells) {
            op::PlaceRequest request;
            for (const CellCoord& cell : cells) {
                op::PlaceItem item;
                item.prefab = prefab;
                item.layer = layer;
                item.cell = cell;
                request.items.push_back(item);
            }
            const op::PlaceResult placed = op::place(project.get(), sceneId, request);
            EXPECT_TRUE(placed.ok()) << placed.error.kind << ": " << placed.error.message;
            std::vector<Entity> out;
            for (const op::PlacedObject& object : placed.placed) out.push_back(object.entity);
            return out;
        }

        Entity childOf(Entity parent) {
            for (Entity entity : sceneProject()->entities) {
                const Transform* transform = scene()->findComponent<Transform>(entity);
                if (transform && transform->parent == parent) return entity;
            }
            return NULL_ENTITY;
        }

        lc::Result check(Entity scope = NULL_ENTITY, std::vector<std::string> rules = {}) {
            lc::Options options;
            options.scope = scope;
            options.rules = std::move(rules);
            return lc::run(project.get(), sceneId, options);
        }

        // "rule/kind" of every finding, in order
        static std::vector<std::string> kinds(const lc::Result& result) {
            std::vector<std::string> out;
            for (const lc::Finding& finding : result.findings) out.push_back(finding.rule + "/" + finding.kind);
            return out;
        }

        static const lc::Finding* find(const lc::Result& result, const std::string& kind) {
            for (const lc::Finding& finding : result.findings) {
                if (finding.kind == kind) return &finding;
            }
            return nullptr;
        }

        static lc::Status ruleStatus(const lc::Result& result, const std::string& rule) {
            for (const lc::RuleSummary& summary : result.rules) {
                if (summary.rule == rule) return summary.status;
            }
            ADD_FAILURE() << "the rule " << rule << " did not run";
            return lc::Status::Pass;
        }
    };

    // a map from text rows (the first row is the top), '#' solid, '=' one way, anything else open;
    // the bottom row is y = 0, the first column x = 0
    lc::ReachMap mapOf(const std::vector<std::string>& rows) {
        CellRect area;
        area.minX = 0;
        area.minY = 0;
        area.maxX = (int32_t)rows[0].size() - 1;
        area.maxY = (int32_t)rows.size() - 1;
        lc::ReachMap map(area);
        for (size_t r = 0; r < rows.size(); r++) {
            const int32_t y = (int32_t)(rows.size() - 1 - r);
            for (size_t x = 0; x < rows[r].size(); x++) {
                if (rows[r][x] == '#') map.set(CellCoord{(int32_t)x, y}, lc::ReachCell::Solid);
                else if (rows[r][x] == '=') map.set(CellCoord{(int32_t)x, y}, lc::ReachCell::OneWay);
            }
        }
        return map;
    }

    bool reaches(const std::vector<std::string>& rows, lc::Movement movement, CellCoord from, CellCoord to) {
        const lc::ReachMap map = mapOf(rows);
        return lc::targetReached(map, movement, lc::reachFrom(map, movement, from), to);
    }

}

// An empty scene passes every default rule; reachable is not one of them
TEST_F(LevelCheck, AnEmptyScenePassesEveryDefaultRule) {
    const lc::Result result = check();
    ASSERT_TRUE(result.ok()) << result.error.message;
    EXPECT_EQ(result.verdict, lc::Status::Pass);
    EXPECT_TRUE(result.findings.empty());
    std::vector<std::string> ran;
    for (const lc::RuleSummary& rule : result.rules) ran.push_back(rule.rule);
    // the Scene Check's rules run by default too (scene-check-presets-build-content R1); empty_objects
    // and reachable only when named
    EXPECT_EQ(ran, (std::vector<std::string>{"references", "fields", "bounds", "coverage", "collision", "seams", "limits",
                                             "missing_asset", "stacked_duplicates", "zero_scale"}));
    EXPECT_EQ(result.worst(), nullptr);
}

// R124: a scope that is no Level World, Level or Grid, an unknown rule, and reachable without a
// start are typed errors with a fix
TEST_F(LevelCheck, ScopeRuleAndStartErrorsAreTyped) {
    const Entity plain = make("Plain");
    lc::Result result = check(plain);
    EXPECT_EQ(result.error.kind, "unknown_level");
    EXPECT_EQ(result.error.field, "entity");
    EXPECT_FALSE(result.error.fix.empty());
    result = check(NULL_ENTITY, {"references", "nope"});
    EXPECT_EQ(result.error.kind, "invalid_value");
    EXPECT_EQ(result.error.field, "rules");
    EXPECT_NE(result.error.fix.find("reachable"), std::string::npos) << "the fix lists the rules";
    result = check(NULL_ENTITY, {"reachable"});
    EXPECT_EQ(result.error.kind, "unresolved_reference");
    EXPECT_EQ(result.error.field, "start");
    EXPECT_TRUE(result.findings.empty());
}

// R128 references: required unset (FAIL), a destroyed GameObject in a property and in a list (FAIL),
// another scene (WARN); a reference to a GameObject inside a prefab instance is fine, and a prefab
// instance's own unset reference is found
TEST_F(LevelCheck, ReferencesFindUnsetDestroyedAndOtherSceneTargets) {
    const Entity guard = makeGuard("Guard");
    lc::Result result = check(NULL_ENTITY, {"references"});
    ASSERT_TRUE(result.ok()) << result.error.message;
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"references/required_unset"}));
    EXPECT_EQ(result.findings[0].status, lc::Status::Fail);
    EXPECT_EQ(result.findings[0].entity, guard);
    EXPECT_EQ(result.findings[0].property, "guard.door");
    EXPECT_NE(result.findings[0].fix.find("set_script_properties"), std::string::npos) << result.findings[0].fix;
    EXPECT_EQ(result.verdict, lc::Status::Fail);

    // a door inside a prefab instance: the reference holds
    const fs::path crate = makePrefab("Crate", {}, std::nullopt);
    const Entity grid = makeGrid("Grid");
    const Entity objects = makeObjectLayer("Objects", grid);
    const std::vector<Entity> placed = place(crate, objects, {CellCoord{1, 1}});
    ASSERT_EQ(placed.size(), 1u);
    const Entity part = childOf(placed[0]);
    ASSERT_NE(part, NULL_ENTITY) << "the instance has its child";
    prop(guard, "door").value = EntityReference{part, 0};
    result = check(NULL_ENTITY, {"references"});
    EXPECT_TRUE(result.findings.empty()) << "a reference into a prefab instance is fine: " << result.findings.size();
    EXPECT_EQ(result.verdict, lc::Status::Pass);

    // a GameObject destroyed under the reference (not through the editor's delete, which unsets it)
    const Entity target = make("Target");
    prop(guard, "door").value = EntityReference{target, 0};
    ScriptPropertyList waypoints;
    waypoints.items = {EntityReference{part, 0}, EntityReference{target, 0}};
    prop(guard, "waypoints").value = waypoints;
    scene()->destroyEntity(target);
    auto& entities = sceneProject()->entities;
    entities.erase(std::remove(entities.begin(), entities.end(), target), entities.end());
    result = check(NULL_ENTITY, {"references"});
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"references/destroyed_reference", "references/destroyed_reference"}));
    EXPECT_EQ(result.findings[0].property, "guard.door");
    EXPECT_EQ(result.findings[1].property, "guard.waypoints[1]");
    EXPECT_EQ(result.verdict, lc::Status::Fail);

    // another scene's GameObject: a warning
    prop(guard, "door").value = EntityReference{part, 999};
    prop(guard, "waypoints").value = ScriptPropertyList{};
    result = check(NULL_ENTITY, {"references"});
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"references/other_scene_reference"}));
    EXPECT_EQ(result.findings[0].status, lc::Status::Warn);
    EXPECT_EQ(result.verdict, lc::Status::Warn);

    // a prefab instance whose own required reference is unset
    const fs::path sentry = makePrefab("Sentry", {"guard.lua"}, std::nullopt);
    const std::vector<Entity> sentries = place(sentry, objects, {CellCoord{2, 1}});
    ASSERT_EQ(sentries.size(), 1u);
    prop(guard, "door").value = EntityReference{part, 0};
    result = check(NULL_ENTITY, {"references"});
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"references/required_unset"}));
    EXPECT_EQ(result.findings[0].entity, sentries[0]);
    prop(sentries[0], "door").value = EntityReference{guard, 0};
    EXPECT_EQ(check(NULL_ENTITY, {"references"}).verdict, lc::Status::Pass) << "fixed";
}

// R128 fields: an enum name its list lacks and a number outside min/max (FAIL); PASS once fixed
TEST_F(LevelCheck, FieldsFindInvalidEnumsAndValuesOutOfRange) {
    const Entity guard = makeGuard("Guard");
    prop(guard, "kind").value = std::string("Gem");
    prop(guard, "speed").value = 12.0f;
    lc::Result result = check(NULL_ENTITY, {"fields"});
    ASSERT_TRUE(result.ok());
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"fields/out_of_range", "fields/invalid_enum"}));
    EXPECT_EQ(result.findings[0].property, "guard.speed");
    EXPECT_EQ(result.findings[1].property, "guard.kind");
    for (const lc::Finding& finding : result.findings) EXPECT_EQ(finding.status, lc::Status::Fail);
    EXPECT_EQ(ruleStatus(check(), "references"), lc::Status::Fail) << "door is still unset: the references rule's, not fields'";
    prop(guard, "kind").value = std::string("Coin");
    prop(guard, "speed").value = 10.0f;
    EXPECT_EQ(check(NULL_ENTITY, {"fields"}).verdict, lc::Status::Pass);
}

// R128 bounds on a Level without a Level World (R66): an object, a value and a tile outside its
// rectangle, an object in a solid cell (WARN each, with the cells); PASS once fixed
TEST_F(LevelCheck, BoundsFindContentOutsideALevelAndObjectsInSolidCells) {
    const Entity level = makeLevel("Room", NULL_ENTITY, Vector3(0, 0, 0), Vector2(4 * kCell, 4 * kCell));
    const Entity grid = makeGrid("Grid", level);
    const Entity values = makeValues("Logic", grid);
    const Entity tiles = makeTiles("Art", grid);
    const Entity objects = makeObjectLayer("Objects", grid);
    const Entity coin = make("Coin", objects, cellCenter(7, 0));
    const Entity chest = make("Chest", objects, cellCenter(1, 1));
    setValue(values, 1, 1, 1);
    setValue(values, 5, 1, 1);
    setValue(values, 6, 2, 2);
    scene()->getComponent<TilemapLayerComponent>(tiles).cells.edit().setTile(CellCoord{6, 0}, 0);
    scene()->getComponent<TilemapLayerComponent>(tiles).cells.edit().setTile(CellCoord{2, 0}, 0);

    lc::Result result = check(level, {"bounds"});
    ASSERT_TRUE(result.ok()) << result.error.message;
    EXPECT_EQ(result.scopeKind, lc::ScopeKind::Level);
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"bounds/object_outside_level", "bounds/object_in_solid", "bounds/value_outside_level",
                                                        "bounds/tile_outside_level"}));
    const lc::Finding* outside = find(result, "object_outside_level");
    EXPECT_EQ(outside->entity, coin);
    EXPECT_EQ(outside->cells, (std::vector<CellCoord>{{7, 0}}));
    EXPECT_EQ(find(result, "object_in_solid")->entity, chest);
    const lc::Finding* value = find(result, "value_outside_level");
    EXPECT_EQ(value->layer, values);
    EXPECT_EQ(value->cells, (std::vector<CellCoord>{{5, 1}, {6, 2}}));
    EXPECT_EQ(value->cellCount, 2u);
    EXPECT_EQ(find(result, "tile_outside_level")->cells, (std::vector<CellCoord>{{6, 0}}));
    for (const lc::Finding& finding : result.findings) EXPECT_EQ(finding.status, lc::Status::Warn);
    EXPECT_EQ(result.verdict, lc::Status::Warn);

    // fixed: the coin moved in, the chest off the solid cell, the strays erased
    move(coin, cellCenter(3, 0));
    move(chest, cellCenter(2, 2));
    setValue(values, 5, 1, 0);
    setValue(values, 6, 2, 0);
    scene()->getComponent<TilemapLayerComponent>(tiles).cells.edit().setTile(CellCoord{6, 0}, NO_TILE);
    result = check(level, {"bounds"});
    EXPECT_TRUE(result.findings.empty()) << kinds(result).size();
    EXPECT_EQ(result.verdict, lc::Status::Pass);

    // the Level grows over a stray value: it is inside again
    setValue(values, 4, 1, 1);
    EXPECT_EQ(check(level, {"bounds"}).verdict, lc::Status::Warn);
    scene()->getComponent<LevelComponent>(level).size = Vector2(5 * kCell, 4 * kCell);
    EXPECT_EQ(check(level, {"bounds"}).verdict, lc::Status::Pass);
}

// R128 coverage (R27): cells of a value no rule draws (a painted override is the cell's art) and
// the rules' tile ids the tileset lacks (WARN); PASS once the rules cover them
TEST_F(LevelCheck, CoverageFindsValuesWithoutTilesAndMissingTiles) {
    const Entity grid = makeGrid("Grid");
    const Entity values = makeValues("Logic", grid);
    const Entity walls = makeRuleLayer("Walls", grid, values);
    makeTiles("Unrelated", grid);
    setValue(values, 0, 0, 1);
    setValue(values, 1, 0, 2);
    setValue(values, 2, 0, 2);
    setValue(values, 3, 0, 2);
    // a tile painted on the Rule layer over (3, 0) is that cell's art (R26)
    scene()->getComponent<TilemapLayerComponent>(walls).cells.edit().setTile(CellCoord{3, 0}, 2);
    lc::Result result = check(grid, {"coverage"});
    ASSERT_TRUE(result.ok()) << result.error.message;
    EXPECT_EQ(result.scopeKind, lc::ScopeKind::Grid);
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"coverage/no_tile_for_value", "coverage/missing_tile"}));
    const lc::Finding& water = result.findings[0];
    EXPECT_EQ(water.entity, walls);
    EXPECT_EQ(water.cells, (std::vector<CellCoord>{{1, 0}, {2, 0}}));
    EXPECT_EQ(water.cellCount, 2u);
    EXPECT_NE(water.message.find("Water"), std::string::npos) << water.message;
    EXPECT_NE(water.fix.find("edit_tile_rules"), std::string::npos) << water.fix;
    EXPECT_NE(result.findings[1].message.find("9"), std::string::npos) << result.findings[1].message;
    EXPECT_EQ(result.verdict, lc::Status::Warn);

    // the rules fixed: Platform's tile exists, and Water gets a rule
    std::shared_ptr<TileRulesData> fixed = checkRules(false);
    TileRule* rule = fixed->addRule(0, 0, 0x9abcu);
    rule->pattern.cells[0] = TilePatternCell{TilePatternKind::Value, 2, ""};
    rule->tiles.push_back(TileRuleTile{TileRef{2, ""}, 1.0f});
    TileRulesPool::set(kRules, fixed);
    result = check(grid, {"coverage"});
    EXPECT_TRUE(result.findings.empty()) << kinds(result).size();
    EXPECT_EQ(result.verdict, lc::Status::Pass);

    // a Rule layer reading no Values layer cannot be covered: it says so
    scene()->getComponent<TilemapLayerComponent>(walls).valueSource = NULL_ENTITY;
    result = check(grid, {"coverage"});
    EXPECT_EQ(kinds(result), (std::vector<std::string>{"coverage/coverage_unavailable"}));
}

// R128 collision: colliding values and no Tilemap Collider 2D reading them (FAIL), also with a
// collider of another source; PASS with source Values, and for a table without colliding values
TEST_F(LevelCheck, CollisionNeedsAValuesColliderForCollidingValues) {
    const Entity grid = makeGrid("Grid");
    const Entity values = makeValues("Logic", grid);
    makeValues("Pools", grid, kWaterRules);
    lc::Result result = check(NULL_ENTITY, {"collision"});
    ASSERT_TRUE(result.ok()) << result.error.message;
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"collision/no_values_collider"}));
    EXPECT_EQ(result.findings[0].entity, values) << "the water-only layer collides with nothing";
    EXPECT_EQ(result.findings[0].status, lc::Status::Fail);
    EXPECT_NE(result.findings[0].message.find("Solid"), std::string::npos) << result.findings[0].message;
    EXPECT_NE(result.findings[0].fix.find("tilemapcollider2d"), std::string::npos) << result.findings[0].fix;
    EXPECT_EQ(result.verdict, lc::Status::Fail);

    addCollider(values, TileColliderSource::Terrain);
    result = check(NULL_ENTITY, {"collision"});
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"collision/no_values_collider"})) << "a collider of another source does not count";
    EXPECT_NE(result.findings[0].fix.find("\"source\": \"values\""), std::string::npos) << result.findings[0].fix;

    scene()->getComponent<TilemapCollider2DComponent>(values).source = TileColliderSource::Values;
    result = check(NULL_ENTITY, {"collision"});
    EXPECT_TRUE(result.findings.empty());
    EXPECT_EQ(result.verdict, lc::Status::Pass);
}

// R128 seams: side neighbours whose touching edge cells disagree on solid (WARN, with both sides'
// cells); PASS once they agree; Levels that only touch at a corner are not compared
TEST_F(LevelCheck, SeamsCompareTheTouchingEdgeOfSideNeighboursOnly) {
    const Entity world = makeWorld("World");
    const Vector2 size(4 * kCell, 4 * kCell);
    const Entity a = makeLevel("A", world, Vector3(0, 0, 0), size);
    const Entity b = makeLevel("B", world, Vector3(4 * kCell, 0, 0), size);
    const Entity c = makeLevel("C", world, Vector3(8 * kCell, 4 * kCell, 0), size);
    const Entity valuesA = makeValues("Logic", makeGrid("Grid", a));
    const Entity valuesB = makeValues("Logic", makeGrid("Grid", b));
    const Entity valuesC = makeValues("Logic", makeGrid("Grid", c));
    // A's east column and B's west column: solid on rows 0 and 1 of A, only row 0 of B
    setValue(valuesA, 3, 0, 1);
    setValue(valuesA, 3, 1, 1);
    setValue(valuesB, 0, 0, 1);
    // C touches B only at B's north-east corner: its corner cell is solid, B's is not
    setValue(valuesC, 0, 0, 1);

    lc::Result result = check(NULL_ENTITY, {"seams"});
    ASSERT_TRUE(result.ok()) << result.error.message;
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"seams/seam_mismatch"}));
    const lc::Finding& seam = result.findings[0];
    EXPECT_EQ(seam.status, lc::Status::Warn);
    EXPECT_EQ(seam.entity, a);
    EXPECT_EQ(seam.layer, valuesA);
    EXPECT_EQ(seam.cells, (std::vector<CellCoord>{{3, 1}}));
    EXPECT_EQ(seam.otherLayer, valuesB);
    EXPECT_EQ(seam.otherCells, (std::vector<CellCoord>{{0, 1}}));
    EXPECT_EQ(seam.cellCount, 1u);
    EXPECT_EQ(result.verdict, lc::Status::Warn);

    // checked from one Level: its seams; from the corner neighbour: none
    EXPECT_EQ(kinds(check(b, {"seams"})), (std::vector<std::string>{"seams/seam_mismatch"}));
    EXPECT_TRUE(check(c, {"seams"}).findings.empty());

    setValue(valuesB, 0, 1, 1);
    result = check(world, {"seams"});
    EXPECT_EQ(result.scopeKind, lc::ScopeKind::LevelWorld);
    EXPECT_TRUE(result.findings.empty());
    EXPECT_EQ(result.verdict, lc::Status::Pass);
}

// R128 limits: more instances of a prefab in one Level than its maxPerLevel (FAIL); counted per
// Level, and per scene outside every Level
TEST_F(LevelCheck, LimitsCountInstancesPerLevel) {
    PrefabPlacement block;
    const fs::path key = makePrefab("Key", {}, block);
    const Entity world = makeWorld("World");
    const Entity a = makeLevel("A", world, Vector3(0, 0, 0), Vector2(8 * kCell, 4 * kCell));
    const Entity b = makeLevel("B", world, Vector3(8 * kCell, 0, 0), Vector2(8 * kCell, 4 * kCell));
    const Entity objectsA = makeObjectLayer("Objects", makeGrid("Grid", a));
    const Entity objectsB = makeObjectLayer("Objects", makeGrid("Grid", b));
    const std::vector<Entity> inA = place(key, objectsA, {CellCoord{1, 1}, CellCoord{2, 1}});
    place(key, objectsB, {CellCoord{1, 1}});
    ASSERT_EQ(inA.size(), 2u);
    EXPECT_EQ(check(NULL_ENTITY, {"limits"}).verdict, lc::Status::Pass) << "no limit yet";

    block.maxPerLevel = 1;
    std::string error;
    ASSERT_TRUE(op::setPlacement(project.get(), key, block, "Set Placement", error)) << error;
    lc::Result result = check(NULL_ENTITY, {"limits"});
    ASSERT_TRUE(result.ok()) << result.error.message;
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"limits/limit_exceeded"})) << "A has two, B one";
    EXPECT_EQ(result.findings[0].status, lc::Status::Fail);
    EXPECT_EQ(result.findings[0].entity, inA[1]) << "the instance past the limit";
    EXPECT_EQ(result.verdict, lc::Status::Fail);
    EXPECT_TRUE(check(b, {"limits"}).findings.empty()) << "B alone is within its limit";

    ASSERT_TRUE(history()->addCommandNoMerge(new DeleteEntityCmd(project.get(), sceneId, inA[1])));
    EXPECT_EQ(check(NULL_ENTITY, {"limits"}).verdict, lc::Status::Pass);
}

// R129: the same scene gives the same findings in the same order; a finding keeps its id when another
// one comes before it
TEST_F(LevelCheck, FindingsAreStableInIdAndOrder) {
    const Entity grid = makeGrid("Grid");
    const Entity values = makeValues("Logic", grid);
    const Entity late = makeGuard("Late");
    const lc::Result first = check();
    const lc::Result again = check();
    ASSERT_EQ(first.findings.size(), again.findings.size());
    for (size_t i = 0; i < first.findings.size(); i++) {
        EXPECT_EQ(first.findings[i].id, again.findings[i].id);
        EXPECT_EQ(first.findings[i].message, again.findings[i].message);
    }
    const std::vector<std::string> before = kinds(first);
    EXPECT_EQ(before, (std::vector<std::string>{"references/required_unset", "collision/no_values_collider"}));
    const std::string lateId = first.findings[0].id;
    // a guard earlier in the hierarchy: its finding comes first, the other keeps its id
    const Entity early = makeGuard("Early", grid);
    const lc::Result after = check();
    ASSERT_EQ(after.findings.size(), 3u);
    EXPECT_EQ(after.findings[0].entity, early);
    EXPECT_EQ(after.findings[1].entity, late);
    EXPECT_EQ(after.findings[1].id, lateId);
    EXPECT_NE(after.findings[0].id, lateId);
    (void)values;
}

// §6.7, platformer: exactly jump_height rows up and jump_distance columns across, not one more
TEST(LevelCheckReach, PlatformerJumpsReachTheirExactLimits) {
    lc::Movement movement;   // platformer, jump height 3, distance 4
    // a ledge three rows above the floor's top, then four
    const std::vector<std::string> three = {
        "........",
        "........",
        "........",
        ".....###",
        "........",
        "........",
        "#####...",
    };
    EXPECT_TRUE(reaches(three, movement, {0, 1}, {6, 4})) << "three rows up";
    const std::vector<std::string> four = {
        "........",
        "........",
        ".....###",
        "........",
        "........",
        "........",
        "#####...",
    };
    EXPECT_FALSE(reaches(four, movement, {0, 1}, {6, 5})) << "four rows up";
    // gaps: the far floor four columns from the edge, then five
    EXPECT_TRUE(reaches({".........", "#####..##"}, movement, {0, 1}, {8, 1})) << "x 4 to 7: three columns";
    EXPECT_TRUE(reaches({"...........", "#####...###"}, movement, {0, 1}, {8, 1})) << "x 4 to 8: four columns";
    EXPECT_FALSE(reaches({"...........", "#####....##"}, movement, {0, 1}, {9, 1})) << "x 4 to 9: five columns";
    movement.jumpDistance = 5;
    EXPECT_TRUE(reaches({"...........", "#####....##"}, movement, {0, 1}, {9, 1})) << "a longer jump crosses it";
    movement.jumpDistance = 4;
    movement.jumpHeight = 4;
    EXPECT_TRUE(reaches(four, movement, {0, 1}, {6, 5})) << "a higher jump reaches it";
}

// §6.7: a one-wide gap in the floor is a jump of two columns (walking reaches only adjacent standable
// cells); on a top-down grid a one-wide gap in a wall lets the flood through
TEST(LevelCheckReach, OneWideGaps) {
    lc::Movement movement;
    const std::vector<std::string> floor = {".......", "###.###"};
    EXPECT_TRUE(reaches(floor, movement, {0, 1}, {6, 1}));
    movement.jumpDistance = 1;
    EXPECT_FALSE(reaches(floor, movement, {0, 1}, {6, 1})) << "a jump of one column does not cross it";

    lc::Movement topDown;
    topDown.mode = lc::MovementMode::TopDown;
    const std::vector<std::string> open = {"..#..", "..#..", ".....", "..#..", "..#.."};
    EXPECT_TRUE(reaches(open, topDown, {0, 0}, {4, 4})) << "through the gap at (2, 2)";
    const std::vector<std::string> closed = {"..#..", "..#..", "..#..", "..#..", "..#.."};
    const lc::ReachMap map = mapOf(closed);
    const lc::Reach reach = lc::reachFrom(map, topDown, {0, 0});
    EXPECT_FALSE(lc::targetReached(map, topDown, reach, {4, 4}));
    EXPECT_EQ(lc::nearestReached(reach, {4, 4}), (std::optional<CellCoord>{CellCoord{1, 4}})) << "the reached cell nearest to the target";
    EXPECT_FALSE(reach.has({3, 0}));
}

// §6.7: a ceiling over the start blocks a jump up; a one-way platform is stood on and jumped through;
// a start in the air falls to the floor; a target in the air is reached by jumping up to it
TEST(LevelCheckReach, CeilingsOneWayPlatformsAndCellsInTheAir) {
    lc::Movement movement;
    // a pit one cell wide: the ledges on either side are a row up, the ceiling over the pit blocks the jump
    EXPECT_FALSE(reaches({"...", ".#.", "...", "#.#", "###"}, movement, {1, 1}, {2, 2}));
    EXPECT_TRUE(reaches({"...", "...", "...", "#.#", "###"}, movement, {1, 1}, {2, 2})) << "without the ceiling the way up is clear";

    const std::vector<std::string> platform = {
        "......",
        "......",
        "==....",
        "......",
        "######",
    };
    // stand on the one-way platform (top (0, 3)), from below through it
    EXPECT_TRUE(reaches(platform, movement, {0, 1}, {0, 3}));
    const lc::ReachMap platformMap = mapOf(platform);
    EXPECT_TRUE(platformMap.standable({1, 3}));
    EXPECT_FALSE(platformMap.blocked({0, 2}));

    const std::vector<std::string> air = {
        "......",
        "......",
        "......",
        "......",
        "######",
    };
    const lc::ReachMap airMap = mapOf(air);
    const lc::Reach fallen = lc::reachFrom(airMap, movement, {2, 4});
    EXPECT_EQ(fallen.start, (std::optional<CellCoord>{CellCoord{2, 1}})) << "the start falls to the floor";
    EXPECT_TRUE(lc::targetReached(airMap, movement, fallen, {5, 3})) << "two rows above the floor: a jump up";
    EXPECT_TRUE(lc::targetReached(airMap, movement, fallen, {5, 4})) << "three rows";
    movement.jumpHeight = 2;
    EXPECT_FALSE(lc::targetReached(airMap, movement, lc::reachFrom(airMap, movement, {2, 4}), {5, 4})) << "out of a lower jump's reach";
}

// §6.7 on a scene: only when named; the Player starts; each target with no path is a WARN with the
// nearest cell reached; top down too
TEST_F(LevelCheck, ReachableOnAScene) {
    const Entity level = makeLevel("Room", NULL_ENTITY, Vector3(0, 0, 0), Vector2(12 * kCell, 6 * kCell));
    const Entity grid = makeGrid("Grid", level);
    const Entity values = makeValues("Logic", grid);
    addCollider(values, TileColliderSource::Values);
    // a floor on row 0 with a wall at x 6 up to row 5: the right side is closed off
    for (int x = 0; x < 12; x++) setValue(values, x, 0, 1);
    for (int y = 1; y < 6; y++) setValue(values, 6, y, 1);
    const Entity objects = makeObjectLayer("Objects", grid);
    const Entity player = make("Player", objects, cellCenter(1, 1));
    const Entity near = make("Gem", objects, cellCenter(4, 1));
    const Entity far = make("Star", objects, cellCenter(9, 1));
    EXPECT_EQ(check(level).verdict, lc::Status::Pass) << "reachable is not a default rule";

    lc::Options options;
    options.scope = level;
    options.rules = {"reachable"};
    lc::Result result = lc::run(project.get(), sceneId, options);
    ASSERT_TRUE(result.ok()) << result.error.message;
    EXPECT_EQ(result.start, player);
    EXPECT_EQ(result.startCell, (std::optional<CellCoord>{CellCoord{1, 1}}));
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"reachable/unreachable"}));
    EXPECT_EQ(result.findings[0].entity, far);
    EXPECT_EQ(result.findings[0].status, lc::Status::Warn);
    EXPECT_EQ(result.findings[0].nearest, (std::optional<CellCoord>{CellCoord{5, 1}}));
    EXPECT_EQ(result.verdict, lc::Status::Warn) << "reachable only warns";

    // explicit targets, and a gap in the wall opens the way (top down)
    options.targets = {near};
    EXPECT_TRUE(lc::run(project.get(), sceneId, options).findings.empty());
    options.targets = {};
    options.movement.mode = lc::MovementMode::TopDown;
    EXPECT_EQ(kinds(lc::run(project.get(), sceneId, options)), (std::vector<std::string>{"reachable/unreachable"}));
    setValue(values, 6, 3, 0);
    result = lc::run(project.get(), sceneId, options);
    EXPECT_TRUE(result.findings.empty()) << "top down: through the one-wide gap";
    EXPECT_EQ(result.verdict, lc::Status::Pass);
}

// ---- the Scene Check (docs/specs/scene-check-presets-build-content.md R1-R5, AC1-AC3, AC16)

class SceneCheck : public LevelCheck {
protected:
    // a Sprite GameObject (Mesh and Sprite, as the create menu makes it)
    Entity sprite(const std::string& name, Vector3 position, Entity parent = NULL_ENTITY, unsigned width = 1) {
        const Entity entity = make(name, parent, position);
        scene()->addComponent<MeshComponent>(entity, MeshComponent{});
        SpriteComponent component;
        component.width = width;
        component.height = width;
        scene()->addComponent<SpriteComponent>(entity, component);
        return entity;
    }

    lc::Result checkWith(std::vector<std::string> rules, lc::Only only = lc::Only::Scene) {
        lc::Options options;
        options.rules = std::move(rules);
        options.only = only;
        return lc::run(project.get(), sceneId, options);
    }
};

// R1 stacked_duplicates: a later copy with the same components, values and transform (within
// epsilon) is flagged and the first stays; another value, parent or position is no copy (R5: the
// same id run after run)
TEST_F(SceneCheck, StackedDuplicatesFlagTheLaterCopy) {
    sprite("Crate", Vector3(2, 3, 0));
    const Entity copy = sprite("Crate (1)", Vector3(2.0004f, 3, 0));
    sprite("Wider", Vector3(2, 3, 0), NULL_ENTITY, 2);
    sprite("Elsewhere", Vector3(5, 3, 0));
    sprite("Crate (2)", Vector3(2, 3, 0), make("Holder"));
    const lc::Result result = checkWith({"stacked_duplicates"});
    ASSERT_TRUE(result.ok()) << result.error.message;
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"stacked_duplicates/duplicate"}));
    EXPECT_EQ(result.findings[0].entity, copy);
    EXPECT_EQ(result.findings[0].status, lc::Status::Warn);
    EXPECT_TRUE(result.findings[0].fixable());
    EXPECT_NE(result.findings[0].message.find("\"Crate\""), std::string::npos) << result.findings[0].message;
    lc::Options tight;
    tight.rules = {"stacked_duplicates"};
    tight.epsilon = 0.0001f;
    EXPECT_TRUE(lc::run(project.get(), sceneId, tight).findings.empty()) << "a tighter epsilon tells them apart";
    EXPECT_EQ(checkWith({"stacked_duplicates"}).findings[0].id, result.findings[0].id);
}

// R1 zero_scale: on something that draws, or that has children; a lone marker is fine
TEST_F(SceneCheck, ZeroScaleNeedsSomethingToDraw) {
    const Entity flat = sprite("Flat", Vector3(0, 0, 0));
    scene()->getComponent<Transform>(flat).scale = Vector3(1, 0, 1);
    scene()->getComponent<Transform>(make("Marker")).scale = Vector3(0, 0, 0);
    const Entity parent = make("Parent");
    make("Child", parent);
    scene()->getComponent<Transform>(parent).scale = Vector3(0, 1, 1);
    const lc::Result result = checkWith({"zero_scale"});
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"zero_scale/axis", "zero_scale/axis"}));
    EXPECT_EQ(result.findings[0].entity, flat);
    EXPECT_EQ(result.findings[1].entity, parent);
    EXPECT_EQ(result.findings[0].status, lc::Status::Fail);
    EXPECT_NE(result.findings[0].message.find("on y"), std::string::npos) << result.findings[0].message;
}

// R1 empty_objects: only when named; a referenced marker and a parent are not empty
TEST_F(SceneCheck, EmptyObjectsOnlyWhenNamed) {
    const Entity empty = make("Empty");
    const Entity door = make("Door");
    const Entity guard = makeGuard("Guard");
    prop(guard, "door").value = EntityReference{door, 0};
    make("Leaf", make("Group"));
    const lc::Result defaults = check();
    EXPECT_TRUE(defaults.findings.empty()) << "not a default rule: " << (defaults.findings.empty() ? std::string() : defaults.findings[0].id);
    const lc::Result result = checkWith({"empty_objects"});
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"empty_objects/empty", "empty_objects/empty"}));
    EXPECT_EQ(result.findings[0].entity, empty);
    EXPECT_EQ(scene()->getEntityName(result.findings[1].entity), "Leaf");
}

// R1 missing_asset: a GameObject naming a file the project lacks, with the field and the path
TEST_F(SceneCheck, MissingAssetPerGameObject) {
    const Entity grid = makeGrid("Grid");
    makeValues("Present", grid);
    const Entity gone = makeValues("Gone", grid, "gone.tilerules");
    const lc::Result result = checkWith({"missing_asset"});
    ASSERT_TRUE(result.ok()) << result.error.message;
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"missing_asset/missing_reference"}));
    EXPECT_EQ(result.findings[0].entity, gone);
    EXPECT_EQ(result.findings[0].status, lc::Status::Fail);
    EXPECT_FALSE(result.findings[0].fixable()) << "a person restores or relinks it";
    EXPECT_NE(result.findings[0].message.find("gone.tilerules"), std::string::npos) << result.findings[0].message;
}

// R2, R3: fix all is one undo step; undo restores every change, redo applies them again
TEST_F(SceneCheck, FixAllIsOneUndoStep) {
    sprite("Crate", Vector3(1, 1, 0));
    sprite("Crate (1)", Vector3(1, 1, 0));
    const Entity flat = sprite("Flat", Vector3(4, 0, 0));
    scene()->getComponent<Transform>(flat).scale = Vector3(2, 0, 1);
    const Entity guard = makeGuard("Guard");
    prop(guard, "speed").value = 12.0f;
    const size_t entitiesBefore = sceneProject()->entities.size();

    lc::Result result = checkWith({"stacked_duplicates", "zero_scale", "fields"});
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"fields/out_of_range", "stacked_duplicates/duplicate", "zero_scale/axis"}));
    const lc::FixPlan plan = lc::planFixes(result, {"all"});
    ASSERT_EQ(plan.count(), 3u);
    EXPECT_TRUE(plan.unknown.empty());
    EXPECT_EQ(lc::fixStepName(result, plan), "Scene Check: Fix 3 problems");
    const size_t position = history()->position();
    std::string error;
    ASSERT_TRUE(lc::applyFixes(project.get(), sceneId, result, plan, error)) << error;
    EXPECT_EQ(history()->position(), position + 1) << "one undo step";
    EXPECT_TRUE(checkWith({"stacked_duplicates", "zero_scale", "fields"}).findings.empty());
    EXPECT_EQ(sceneProject()->entities.size(), entitiesBefore - 1);
    EXPECT_EQ(scene()->getComponent<Transform>(flat).scale, Vector3(2, 1, 1));
    EXPECT_FLOAT_EQ(std::get<float>(prop(guard, "speed").value), 10.0f);

    ASSERT_TRUE(history()->undo());
    EXPECT_EQ(kinds(checkWith({"stacked_duplicates", "zero_scale", "fields"})),
              (std::vector<std::string>{"fields/out_of_range", "stacked_duplicates/duplicate", "zero_scale/axis"}));
    EXPECT_EQ(sceneProject()->entities.size(), entitiesBefore);
    ASSERT_TRUE(history()->redo());
    EXPECT_TRUE(checkWith({"stacked_duplicates", "zero_scale", "fields"}).findings.empty());
}

// R2, R3: by rule and by id; a dead reference is cleared; what cannot be fixed says why
TEST_F(SceneCheck, FixByRuleAndById) {
    const Entity guard = makeGuard("Guard");
    const Entity target = make("Target");
    prop(guard, "door").value = EntityReference{target, 0};
    scene()->destroyEntity(target);
    auto& entities = sceneProject()->entities;
    entities.erase(std::remove(entities.begin(), entities.end(), target), entities.end());
    const Entity flat = sprite("Flat", Vector3(0, 0, 0));
    scene()->getComponent<Transform>(flat).scale = Vector3(0, 1, 1);
    const Entity other = sprite("Other", Vector3(3, 0, 0));
    scene()->getComponent<Transform>(other).scale = Vector3(1, 1, 0);

    lc::Result result = checkWith({"references", "zero_scale"});
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"references/destroyed_reference", "zero_scale/axis", "zero_scale/axis"}));
    // by id: only that one
    lc::FixPlan plan = lc::planFixes(result, {result.findings[1].id});
    ASSERT_EQ(plan.count(), 1u);
    EXPECT_EQ(lc::fixStepName(result, plan), "Scene Check: Set scale x of \"Flat\" to 1");
    std::string error;
    ASSERT_TRUE(lc::applyFixes(project.get(), sceneId, result, plan, error)) << error;
    result = checkWith({"references", "zero_scale"});
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"references/destroyed_reference", "zero_scale/axis"}));
    // by rule
    plan = lc::planFixes(result, {"references"});
    ASSERT_EQ(plan.count(), 1u);
    ASSERT_TRUE(lc::applyFixes(project.get(), sceneId, result, plan, error)) << error;
    EXPECT_EQ(std::get<EntityReference>(prop(guard, "door").value).entity, NULL_ENTITY);
    result = checkWith({"references", "zero_scale"});
    // the cleared required door is now unset: a person must pick one
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"references/required_unset", "zero_scale/axis"}));
    plan = lc::planFixes(result, {"all"});
    EXPECT_EQ(plan.count(), 1u);
    ASSERT_EQ(plan.notFixable.size(), 1u);
    EXPECT_EQ(plan.notFixable[0].first, result.findings[0].id);
    EXPECT_FALSE(plan.notFixable[0].second.empty());
}

// R3: an id the run does not have is reported back
TEST_F(SceneCheck, UnknownFixIdNamesTheIds) {
    sprite("Crate", Vector3(1, 1, 0));
    sprite("Crate (1)", Vector3(1, 1, 0));
    const lc::Result result = checkWith({"stacked_duplicates"});
    const lc::FixPlan plan = lc::planFixes(result, {"stacked_duplicates/duplicate/Nope", "zero_scale"});
    EXPECT_EQ(plan.unknown, (std::vector<std::string>{"stacked_duplicates/duplicate/Nope"})) << "a rule id is never unknown";
    EXPECT_TRUE(plan.fixes.empty());
}

// R4: the selection and its children only
TEST_F(SceneCheck, SelectionOnlyNarrowsFindings) {
    const Entity group = make("Group");
    const Entity inside = sprite("Inside", Vector3(0, 0, 0), group);
    scene()->getComponent<Transform>(inside).scale = Vector3(0, 1, 1);
    const Entity outside = sprite("Outside", Vector3(0, 0, 0));
    scene()->getComponent<Transform>(outside).scale = Vector3(0, 1, 1);
    project->setSelectedEntity(sceneId, group);
    lc::Result result = checkWith({"zero_scale"}, lc::Only::Selection);
    ASSERT_EQ(result.findings.size(), 1u);
    EXPECT_EQ(result.findings[0].entity, inside);
    EXPECT_EQ(checkWith({"zero_scale"}).findings.size(), 2u);
}

// R4: an inactive GameObject is not visible; without a Scene view camera every active one is
TEST_F(SceneCheck, VisibleOnlySkipsInactiveAndOffscreen) {
    const Entity shown = sprite("Shown", Vector3(0, 0, 0));
    scene()->getComponent<Transform>(shown).scale = Vector3(0, 1, 1);
    const Entity hidden = sprite("Hidden", Vector3(0, 0, 0));
    scene()->getComponent<Transform>(hidden).scale = Vector3(0, 1, 1);
    scene()->setEntityActive(hidden, false);
    const lc::Result result = checkWith({"zero_scale"}, lc::Only::Visible);
    ASSERT_EQ(result.findings.size(), 1u);
    EXPECT_EQ(result.findings[0].entity, shown);
}

// R28: 5,000 GameObjects (50 of them stacked copies) under 100 ms with the default rules; every copy
// costs a comparison of all its components' values, which the budget's 1 % of copies bounds
TEST_F(SceneCheck, FiveThousandObjectsUnderBudget) {
    for (int i = 0; i < 5000; i++) {
        const int j = i < 4950 ? i : i - 4950;
        sprite("Tile " + std::to_string(i), Vector3((float)(j % 100) * 2.0f, (float)(j / 100) * 2.0f, 0));
    }
    const auto start = std::chrono::steady_clock::now();
    const lc::Result result = check();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    ASSERT_TRUE(result.ok()) << result.error.message;
    EXPECT_EQ(result.findings.size(), 50u) << "each copy";
    std::printf("[ PERF ] Scene Check of 5000 GameObjects: %.1f ms (budget 100 ms)\n", ms);
    // each rule's share, to see where the time goes
    for (const std::string& rule : lc::ruleIds()) {
        if (lc::isOptInRule(rule)) continue;
        const auto ruleStart = std::chrono::steady_clock::now();
        check(NULL_ENTITY, {rule});
        std::printf("[ PERF ]   %s: %.1f ms\n", rule.c_str(),
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ruleStart).count());
    }
    if (editor::test::perfSlack() > 0.0) {
        EXPECT_LT(ms, 100.0 * editor::test::perfSlack());
    }
}

// R23: the window's Fix All of Kind fixes that rule only, in one undo step, and lists what it fixed
TEST_F(SceneCheck, WindowFixAllOfKindFixesOnlyThatRule) {
    sprite("Crate", Vector3(1, 1, 0));
    sprite("Crate (1)", Vector3(1, 1, 0));
    const Entity flat = sprite("Flat", Vector3(4, 0, 0));
    scene()->getComponent<Transform>(flat).scale = Vector3(0, 1, 1);
    const Entity thin = sprite("Thin", Vector3(8, 0, 0));
    scene()->getComponent<Transform>(thin).scale = Vector3(1, 0, 1);
    SceneCheckWindow window(project.get());
    window.openFor(sceneId, NULL_ENTITY);
    window.setRules({"stacked_duplicates", "zero_scale"});
    ASSERT_NE(window.result(), nullptr);
    ASSERT_EQ(kinds(*window.result()), (std::vector<std::string>{"stacked_duplicates/duplicate", "zero_scale/axis", "zero_scale/axis"}));
    const size_t position = history()->position();
    ASSERT_TRUE(window.fixKind("zero_scale")) << window.getNotice();
    EXPECT_EQ(history()->position(), position + 1) << "one undo step";
    EXPECT_EQ(kinds(*window.result()), (std::vector<std::string>{"stacked_duplicates/duplicate"}));
    EXPECT_EQ(window.getFixed().size(), 2u) << "listed as Fixed";
    ASSERT_TRUE(window.fixAll());
    EXPECT_TRUE(window.result()->findings.empty());
    EXPECT_FALSE(window.fixAll()) << "nothing left to fix";
}

// R24: the Inspector's Check Level opens the window on its GameObject only
TEST_F(SceneCheck, WindowOpenForEntityScopesTheCheck) {
    const Entity gridA = makeGrid("Grid A");
    const Entity logicA = makeValues("Logic A", gridA);
    setValue(logicA, 0, 0, 1);
    const Entity gridB = makeGrid("Grid B", NULL_ENTITY, Vector3(500, 0, 0));
    const Entity logicB = makeValues("Logic B", gridB);
    setValue(logicB, 0, 0, 1);
    SceneCheckWindow window(project.get());
    window.openFor(sceneId, gridA);
    ASSERT_NE(window.result(), nullptr);
    EXPECT_TRUE(window.isOpen());
    EXPECT_EQ(window.getScope(), gridA);
    ASSERT_EQ(kinds(*window.result()), (std::vector<std::string>{"collision/no_values_collider"}));
    EXPECT_EQ(window.result()->findings[0].entity, logicA);
    window.clearScope();
    EXPECT_EQ(window.result()->count(lc::Status::Fail), 2u) << "the whole scene again";
}

// Review fix: two stacked GameObjects are duplicates only when their whole subtrees match: a copy
// with other children is no duplicate; a pasted-twice group (a Transform-only root) is one
TEST_F(SceneCheck, DuplicatesCompareWholeSubtrees) {
    const Entity shelf = sprite("Shelf", Vector3(3, 0, 0));
    sprite("Book", Vector3(0, 1, 0), shelf);
    const Entity other = sprite("Shelf (1)", Vector3(3, 0, 0));
    sprite("Vase", Vector3(0, 1, 0), other, 2);
    sprite("Lamp", Vector3(1, 1, 0), other);
    EXPECT_TRUE(checkWith({"stacked_duplicates"}).findings.empty()) << "other children: no duplicate";

    const Entity group = make("Props", NULL_ENTITY, Vector3(9, 0, 0));
    sprite("Crate", Vector3(0, 0, 0), group);
    const Entity pasted = make("Props (1)", NULL_ENTITY, Vector3(9, 0, 0));
    sprite("Crate", Vector3(0, 0, 0), pasted);
    const lc::Result result = checkWith({"stacked_duplicates"});
    ASSERT_EQ(kinds(result), (std::vector<std::string>{"stacked_duplicates/duplicate"})) << "the group pasted twice";
    EXPECT_EQ(result.findings[0].entity, pasted);
    EXPECT_TRUE(result.findings[0].fixable());
}

// Review fix: a copy something references is not deleted by a fix (the finding names the referrer)
TEST_F(SceneCheck, ReferencedCopyIsNotFixable) {
    sprite("Crate", Vector3(1, 1, 0));
    const Entity copy = sprite("Crate (1)", Vector3(1, 1, 0));
    const Entity guard = makeGuard("Guard");
    prop(guard, "door").value = EntityReference{copy, 0};
    const lc::Result result = checkWith({"stacked_duplicates"});
    ASSERT_EQ(result.findings.size(), 1u);
    EXPECT_FALSE(result.findings[0].fixable()) << "Fix All must not delete it";
    EXPECT_NE(result.findings[0].fix.find("\"Guard\""), std::string::npos) << result.findings[0].fix;
    EXPECT_TRUE(lc::planFixes(result, {"all"}).fixes.empty());
}

// Review fix: a duplicate inside a prefab instance is the prefab's: not fixed in the scene
TEST_F(SceneCheck, PrefabMemberCopyIsNotFixable) {
    Scene* s = scene();
    const Entity rack = make("Rack");
    sprite("Box", Vector3(0, 0, 0), rack);
    sprite("Box (1)", Vector3(0, 0, 0), rack);
    const fs::path path = fs::path("prefabs") / "Rack.prefab";
    ASSERT_TRUE(history()->addCommandNoMerge(new CreatePrefabCmd(project.get(), sceneId, path, Stream::encodeEntity(rack, s, project.get(), sceneProject()))));
    ASSERT_TRUE(history()->addCommandNoMerge(new DeleteEntityCmd(project.get(), sceneId, rack)));
    const Entity grid = makeGrid("Grid");
    const Entity objects = makeObjectLayer("Objects", grid);
    const std::vector<Entity> placed = place(path, objects, {CellCoord{1, 1}});
    ASSERT_EQ(placed.size(), 1u);
    const lc::Result result = checkWith({"stacked_duplicates"});
    ASSERT_EQ(result.findings.size(), 1u) << "the instance's stacked boxes";
    EXPECT_FALSE(result.findings[0].fixable());
    EXPECT_NE(result.findings[0].fix.find("Rack.prefab"), std::string::npos) << result.findings[0].fix;
}

// Review fix: undoing Fix All gives the scene back exactly (every GameObject, id and value)
TEST_F(SceneCheck, UndoRestoresTheExactScene) {
    const Entity crate = sprite("Crate", Vector3(1, 1, 0));
    sprite("Lid", Vector3(0, 1, 0), crate);
    const Entity copy = sprite("Crate (1)", Vector3(1, 1, 0));
    sprite("Lid", Vector3(0, 1, 0), copy);
    const Entity flat = sprite("Flat", Vector3(5, 0, 0));
    scene()->getComponent<Transform>(flat).scale = Vector3(1, 0, 1);
    const std::string before = YAML::Dump(Stream::encodeSceneProject(project.get(), sceneProject()));
    const lc::Result result = checkWith({"stacked_duplicates", "zero_scale"});
    const lc::FixPlan plan = lc::planFixes(result, {"all"});
    ASSERT_EQ(plan.count(), 2u) << "the copy (with its lid) and the flat scale";
    std::string error;
    ASSERT_TRUE(lc::applyFixes(project.get(), sceneId, result, plan, error)) << error;
    EXPECT_FALSE(scene()->isEntityCreated(copy));
    EXPECT_NE(YAML::Dump(Stream::encodeSceneProject(project.get(), sceneProject())), before);
    ASSERT_TRUE(history()->undo());
    EXPECT_EQ(YAML::Dump(Stream::encodeSceneProject(project.get(), sceneProject())), before) << "undo restores the scene exactly";
}

// Review fix: references held in lists (a particle system's collision planes, a script's list of
// targets) keep a Transform-only GameObject from being an empty object
TEST_F(SceneCheck, EmptyObjectsSeeReferencesInLists) {
    const Entity plane = make("Plane");
    const Entity emitter = make("Emitter");
    ParticleSystemComponent particles;
    particles.collisionPlanes = {plane};
    scene()->addComponent<ParticleSystemComponent>(emitter, particles);
    const Entity point = make("Point");
    const Entity guard = makeGuard("Guard");
    ScriptPropertyList waypoints;
    waypoints.items = {EntityReference{point, 0}};
    prop(guard, "waypoints").value = waypoints;
    const Entity lone = make("Lone");
    const lc::Result result = checkWith({"empty_objects"});
    ASSERT_EQ(result.findings.size(), 1u) << (result.findings.empty() ? std::string() : result.findings[0].id);
    EXPECT_EQ(result.findings[0].entity, lone);
}

}
