// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// docs/specs/S106-level-design.md AC16 to AC18, the apply halves (R67 to R80, D12, §9): the plan's
// level-design view applied to a scene built from the synthetic fixtures of
// editor/tests/fixtures/tilemaps (gen_fixtures.py): Levels and their layouts, Values layers with
// their numbers, baked tiles with offsets and alpha, Rule layers that solve to the file's art,
// objects as prefab instances with every field type, R74's three mapping steps with the generated
// files' exact contents, references across levels, enums written once, level fields, Tiled
// objects, the linked re-import by source id, a copy's unlinking, and R81's upgrade.

#include "tilemap/import/LevelImportApply.h"
#include "tilemap/import/LevelImportScripts.h"
#include "tilemap/import/TilemapImportApply.h"

#include "Catalog.h"
#include "Engine.h"
#include "Project.h"
#include "Stream.h"
#include "TempDir.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/AddComponentCmd.h"
#include "command/type/CreateEntityCmd.h"
#include "command/type/CreatePrefabCmd.h"
#include "command/type/DeleteEntityCmd.h"
#include "command/type/DuplicateEntityCmd.h"
#include "component/GridComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "component/MapImportComponent.h"
#include "component/ObjectLayerComponent.h"
#include "component/PrefabComponent.h"
#include "component/ScriptComponent.h"
#include "component/MeshComponent.h"
#include "component/SpriteComponent.h"
#include "component/TilemapCollider2DComponent.h"
#include "component/TilemapLayerComponent.h"
#include "level/LevelQueries.h"
#include "pixelart/PixelImage.h"
#include "support/EditorTestSupport.h"
#include "tilemap/ObjectPlacement.h"
#include "tilemap/TileCells.h"
#include "tilemap/TileEntries.h"
#include "tilemap/TileRuleSolver.h"
#include "tilemap/TileRules.h"
#include "tilemap/Tileset.h"
#include "util/Prefab.h"
#include "util/ProjectUtils.h"
#include "util/PrefabPlacement.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

namespace LevelImportApplyTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::tilemapimport;
using Json = nlohmann::json;

namespace {

    const fs::path kFixtures = fs::path(JASPER_TEST_REPO_DIR) / "editor/tests/fixtures/tilemaps";

    std::string readText(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }

    void writeText(const fs::path& path, const std::string& text) {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << text;
    }

    double ppu() {
        return static_cast<double>(Engine::getPixelsPerUnit());
    }

    void expectNear(const Vector3& v, double x, double y, const std::string& what) {
        EXPECT_NEAR(v.x, x, 1e-4) << what;
        EXPECT_NEAR(v.y, y, 1e-4) << what;
    }

    template<typename T>
    T elementAt(const std::vector<ScriptPropertyElement>& list, size_t index, const std::string& what) {
        if (index >= list.size() || !std::holds_alternative<T>(list[index])) {
            ADD_FAILURE() << what << "[" << index << "]: " << list.size() << " element(s), not of that type";
            return T();
        }
        return std::get<T>(list[index]);
    }

    class LevelImportApplyTest : public ::testing::Test {
    protected:
        jasperengine::test::TempDir dir;
        fs::path root;
        fs::path maps;
        // useProjectPaths registers the project for the binary's end (releaseAtExit): it outlives the test
        Project* project = nullptr;
        uint32_t sceneId = NULL_PROJECT_SCENE;

        void SetUp() override {
            jasperengine::editor::test::ensureEngine();
            Engine::pauseGameEvents(true);
            Engine::setAsyncLoading(false);
            root = dir.path() / "project";
            maps = root / "assets" / "maps";
            fs::create_directories(root / ".jasperengine");
            fs::create_directories(root / "lua");
            fs::create_directories(root / "prefabs");
            fs::create_directories(maps / "art");
            writeText(root / "project.yaml", "name: levelimport\nassetsDir: assets\nluaDir: lua\n");
            for (const char* file : {"ldtk_levels.ldtk", "ldtk_gridvania.ldtk", "ldtk_linear_h.ldtk", "ldtk_linear_v.ldtk", "ldtk_multiworld.ldtk",
                                     "ldtk_rules_exact.ldtk", "objects.tmj"}) {
                fs::copy_file(kFixtures / file, maps / file, fs::copy_options::overwrite_existing);
            }
            fs::copy(kFixtures / "ldtk_gridvania", maps / "ldtk_gridvania", fs::copy_options::recursive | fs::copy_options::overwrite_existing);
            for (const char* image : {"terrain.png", "props.png", "sky.png"}) {
                jasperengine::editor::pixelart::PixelImage png(64, 64);
                ASSERT_TRUE(png.savePng(maps / "art" / image));
            }
            static std::vector<std::unique_ptr<Project>> keptAlive;
            keptAlive.push_back(std::make_unique<Project>());
            project = keptAlive.back().get();
            project->setSkipProjectLock(true);
            jasperengine::editor::test::useProjectPaths(project);
            ASSERT_TRUE(project->loadProject(root, false));
            jasperengine::editor::test::useProjectPaths(project);
            std::string error;
            sceneId = project->createSceneNow("Level", SceneType::SCENE_2D, {}, false, UnsavedChoice::Discard, &error);
            ASSERT_NE(project->getScene(sceneId), nullptr) << error;
        }

        void TearDown() override {
            if (project) jasperengine::editor::test::closeProject(*project);
        }

        SceneProject* sceneProject() { return project->getScene(sceneId); }
        Scene* scene() { return sceneProject()->scene; }
        CommandHistory* history() { return CommandHandle::get(sceneId); }

        ImportPlan planOf(const std::string& file) {
            ImportPlan plan;
            std::vector<ImportProblem> problems;
            EXPECT_TRUE(loadPlan(project, maps / file, plan, problems)) << (problems.empty() ? std::string() : problems[0].message);
            return plan;
        }

        MapImportOptions optionsFor(const std::string& file) {
            MapImportOptions options;
            options.project = project;
            options.sceneId = sceneId;
            options.mapFile = maps / file;
            return options;
        }

        MapImportResult importMap(const std::string& file, const std::function<void(MapImportOptions&)>& tweak = {}) {
            MapImportOptions options = optionsFor(file);
            if (tweak) tweak(options);
            MapImportResult result = applyMapImport(planOf(file), options);
            EXPECT_TRUE(result.ok) << result.problem.kind << ": " << result.problem.message;
            return result;
        }

        // what the import made of a source id (D12)
        Entity made(Entity importRoot, const std::string& id) {
            const MapImportComponent* component = scene()->findComponent<MapImportComponent>(importRoot);
            if (!component) return NULL_ENTITY;
            for (const MapImportId& item : component->ids) {
                if (item.id == id) return item.entity;
            }
            return NULL_ENTITY;
        }

        Vector3 positionOf(Entity entity) {
            const PropertyData data = Catalog::findProperty(scene(), entity, ComponentType::Transform, "position");
            return data.ref ? *static_cast<const Vector3*>(data.ref) : Vector3(1e9f, 1e9f, 1e9f);
        }

        Vector3 scaleOf(Entity entity) {
            const PropertyData data = Catalog::findProperty(scene(), entity, ComponentType::Transform, "scale");
            return data.ref ? *static_cast<const Vector3*>(data.ref) : Vector3(0.0f, 0.0f, 0.0f);
        }

        const ScriptProperty* prop(Entity entity, const std::string& name) {
            const ScriptComponent* component = scene()->findComponent<ScriptComponent>(entity);
            if (!component) return nullptr;
            for (const ScriptEntry& entry : component->scripts) {
                for (const ScriptProperty& property : entry.properties) {
                    if (property.name == name) return &property;
                }
            }
            return nullptr;
        }

        template<typename T>
        T valueOf(Entity entity, const std::string& name) {
            const ScriptProperty* property = prop(entity, name);
            if (!property || !std::holds_alternative<T>(property->value)) {
                std::string declared;
                if (const ScriptComponent* component = scene()->findComponent<ScriptComponent>(entity)) {
                    for (const ScriptEntry& entry : component->scripts) {
                        declared += entry.className + ":";
                        for (const ScriptProperty& p : entry.properties) declared += " " + p.name + "/" + std::to_string(p.value.index());
                    }
                }
                ADD_FAILURE() << "no " << name << " of that type on " << scene()->getEntityName(entity) << "; it has " << declared;
                return T();
            }
            return std::get<T>(property->value);
        }

        std::vector<ScriptPropertyElement> listOf(Entity entity, const std::string& name) {
            const ScriptProperty* property = prop(entity, name);
            const ScriptPropertyList* list = property ? std::get_if<ScriptPropertyList>(&property->value) : nullptr;
            if (!list) {
                ADD_FAILURE() << "no list " << name;
                return {};
            }
            return list->items;
        }

        bool reported(const MapImportResult& result, const std::string& kind, const std::string& name) {
            return std::any_of(result.report.notImported.begin(), result.report.notImported.end(),
                               [&](const ImportNote& n) { return n.kind == kind && n.name == name; });
        }

        std::string prefabOf(Entity entity) {
            const PrefabComponent* component = scene()->findComponent<PrefabComponent>(entity);
            return component ? fs::path(component->path).generic_string() : std::string();
        }

        // a prefab of one GameObject with the Lua script `script` (lua/), as the user would make one
        fs::path makePrefab(const std::string& name, const std::string& script) {
            Scene* s = scene();
            auto* create = new CreateEntityCmd(project, sceneId, name, EntityCreationType::GAMEOBJECT);
            EXPECT_TRUE(history()->addCommandNoMerge(create));
            const Entity entity = create->getEntity();
            ScriptEntry entry;
            entry.type = ScriptType::LUA;
            entry.enabled = true;
            entry.path = script;
            entry.className = fs::path(script).stem().string();
            std::vector<ScriptEntry> scripts{entry};
            project->updateScriptProperties(sceneProject(), entity, scripts);
            ScriptComponent component;
            component.scripts = scripts;
            s->addComponent<ScriptComponent>(entity, component);
            const fs::path path = fs::path("prefabs") / (name + ".prefab");
            EXPECT_TRUE(history()->addCommandNoMerge(new CreatePrefabCmd(project, sceneId, path, Stream::encodeEntity(entity, s, project, sceneProject()))));
            EXPECT_TRUE(history()->addCommandNoMerge(new DeleteEntityCmd(project, sceneId, entity)));
            return path;
        }
    };

}

// AC16: one Level per level under the Level World of its world, at its rectangle over Pixels Per
// Unit; one Grid at each level's top-left corner; Values layers keep the file's numbers; stacks,
// translucent and off-grid tiles are baked with their offsets and alpha, no overlay layer; one undo
TEST_F(LevelImportApplyTest, LevelsValuesAndBakedTilesAreOneUndoStep) {
    const size_t before = history()->position();
    const MapImportResult result = importMap("ldtk_levels.ldtk");
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(history()->position(), before + 1) << "one undo step";
    const Entity world = result.root;
    ASSERT_NE(scene()->findComponent<LevelWorldComponent>(world), nullptr) << "three levels: the root is their Level World";
    EXPECT_EQ(scene()->getComponent<LevelWorldComponent>(world).layout, LevelLayout::Free);
    const MapImportComponent* mapImport = scene()->findComponent<MapImportComponent>(world);
    ASSERT_NE(mapImport, nullptr);
    EXPECT_EQ(mapImport->source.path, "maps/ldtk_levels.ldtk");
    EXPECT_FALSE(mapImport->source.guid.isNull()) << "R143: the map's GUID";
    EXPECT_FALSE(mapImport->linked);
    EXPECT_EQ(levels::levelsOf(scene(), world).size(), 3u);

    struct Expected {
        const char* id;
        const char* name;
        double x, y, w, h;
        int depth;
    };
    for (const Expected& e : {Expected{"lv-start", "Start", 0, -48, 64, 48, 0}, Expected{"lv-cave", "Cave", 64, -48, 48, 48, 0}, Expected{"lv-upper", "Upper", 16, 0, 32, 32, 1}}) {
        const Entity level = made(world, e.id);
        ASSERT_NE(level, NULL_ENTITY) << e.id;
        EXPECT_EQ(scene()->getEntityName(level), e.name);
        const LevelComponent* component = scene()->findComponent<LevelComponent>(level);
        ASSERT_NE(component, nullptr) << e.name;
        expectNear(positionOf(level), e.x / ppu(), e.y / ppu(), e.name);
        EXPECT_NEAR(component->size.x, e.w / ppu(), 1e-4) << e.name;
        EXPECT_NEAR(component->size.y, e.h / ppu(), 1e-4) << e.name;
        EXPECT_EQ(component->depth, e.depth) << e.name;
        const Entity grid = made(world, std::string(e.id) + "#grid16");
        ASSERT_NE(grid, NULL_ENTITY) << e.name;
        EXPECT_EQ(levels::levelOf(scene(), grid), level);
        expectNear(positionOf(grid), 0.0, e.h / ppu(), std::string(e.name) + "'s Grid at its top-left corner");
        EXPECT_NEAR(scene()->getComponent<GridComponent>(grid).cellSize.x, 16.0 / ppu(), 1e-5);
    }
    EXPECT_EQ(made(world, "lv-empty"), NULL_ENTITY) << "a level without layers is reported, not made";

    // R70: the file's numbers in the Values layer, the table in a generated .tilerules
    const Entity terrain = made(world, "lv-start-terrain");
    ASSERT_NE(terrain, NULL_ENTITY);
    const TilemapLayerComponent& values = scene()->getComponent<TilemapLayerComponent>(terrain);
    EXPECT_EQ(values.tileRules.path, "maps/Terrain.tilerules");
    EXPECT_TRUE(values.tileset.path.empty());
    const TileCells& plane = values.cells.read();
    EXPECT_EQ(plane.getTerrainValue(CellCoord{0, -3}), 1);
    EXPECT_EQ(plane.getTerrainValue(CellCoord{1, -2}), 7);
    EXPECT_EQ(plane.getTerrainValue(CellCoord{1, -1}), 2);
    EXPECT_EQ(plane.getTerrainValue(CellCoord{3, -1}), 3);
    EXPECT_EQ(plane.getTerrainValue(CellCoord{2, -1}), 0);
    TileRulesData rules;
    std::vector<TilesetProblem> problems;
    ASSERT_TRUE(tilerules::parse(readText(maps / "Terrain.tilerules"), rules, problems));
    ASSERT_NE(rules.findValue(7), nullptr);
    EXPECT_EQ(rules.findValue(7)->name, "Value7");
    EXPECT_EQ(rules.findValue(1)->group, "Ground");
    // no value collides: no collider (and the report says how to get one)
    EXPECT_EQ(scene()->findComponent<TilemapCollider2DComponent>(terrain), nullptr);
    EXPECT_TRUE(std::any_of(result.report.warnings.begin(), result.report.warnings.end(),
                            [](const std::string& w) { return w.find("Tilemap Collider 2D") != std::string::npos; }));

    // R72: Decor's cells, and its stack, translucent and off-grid tiles baked
    const Entity decor = made(world, "lv-start-decor");
    ASSERT_NE(decor, NULL_ENTITY);
    const TilemapLayerComponent& decorLayer = scene()->getComponent<TilemapLayerComponent>(decor);
    expectNear(positionOf(decor), 4.0 / ppu(), -8.0 / ppu(), "Decor's offset");
    EXPECT_FLOAT_EQ(decorLayer.tint.w, 0.75f);
    EXPECT_EQ(decorLayer.cells.read().get(CellCoord{3, -3}), makeCellValue(5, TILE_FLIP_X | TILE_FLIP_Y));
    EXPECT_EQ(decorLayer.cells.read().get(CellCoord{0, -1}), makeCellValue(1, 0));
    const TileEntries& baked = decorLayer.bakedTiles.read();
    EXPECT_EQ(baked.entryCount(), 3u);
    ASSERT_EQ(baked.at(CellCoord{1, -1}).size(), 1u);
    EXPECT_EQ(baked.at(CellCoord{1, -1})[0].value, makeCellValue(3, 0));
    EXPECT_EQ(baked.at(CellCoord{1, -1})[0].alpha, 128);
    ASSERT_EQ(baked.at(CellCoord{2, -2}).size(), 1u);
    EXPECT_EQ(baked.at(CellCoord{2, -2})[0].offsetX, 4);
    EXPECT_EQ(baked.at(CellCoord{2, -2})[0].offsetY, -4);
    for (const MapImportId& id : mapImport->ids) {
        EXPECT_EQ(scene()->getEntityName(id.entity).find(" (2)"), std::string::npos) << "no overlay layer: " << id.id;
    }
    // R78: the level's background colour and image under it, below its layers
    const Entity background = made(world, "lv-start#background");
    ASSERT_NE(background, NULL_ENTITY);
    EXPECT_EQ(scene()->getComponent<SpriteComponent>(background).width, 64u);
    // the colour and the image are on the Sprites after the first import (a new Sprite has no submesh
    // until its mesh is built)
    const MeshComponent& backgroundMesh = scene()->getComponent<MeshComponent>(background);
    ASSERT_EQ(backgroundMesh.numSubmeshes, 1u);
    EXPECT_NE(backgroundMesh.submeshes[0].material.baseColorFactor, Vector4(1.0f, 1.0f, 1.0f, 1.0f));
    const Entity backgroundImage = made(world, "lv-start#backgroundImage");
    ASSERT_NE(backgroundImage, NULL_ENTITY);
    const MeshComponent& imageMesh = scene()->getComponent<MeshComponent>(backgroundImage);
    ASSERT_EQ(imageMesh.numSubmeshes, 1u);
    EXPECT_EQ(imageMesh.submeshes[0].material.baseColorTexture.getPath(), "maps/art/sky.png");
    EXPECT_EQ(scene()->getComponent<SpriteComponent>(backgroundImage).width, 40u);
    EXPECT_EQ(scene()->getComponent<SpriteComponent>(backgroundImage).height, 26u);

    // one undo takes it all back, the files it wrote too
    ASSERT_TRUE(fs::exists(maps / "Terrain.tilerules"));
    ASSERT_TRUE(fs::exists(maps / "Player.prefab"));
    ASSERT_TRUE(history()->undo());
    EXPECT_FALSE(scene()->isEntityCreated(world));
    EXPECT_FALSE(fs::exists(maps / "Terrain.tilerules"));
    EXPECT_FALSE(fs::exists(maps / "Player.prefab"));
    EXPECT_FALSE(fs::exists(root / "lua" / "Player.lua"));
}

// AC16: R69's layouts: GridVania a Grid World of its cell, the linear ones Horizontal and Vertical;
// two LDtk worlds two Level Worlds under one root
TEST_F(LevelImportApplyTest, EveryWorldLayoutGivesItsLevelWorld) {
    const MapImportResult grid = importMap("ldtk_gridvania.ldtk");
    ASSERT_TRUE(grid.ok);
    const LevelWorldComponent& gridWorld = scene()->getComponent<LevelWorldComponent>(grid.root);
    EXPECT_EQ(gridWorld.layout, LevelLayout::Grid);
    EXPECT_NEAR(gridWorld.cellSize.x, 64.0 / ppu(), 1e-5);
    EXPECT_NEAR(gridWorld.cellSize.y, 48.0 / ppu(), 1e-5);
    EXPECT_EQ(levels::levelsOf(scene(), grid.root).size(), 3u);

    const MapImportResult horizontal = importMap("ldtk_linear_h.ldtk");
    EXPECT_EQ(scene()->getComponent<LevelWorldComponent>(horizontal.root).layout, LevelLayout::Horizontal);
    const MapImportResult vertical = importMap("ldtk_linear_v.ldtk");
    EXPECT_EQ(scene()->getComponent<LevelWorldComponent>(vertical.root).layout, LevelLayout::Vertical);
    ASSERT_EQ(vertical.levels.size(), 3u);
    expectNear(positionOf(vertical.levels[1]), 0.0, -64.0 / ppu(), "the second Level below the first");

    const MapImportResult multi = importMap("ldtk_multiworld.ldtk");
    ASSERT_TRUE(multi.ok);
    EXPECT_EQ(scene()->findComponent<LevelWorldComponent>(multi.root), nullptr) << "two worlds: a GameObject over their Level Worlds";
    EXPECT_NE(scene()->findComponent<MapImportComponent>(multi.root), nullptr);
    const Entity over = made(multi.root, "world-over");
    ASSERT_NE(over, NULL_ENTITY);
    EXPECT_EQ(scene()->getEntityName(over), "Overworld");
    EXPECT_EQ(levels::levelsOf(scene(), over).size(), 2u);
    ASSERT_EQ(multi.report.worlds.size(), 2u);
    EXPECT_EQ(multi.report.worlds[1].layout, "vertical");

    // one level: the Level is the root
    const MapImportResult one = importMap("ldtk_levels.ldtk", [](MapImportOptions& o) { o.level = "Cave"; });
    ASSERT_TRUE(one.ok);
    EXPECT_NE(scene()->findComponent<LevelComponent>(one.root), nullptr);
    EXPECT_NE(scene()->findComponent<MapImportComponent>(one.root), nullptr);
}

// R68: Levels as prefabs: each Level a prefab file and its instance; refused with linked
TEST_F(LevelImportApplyTest, LevelsAsPrefabsAreInstancesOfTheirFiles) {
    MapImportOptions refused = optionsFor("ldtk_levels.ldtk");
    refused.levels = LevelsAs::Prefabs;
    refused.linked = true;
    const MapImportResult no = applyMapImport(planOf("ldtk_levels.ldtk"), refused);
    EXPECT_FALSE(no.ok);
    EXPECT_EQ(no.problem.kind, "invalid_value");
    EXPECT_EQ(no.problem.field, "levels");
    EXPECT_FALSE(no.problem.fix.empty());

    const MapImportResult result = importMap("ldtk_levels.ldtk", [](MapImportOptions& o) { o.levels = LevelsAs::Prefabs; });
    ASSERT_TRUE(result.ok);
    ASSERT_EQ(result.levelPrefabs.size(), 3u);
    for (const std::string& file : result.levelPrefabs) EXPECT_TRUE(fs::exists(root / file)) << file;
    for (Entity level : result.levels) {
        EXPECT_TRUE(project->isPrefabInstanceRoot(sceneId, level)) << scene()->getEntityName(level);
        EXPECT_NE(scene()->findComponent<LevelComponent>(level), nullptr);
    }
}

// AC16, R71: auto_layers rules makes Rule layers of the generated Tile Rules that solve to exactly
// the file's art on the deterministic fixture; baked (the default) keeps the art as baked tiles
TEST_F(LevelImportApplyTest, RuleLayersSolveToTheFilesArt) {
    const ImportPlan plan = planOf("ldtk_rules_exact.ldtk");
    const MapImportResult result = importMap("ldtk_rules_exact.ldtk", [](MapImportOptions& o) { o.autoLayers = MapAutoLayers::Rules; });
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(scene()->getComponent<MapImportComponent>(result.root).autoLayers, MapAutoLayers::Rules);
    int layers = 0;
    size_t solved = 0;
    for (const ImportLevel& level : plan.levels) {
        for (const ImportLevelLayer& layer : level.layers) {
            if (layer.kind != ImportLayerKind::Rules) continue;
            const Entity entity = made(result.root, layer.sourceId);
            ASSERT_NE(entity, NULL_ENTITY) << layer.sourceId;
            const TilemapLayerComponent& rule = scene()->getComponent<TilemapLayerComponent>(entity);
            EXPECT_FALSE(rule.tileRules.path.empty()) << layer.name;
            EXPECT_EQ(rule.ruleLayer, layer.ruleLayer);
            EXPECT_EQ(rule.enabledGroups, layer.enabledGroups);
            EXPECT_EQ(rule.seed, layer.seed);
            EXPECT_TRUE(rule.bakedTiles.read().empty()) << "a Rule layer's art is generated";
            const ImportLevelLayer& valuesLayer = level.layers[static_cast<size_t>(layer.valueSource)];
            ASSERT_EQ(rule.valueSource, made(result.root, valuesLayer.sourceId)) << layer.name;

            // what the scene holds, solved: the asset written, the values written, the layer's wiring
            TileRulesData data;
            std::vector<TilesetProblem> problems;
            ASSERT_TRUE(tilerules::parse(readText(root / "assets" / rule.tileRules.path), data, problems));
            TilesetData tileset;
            ASSERT_TRUE(tileset::parse(readText(root / "assets" / rule.tileset.path), tileset, problems));
            std::vector<uint8_t> opaque(tileset.tiles.size(), 0);
            for (int32_t id : plan.tilesets[static_cast<size_t>(layer.tileset)].opaqueTiles) {
                if (id >= 0 && static_cast<size_t>(id) < opaque.size()) opaque[static_cast<size_t>(id)] = 1;
            }
            tilerules::SolveContext ctx{data, data.findLayer(rule.ruleLayer), tileset};
            ctx.seed = rule.seed;
            ctx.enabledGroups = rule.enabledGroups;
            ctx.opaque = opaque;
            ctx.bounded = true;
            ctx.bounds = CellRect{0, -valuesLayer.height, valuesLayer.width - 1, -1};
            std::vector<TileCellEntry> out;
            ASSERT_TRUE(tilerules::solveEntries(scene()->getComponent<TilemapLayerComponent>(rule.valueSource).cells.read(), ctx, ctx.bounds, out));
            std::map<std::pair<int, int>, std::vector<std::tuple<uint32_t, int, int, int>>> expected, actual;
            for (const ImportBakedTile& t : layer.baked) expected[{t.x, t.y}].emplace_back(t.value, t.offsetX, t.offsetY, t.alpha);
            for (const TileCellEntry& e : out) actual[{e.cell.x, e.cell.y}].emplace_back(e.entry.value, e.entry.offsetX, e.entry.offsetY, e.entry.alpha);
            for (auto& [cell, list] : expected) std::sort(list.begin(), list.end());
            for (auto& [cell, list] : actual) std::sort(list.begin(), list.end());
            EXPECT_EQ(expected, actual) << level.name << "/" << layer.name;
            layers++;
            solved += out.size();
        }
    }
    EXPECT_EQ(layers, 4);
    EXPECT_EQ(solved, 137u + 11u + 167u + 4u);

    // baked: the same layers hold the file's art and no rules
    const MapImportResult baked = importMap("ldtk_rules_exact.ldtk");
    ASSERT_TRUE(baked.ok);
    size_t entries = 0;
    for (const ImportLevel& level : plan.levels) {
        for (const ImportLevelLayer& layer : level.layers) {
            if (layer.kind != ImportLayerKind::Rules) continue;
            const TilemapLayerComponent& art = scene()->getComponent<TilemapLayerComponent>(made(baked.root, layer.sourceId));
            EXPECT_TRUE(art.tileRules.path.empty());
            EXPECT_EQ(art.valueSource, NULL_ENTITY);
            EXPECT_EQ(art.bakedTiles.read().entryCount(), layer.baked.size()) << layer.name;
            entries += art.bakedTiles.read().entryCount();
        }
    }
    EXPECT_EQ(entries, 137u + 11u + 167u + 4u);
}

// AC17: each entity a prefab instance under its Object Layer at its pivot, every field type a
// script property of the instance (per-property overrides), references across levels by iid,
// size as scale for resizable entities, level fields on the generated level script
TEST_F(LevelImportApplyTest, ObjectsCarryEveryFieldTypeAndReferencesAcrossLevels) {
    const MapImportResult result = importMap("ldtk_levels.ldtk");
    ASSERT_TRUE(result.ok);
    const Entity world = result.root;
    const Entity player = made(world, "ent-player");
    const Entity doorA = made(world, "ent-door-a");
    const Entity doorB = made(world, "ent-door-b");
    ASSERT_NE(player, NULL_ENTITY);
    ASSERT_NE(doorA, NULL_ENTITY);
    ASSERT_NE(doorB, NULL_ENTITY);
    EXPECT_EQ(prefabOf(player), "assets/maps/Player.prefab");
    EXPECT_EQ(prefabOf(doorB), "assets/maps/Door.prefab");
    objectplacement::LayerInfo info;
    ASSERT_TRUE(objectplacement::layerInfo(scene(), made(world, "lv-start-objects"), info));
    EXPECT_EQ(levels::levelOf(scene(), player), made(world, "lv-start"));
    EXPECT_EQ(levels::levelOf(scene(), doorB), made(world, "lv-cave"));
    // the pivot, free pixels (no snap)
    expectNear(positionOf(player), 24.0 / ppu(), -40.0 / ppu(), "the Player at its pivot");
    expectNear(positionOf(doorA), 0.0, -16.0 / ppu(), "Door A at its pivot");
    // Cave's door is 48 x 32 of a 32 x 16 definition
    expectNear(scaleOf(doorB), 1.5, 2.0, "size as scale");
    expectNear(scaleOf(doorA), 1.0, 1.0, "the definition's size");

    EXPECT_EQ(valueOf<int>(player, "life"), 7);
    EXPECT_FLOAT_EQ(valueOf<float>(player, "speed"), 1.5f);
    EXPECT_FALSE(valueOf<bool>(player, "alive"));
    EXPECT_EQ(valueOf<std::string>(player, "title"), "Bob");
    EXPECT_EQ(valueOf<std::string>(player, "notes"), "line one\nline two");
    const Vector4 tint = valueOf<Vector4>(player, "tint");
    EXPECT_NEAR(tint.x, 1.0, 1e-5);
    EXPECT_NEAR(tint.y, 0x88 / 255.0, 1e-5);
    EXPECT_EQ(valueOf<std::string>(player, "kind"), "Shield");
    EXPECT_EQ(valueOf<std::string>(player, "script"), "scripts/bob.lua");
    const Vector2 target = valueOf<Vector2>(player, "target");
    EXPECT_NEAR(target.x, 32.0 / ppu(), 1e-5);
    EXPECT_NEAR(target.y, 32.0 / ppu(), 1e-5);
    EXPECT_NEAR(valueOf<float>(player, "reach"), 24.0, 1e-5);
    // R76: across levels by iid
    EXPECT_EQ(valueOf<EntityReference>(player, "friend").entity, doorB);
    const std::vector<ScriptPropertyElement> path = listOf(player, "path");
    ASSERT_EQ(path.size(), 2u);
    EXPECT_NEAR(elementAt<Vector2>(path, 0, "path").x, -16.0 / ppu(), 1e-5);
    EXPECT_NEAR(elementAt<Vector2>(path, 1, "path").y, 16.0 / ppu(), 1e-5);
    const std::vector<ScriptPropertyElement> loot = listOf(player, "loot");
    ASSERT_EQ(loot.size(), 2u) << "the null element is left out";
    EXPECT_EQ(elementAt<std::string>(loot, 1, "loot"), "Shield");
    EXPECT_TRUE(reported(result, "field", "Start/Player.loot"));
    EXPECT_EQ(elementAt<int>(listOf(player, "scores"), 2, "scores"), 3);
    const std::vector<ScriptPropertyElement> links = listOf(player, "links");
    ASSERT_EQ(links.size(), 2u);
    EXPECT_EQ(elementAt<EntityReference>(links, 0, "links").entity, doorA);
    EXPECT_EQ(elementAt<EntityReference>(links, 1, "links").entity, NULL_ENTITY);
    EXPECT_NEAR(elementAt<Vector4>(listOf(player, "palette"), 1, "palette").z, 1.0, 1e-5);
    EXPECT_EQ(elementAt<std::string>(listOf(player, "lines"), 1, "lines"), "b\nc");
    // per-property overrides (R47): the instance overrides the fields the file set
    const std::set<std::string> overridden = project->getOverriddenProperties(sceneId, player, ComponentType::ScriptComponent);
    EXPECT_TRUE(std::any_of(overridden.begin(), overridden.end(), [](const std::string& p) { return p.find(".life") != std::string::npos; }));
    // the plan's reports stay: the Tile field and the reference out of the import
    EXPECT_TRUE(reported(result, "field", "Start/Player.icon"));
    EXPECT_TRUE(reported(result, "reference", "Cave/Door.next"));

    // R78: the level fields on the generated level script
    const Entity start = made(world, "lv-start");
    EXPECT_EQ(valueOf<std::string>(start, "music"), "audio/start.ogg");
    EXPECT_EQ(valueOf<int>(start, "difficulty"), 2);
    const Vector2 spawn = valueOf<Vector2>(start, "spawn");
    EXPECT_NEAR(spawn.x, 24.0 / ppu(), 1e-5);
    EXPECT_NEAR(spawn.y, 8.0 / ppu(), 1e-5);
    EXPECT_EQ(valueOf<EntityReference>(start, "boss").entity, doorB);
    EXPECT_EQ(valueOf<int>(made(world, "lv-cave"), "difficulty"), 5);
}

// AC17: R74's generated files, byte for byte; the placement blocks; enums written once
TEST_F(LevelImportApplyTest, GeneratedScriptsEnumsAndPlacementMatchTheGolden) {
    const MapImportResult result = importMap("ldtk_levels.ldtk");
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(readText(root / "lua" / "Player.lua"),
              "-- Player: an LDtk entity, generated by a map import. Yours to edit: an import never writes over it.\n"
              "local Player = {\n"
              "    properties = {\n"
              "        {name = \"life\", type = \"int\", default = 3, min = 1, max = 10, gizmo = \"label\", tooltip = \"Hit points\"},\n"
              "        {name = \"speed\", type = \"float\", default = 2.5, gizmo = \"radius\", unit = \"cells\"},\n"
              "        {name = \"alive\", type = \"bool\", default = true, gizmo = \"label\"},\n"
              "        {name = \"title\", type = \"string\", default = \"Hero\"},\n"
              "        {name = \"notes\", type = \"string\", multiline = true},\n"
              "        {name = \"tint\", type = \"color4\", default = {0.06667, 0.6667, 0.2, 1}, gizmo = \"tint\"},\n"
              "        {name = \"kind\", type = \"enum\", enum = \"ItemType\", default = \"Sword\", gizmo = \"label\"},\n"
              "        {name = \"script\", type = \"string\"},\n"
              "        {name = \"target\", type = \"vec2\"},\n"
              "        {name = \"friend\", type = \"entity\", required = true, gizmo = \"link\"},\n"
              "        {name = \"path\", type = \"list\", of = \"vec2\", gizmo = \"path\"},\n"
              "        {name = \"loop\", type = \"list\", of = \"vec2\", gizmo = \"loop\"},\n"
              "        {name = \"loot\", type = \"list\", of = \"enum\", enum = \"ItemType\"},\n"
              "        {name = \"scores\", type = \"list\", of = \"int\"},\n"
              "        {name = \"links\", type = \"list\", of = \"entity\", gizmo = \"link\"},\n"
              "        {name = \"palette\", type = \"list\", of = \"color4\"},\n"
              "        {name = \"lines\", type = \"list\", of = \"string\"},\n"
              "        {name = \"mood\", type = \"enum\", enum = \"Mood\"},\n"
              "        {name = \"reach\", type = \"float\", gizmo = \"radius\"},\n"
              "    },\n"
              "}\n"
              "\n"
              "return Player\n");
    EXPECT_EQ(readText(root / "lua" / "Door.lua"),
              "-- Door: an LDtk entity, generated by a map import. Yours to edit: an import never writes over it.\n"
              "local Door = {\n"
              "    properties = {\n"
              "        {name = \"next\", type = \"entity\", gizmo = \"link\"},\n"
              "        {name = \"locked\", type = \"bool\"},\n"
              "        {name = \"count\", type = \"int\"},\n"
              "    },\n"
              "}\n"
              "\n"
              "return Door\n");
    EXPECT_EQ(readText(root / "lua" / "ldtk_levelsLevel.lua"),
              "-- ldtk_levelsLevel: the levels of an LDtk project, generated by a map import. Yours to edit: an import never writes over it.\n"
              "local ldtk_levelsLevel = {\n"
              "    properties = {\n"
              "        {name = \"music\", type = \"string\"},\n"
              "        {name = \"difficulty\", type = \"int\"},\n"
              "        {name = \"spawn\", type = \"vec2\"},\n"
              "        {name = \"boss\", type = \"entity\"},\n"
              "    },\n"
              "}\n"
              "\n"
              "return ldtk_levelsLevel\n");
    const std::string itemType = "---@enum\n"
                                 "-- ItemType: an LDtk enum, generated by a map import (written again when its values change).\n"
                                 "return {\n"
                                 "    {name = \"Sword\", color = \"#ff0000\"},\n"
                                 "    {name = \"Shield\", color = \"#00ff00\"},\n"
                                 "}\n";
    EXPECT_EQ(readText(root / "lua" / "enums" / "ItemType.lua"), itemType);
    EXPECT_TRUE(fs::exists(root / "lua" / "enums" / "Mood.lua"));

    // each generated script reads back with every property it declares (R43 to R45: the attributes valid)
    for (const auto& [file, count] : std::vector<std::pair<const char*, size_t>>{{"Player.lua", 19u}, {"Door.lua", 3u}, {"ldtk_levelsLevel.lua", 4u}}) {
        ScriptEntry entry;
        entry.type = ScriptType::LUA;
        entry.className = fs::path(file).stem().string();
        const ProjectUtils::LuaPropertiesResult read = ProjectUtils::readLuaScriptProperties(entry, readText(root / "lua" / file), file);
        EXPECT_EQ(read.status, ProjectUtils::LuaPropertiesResult::Ok) << file << ": " << read.message;
        EXPECT_EQ(entry.properties.size(), count) << file << ": " << read.message;
    }

    // the prefab: its root runs the script; its placement block from the definition
    const ScriptComponent* scripts = nullptr;
    if (Prefab* asset = project->loadPrefabAsset("assets/maps/Player.prefab")) scripts = asset->registry->findComponent<ScriptComponent>(asset->root);
    ASSERT_NE(scripts, nullptr);
    ASSERT_EQ(scripts->scripts.size(), 1u);
    EXPECT_EQ(scripts->scripts[0].className, "Player");
    const std::optional<PrefabPlacement> player = objectplacement::ownPlacementOf(project, "assets/maps/Player.prefab");
    ASSERT_TRUE(player.has_value());
    EXPECT_EQ(player->maxPerLevel, 1);
    EXPECT_EQ(player->limit, PlacementLimit::MoveExisting);
    EXPECT_EQ(player->chain, "friend");
    EXPECT_NEAR(player->color.x, 0xb8 / 255.0, 1e-5);
    const std::optional<PrefabPlacement> door = objectplacement::ownPlacementOf(project, "assets/maps/Door.prefab");
    ASSERT_TRUE(door.has_value());
    EXPECT_EQ(door->maxPerLevel, 2);
    EXPECT_EQ(door->limit, PlacementLimit::Prevent);
    EXPECT_TRUE(std::any_of(result.report.warnings.begin(), result.report.warnings.end(),
                            [](const std::string& w) { return w.find("per world") != std::string::npos; }));

    // R77: written once: a second import leaves the module alone; changed values write it again
    const fs::file_time_type written = fs::last_write_time(root / "lua" / "enums" / "ItemType.lua");
    const MapImportResult again = importMap("ldtk_levels.ldtk");
    ASSERT_TRUE(again.ok);
    EXPECT_EQ(fs::last_write_time(root / "lua" / "enums" / "ItemType.lua").time_since_epoch().count(), written.time_since_epoch().count());
    for (const MapImportReport::File& f : again.report.files) {
        if (f.kind == "enum" || f.kind == "script") {
            EXPECT_EQ(f.action, "keep") << f.path;
        }
    }
    Json map = Json::parse(readText(maps / "ldtk_levels.ldtk"));
    map["defs"]["enums"][0]["values"].push_back({{"id", "Bow"}, {"tileRect", nullptr}, {"color", 255}});
    writeText(maps / "ldtk_levels.ldtk", map.dump());
    ASSERT_TRUE(importMap("ldtk_levels.ldtk").ok);
    EXPECT_NE(readText(root / "lua" / "enums" / "ItemType.lua").find("Bow"), std::string::npos) << "rewritten: its values changed";
    // a script the user owns now is never written over
    EXPECT_NE(readText(root / "lua" / "Player.lua").find("Yours to edit"), std::string::npos);
}

// AC17, R74: the call's map first, then a project prefab named like the identifier, then a
// generated one; an existing script of the generated name is used, never written over; the
// mapping is stored in the map's .meta and reused
TEST_F(LevelImportApplyTest, PrefabMappingFollowsItsThreeSteps) {
    writeText(root / "lua" / "Guard.lua", "return { properties = { { name = 'life', type = 'int', default = 1 }, { name = 'mood', type = 'string' } } }\n");
    writeText(root / "lua" / "DoorLogic.lua", "return { properties = { { name = 'locked', type = 'bool' } } }\n");
    const std::string ownScript = "return { properties = { { name = 'speed', type = 'float' } } }\n";
    const fs::path guard = makePrefab("Guard", "Guard.lua");
    const fs::path door = makePrefab("Door", "DoorLogic.lua");
    writeText(root / "lua" / "Player.lua", ownScript);

    MapImportResult result = importMap("ldtk_levels.ldtk", [&](MapImportOptions& o) { o.prefabs["Player"] = guard.generic_string(); });
    ASSERT_TRUE(result.ok);
    std::map<std::string, PrefabChoice> choices;
    for (const PrefabChoice& c : result.report.prefabs) choices[c.identifier] = c;
    EXPECT_EQ(choices["Player"].from, "call");
    EXPECT_EQ(choices["Door"].from, "project");
    EXPECT_EQ(choices["Door"].prefab, door.generic_string());
    const Entity player = made(result.root, "ent-player");
    EXPECT_EQ(prefabOf(player), guard.generic_string());
    EXPECT_EQ(valueOf<int>(player, "life"), 7);
    // R75: a field without a property of its name, and one whose type does not convert, are reported
    EXPECT_TRUE(reported(result, "field", "Start/Player.speed"));
    EXPECT_EQ(valueOf<bool>(made(result.root, "ent-door-a"), "locked"), true);
    EXPECT_EQ(readText(root / "lua" / "Player.lua"), ownScript) << "never written over";

    // R143: the mapping is the .meta's, and the next import uses it
    const MapImportMeta meta = readImportMeta(project, maps / "ldtk_levels.ldtk");
    ASSERT_TRUE(meta.found);
    EXPECT_EQ(meta.prefabs.at("Player"), guard.generic_string());
    EXPECT_NE(std::find(meta.fields.at("Player").begin(), meta.fields.at("Player").end(), "life"), meta.fields.at("Player").end());
    const MapImportResult second = importMap("ldtk_levels.ldtk");
    for (const PrefabChoice& c : second.report.prefabs) {
        if (c.identifier == "Player") {
            EXPECT_EQ(c.from, "meta");
        }
    }

    // the third step: no map, no prefab of that name: generated, with the project's Player.lua
    fs::remove(root / "assets" / "maps" / "ldtk_levels.ldtk.meta");
    MapImportOptions options = optionsFor("ldtk_levels.ldtk");
    const MapImportReport preview = previewMapImport(planOf("ldtk_levels.ldtk"), options);
    for (const PrefabChoice& c : preview.prefabs) {
        if (c.identifier != "Player") continue;
        EXPECT_EQ(c.from, "generated");
        EXPECT_TRUE(c.scriptExists);
        EXPECT_EQ(c.script, "Player.lua");
    }
    // a prefab the map names that does not exist is refused before anything is written
    options.prefabs["Door"] = "prefabs/Missing.prefab";
    ImportProblem problem;
    previewMapImport(planOf("ldtk_levels.ldtk"), options, &problem);
    EXPECT_EQ(problem.kind, "unknown_prefab");
    EXPECT_EQ(problem.field, "prefabs.Door");
}

// AC18 (R79): a Tiled map keeps S50's Grid and gains its Object Layers: classes to prefabs,
// properties to fields, references by object id; shapes without a class are reported
TEST_F(LevelImportApplyTest, TiledObjectLayersBecomeObjectLayers) {
    const MapImportResult result = importMap("objects.tmj");
    ASSERT_TRUE(result.ok);
    ASSERT_NE(scene()->findComponent<GridComponent>(result.root), nullptr) << "the root is S50's Grid";
    EXPECT_NE(scene()->findComponent<MapImportComponent>(result.root), nullptr);
    EXPECT_TRUE(scene()->getComponent<GridComponent>(result.root).importSource.path.empty()) << "no S50 link: the Map Import holds it";
    const Entity actors = made(result.root, "objects:2");
    ASSERT_NE(actors, NULL_ENTITY);
    EXPECT_NE(scene()->findComponent<ObjectLayerComponent>(actors), nullptr);
    EXPECT_EQ(scene()->getEntityName(actors), "Actors");
    expectNear(positionOf(actors), 8.0 / ppu(), -4.0 / ppu(), "the layer's offset, y up");
    const Entity hero = made(result.root, "object:1");
    const Entity gate = made(result.root, "object:2");
    ASSERT_NE(hero, NULL_ENTITY);
    ASSERT_NE(gate, NULL_ENTITY);
    EXPECT_EQ(scene()->getEntityName(hero), "Hero");
    EXPECT_EQ(prefabOf(hero), "assets/maps/Player.prefab");
    // Tiled's y runs down from the map's top (3 rows of 16 px)
    expectNear(positionOf(hero), 16.0 / ppu(), 16.0 / ppu(), "Hero's corner, y up");
    EXPECT_FLOAT_EQ(valueOf<float>(hero, "speed"), 2.5f);
    EXPECT_EQ(valueOf<int>(hero, "lives"), 3);
    EXPECT_TRUE(valueOf<bool>(hero, "alive"));
    EXPECT_EQ(valueOf<std::string>(hero, "title"), "Bob");
    EXPECT_EQ(valueOf<std::string>(hero, "script"), "scripts/hero.lua");
    EXPECT_EQ(valueOf<EntityReference>(hero, "target").entity, gate);
    EXPECT_EQ(valueOf<EntityReference>(hero, "nothing").entity, NULL_ENTITY);
    EXPECT_NE(made(result.root, "object:6"), NULL_ENTITY) << "a point with a class";
    EXPECT_NE(made(result.root, "object:7"), NULL_ENTITY) << "a tile object with a class";
    EXPECT_TRUE(reported(result, "shape", "Actors/#3"));
    EXPECT_TRUE(reported(result, "shape", "Actors/Label"));
    EXPECT_TRUE(reported(result, "reference", "Actors/Zone.target"));
    EXPECT_TRUE(reported(result, "field", "Actors/Hero.stats"));
}

// R80, D12: a linked re-import matches by source id: it moves and renames what the file moved and
// renamed, rewrites the fields it owns, creates and removes, and keeps the user's components; an
// unchanged file adds no undo step
TEST_F(LevelImportApplyTest, LinkedReimportMatchesBySourceId) {
    const MapImportResult first = importMap("ldtk_levels.ldtk", [](MapImportOptions& o) { o.linked = true; });
    ASSERT_TRUE(first.ok);
    const Entity world = first.root;
    const Entity decor = made(world, "lv-start-decor");
    const Entity player = made(world, "ent-player");
    const Entity doorA = made(world, "ent-door-a");
    ASSERT_TRUE(history()->addCommandNoMerge(new AddComponentCmd(project, sceneId, decor, ComponentType::TilemapCollider2DComponent)));
    EXPECT_TRUE(linkedCells(scene(), decor));
    EXPECT_TRUE(fileOwned(project, sceneProject(), player, ComponentType::Transform, "position"));
    EXPECT_TRUE(fileOwned(project, sceneProject(), player, ComponentType::ScriptComponent, "scripts[0].life"));
    EXPECT_TRUE(fileOwned(project, sceneProject(), made(world, "lv-start"), ComponentType::LevelComponent, "size"));
    EXPECT_FALSE(fileOwned(project, sceneProject(), decor, ComponentType::Transform, "position"));

    // nothing changed: no step
    const size_t before = history()->position();
    MapImportResult same = reimportMapImport(project, sceneId, world);
    ASSERT_TRUE(same.ok) << same.problem.message;
    EXPECT_FALSE(same.changed);
    EXPECT_EQ(history()->position(), before);

    Json map = Json::parse(readText(maps / "ldtk_levels.ldtk"));
    for (Json& level : map["levels"]) {
        if (level["iid"] == "lv-start") {
            level["identifier"] = "Begin";
            level["worldX"] = 16;
            for (Json& layer : level["layerInstances"]) {
                if (layer["iid"] == "lv-start-decor") layer["__identifier"] = "Detail";
                if (layer["iid"] != "lv-start-objects") continue;
                Json kept = Json::array();
                for (Json& entity : layer["entityInstances"]) {
                    if (entity["iid"] == "ent-door-a") continue;
                    if (entity["iid"] == "ent-player") {
                        entity["px"] = Json::array({40, 40});
                        for (Json& field : entity["fieldInstances"]) {
                            if (field["__identifier"] == "life") field["__value"] = 9;
                        }
                    }
                    kept.push_back(entity);
                }
                layer["entityInstances"] = kept;
            }
        }
    }
    writeText(maps / "ldtk_levels.ldtk", map.dump());
    const MapImportResult again = reimportMapImport(project, sceneId, world);
    ASSERT_TRUE(again.ok) << again.problem.message;
    EXPECT_TRUE(again.changed);
    EXPECT_EQ(history()->position(), before + 1) << "one undo step";
    const Entity start = made(world, "lv-start");
    EXPECT_EQ(scene()->getEntityName(start), "Begin");
    expectNear(positionOf(start), 16.0 / ppu(), -48.0 / ppu(), "moved");
    EXPECT_EQ(made(world, "lv-start-decor"), decor) << "the same GameObject";
    EXPECT_EQ(scene()->getEntityName(decor), "Detail");
    EXPECT_NE(scene()->findComponent<TilemapCollider2DComponent>(decor), nullptr) << "the user's component stays";
    EXPECT_EQ(made(world, "ent-player"), player);
    EXPECT_EQ(valueOf<int>(player, "life"), 9);
    EXPECT_EQ(made(world, "ent-door-a"), NULL_ENTITY);
    EXPECT_FALSE(scene()->isEntityCreated(doorA));
    EXPECT_EQ(again.removed.size(), 1u);

    ASSERT_TRUE(history()->undo());
    EXPECT_EQ(scene()->getEntityName(start), "Start");
    EXPECT_EQ(valueOf<int>(player, "life"), 7);
    EXPECT_NE(made(world, "ent-door-a"), NULL_ENTITY);
}

// §9: a copy of an import root is no import: its Map Import component goes
TEST_F(LevelImportApplyTest, ACopyOfAnImportRootIsUnlinked) {
    const MapImportResult result = importMap("objects.tmj", [](MapImportOptions& o) { o.linked = true; });
    ASSERT_TRUE(result.ok);
    auto* duplicate = new DuplicateEntityCmd(project, sceneId, {result.root});
    ASSERT_TRUE(history()->addCommandNoMerge(duplicate));
    ASSERT_EQ(duplicate->getCreatedRoots().size(), 1u);
    const Entity copy = duplicate->getCreatedRoots().front();
    EXPECT_EQ(scene()->findComponent<MapImportComponent>(copy), nullptr);
    EXPECT_NE(scene()->findComponent<MapImportComponent>(result.root), nullptr);
}

// R81, R141: an S50 import keeps S50's mapping until Upgrade Import converts it in one undo step
TEST_F(LevelImportApplyTest, AnEarlierImportUpgradesInOneStep) {
    ImportTarget target;
    target.project = project;
    target.sceneId = sceneId;
    target.mapFile = maps / "objects.tmj";
    target.linked = true;
    const ImportResult earlier = apply(planOf("objects.tmj"), target);
    ASSERT_TRUE(earlier.ok) << earlier.problem.message;
    const Entity grid = earlier.grids.front();
    EXPECT_TRUE(isEarlierImport(scene(), grid));
    const Entity ground = earlier.layers.front();

    const size_t before = history()->position();
    const MapImportResult upgraded = upgradeImport(project, sceneId, grid);
    ASSERT_TRUE(upgraded.ok) << upgraded.problem.message;
    EXPECT_EQ(history()->position(), before + 1);
    EXPECT_FALSE(isEarlierImport(scene(), grid));
    const MapImportComponent* mapImport = scene()->findComponent<MapImportComponent>(grid);
    ASSERT_NE(mapImport, nullptr);
    EXPECT_TRUE(mapImport->linked);
    EXPECT_EQ(made(grid, "layer:1"), ground) << "the layer the earlier import made, matched by name";
    EXPECT_NE(made(grid, "object:1"), NULL_ENTITY) << "the objects S50 skipped";

    ASSERT_TRUE(history()->undo());
    EXPECT_TRUE(isEarlierImport(scene(), grid));
    EXPECT_EQ(scene()->findComponent<MapImportComponent>(grid), nullptr);
}

}
