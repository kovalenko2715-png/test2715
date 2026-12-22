// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Values layers and Rule layers in a scene (docs/specs/S106-level-design.md AC1: R1-R5, R8, R134;
// and R9, R26, R36, R37, R40, R42, R88 at the runtime's layer): values written and read through the
// terrain plane with a Tile Rules table; two Rule layers reading one Values layer, a reader under
// another Grid refused; tile and terrain writes refused on a Values layer; bounds (a real Level's,
// and an injected rectangle's) that clip and count writes, and values left outside a shrunken rectangle stored but read by no rule, collider or
// NavGrid until it grows back; a Values layer without a tileset reporting its chunks to its
// collider; tileRules refused on a layer with terrain; the R9 warning and R88's one solve per frame;
// generated and baked entries drawn in order with their offsets and alpha, hidden by a painted cell.
// No GPU: the chunk builder's instances are read on the CPU.

#include "Engine.h"
#include "Input.h"
#include "LogCapture.h"
#include "Scene.h"
#include "component/GridComponent.h"
#include "component/LevelComponent.h"
#include "component/NavGridComponent.h"
#include "component/Rigidbody2DComponent.h"
#include "component/TilemapCollider2DComponent.h"
#include "component/TilemapLayerComponent.h"
#include "component/Transform.h"
#include "object/navigation/NavGrid.h"
#include "object/tilemap/TilemapLayer.h"
#include "render/sprite/SpriteInstanceBatch.h"
#include "subsystem/RenderSystem.h"
#include "subsystem/TilemapColliders.h"
#include "subsystem/TilemapSystem.h"
#include "subsystem/TilemapValues.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TilemapChunkBuilder.h"
#include "tilemap/TilesetPool.h"
#include "../ecs/EcsTestUtil.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace TileValuesTest_cpp {

using namespace jasperengine;

namespace {

    constexpr float VALUES_DT = 1.0f / 60.0f;
    constexpr int VALUES_CELL = 16;
    const char* const VALUES_RULES = "tile-values-test.tilerules";
    const char* const VALUES_TILESET = "tile-values-test.tileset";

    // values: 1 Solid (solid), 2 Water (sensor, nav area 3), 3 Platform (one way up); rule layers
    // "Walls" (a Solid cell gets tile 0) and "Shadows" (a Solid cell with an empty cell above gets
    // tile 1)
    std::shared_ptr<TileRulesData> valuesRules() {
        auto data = std::make_shared<TileRulesData>();
        data->name = "Values";
        TileValueDef* solid = data->addValue("Solid");
        solid->collision = TileValueCollision::Solid;
        TileValueDef* water = data->addValue("Water");
        water->collision = TileValueCollision::Sensor;
        water->navArea = 3;
        TileValueDef* platform = data->addValue("Platform");
        platform->collision = TileValueCollision::OneWay;
        for (const char* name : {"Walls", "Shadows"}) {
            TileRuleLayer layer;
            layer.name = name;
            TileRuleGroup group;
            group.name = "Main";
            layer.groups.push_back(group);
            data->layers.push_back(layer);
        }
        TileRule* wall = data->addRule(0, 0, 0x1234u);
        wall->pattern.cells[0] = TilePatternCell{TilePatternKind::Value, 1, ""};
        wall->tiles.push_back(TileRuleTile{TileRef{0, ""}, 1.0f});
        TileRule* shadow = data->addRule(1, 0, 0x5678u);
        shadow->pattern.side = 3;
        shadow->pattern.cells.assign(9, TilePatternCell{});
        shadow->pattern.cells[1] = TilePatternCell{TilePatternKind::Empty, 0, ""};
        shadow->pattern.cells[4] = TilePatternCell{TilePatternKind::Value, 1, ""};
        shadow->tiles.push_back(TileRuleTile{TileRef{1, ""}, 1.0f});
        return data;
    }

    std::shared_ptr<TilesetData> valuesTileset() {
        auto data = std::make_shared<TilesetData>();
        data->tileWidth = VALUES_CELL;
        data->tileHeight = VALUES_CELL;
        TilesetSource source;
        source.id = 0;
        data->sources.push_back(source);
        for (int i = 0; i < 4; i++) data->addTile(0, i, 0);
        return data;
    }

    // the bounds the R4 tests inject in place of the Level lookup
    TileLayerBounds g_valuesBounds;

    class TileValues : public ::testing::Test {
    protected:
        std::unique_ptr<Scene> scene;
        TilemapSystem* tilemaps = nullptr;
        Entity grid = NULL_ENTITY;
        std::unique_ptr<TilemapLayer> values;
        float updateTime = 0.0f;

        void SetUp() override {
            updateTime = Engine::getUpdateTime();
            Engine::setUpdateTime(VALUES_DT);
            TileRulesPool::set(VALUES_RULES, valuesRules());
            TilesetPool::set(VALUES_TILESET, valuesTileset());
            g_valuesBounds = TileLayerBounds();
            scene = std::make_unique<Scene>();
            test::disableSubSystems(*scene);
            scene->getScheduler().setEnabled("PhysicsSystem", true);
            scene->getScheduler().setEnabled("NavigationSystem", true);
            tilemaps = scene->getSystem<TilemapSystem>().get();
            grid = makeGrid();
            values = std::make_unique<TilemapLayer>(scene.get());
            scene->addEntityChild(grid, values->getEntity(), false);
            TilemapLayerComponent& component = values->getComponent<TilemapLayerComponent>();
            component.tileRules = AssetRef(VALUES_RULES);
            component.chunkSize = 8;
        }

        void TearDown() override {
            tilemapvalues::setBoundsProvider(nullptr);
            values.reset();
            scene.reset();
            TileRulesPool::invalidate(VALUES_RULES);
            TilesetPool::invalidate(VALUES_TILESET);
            Engine::setUpdateTime(updateTime);
        }

        Entity makeGrid() {
            const Entity entity = test::makeTransformEntity(*scene);
            GridComponent cells;
            cells.cellSize = Vector2((float)VALUES_CELL, (float)VALUES_CELL);
            scene->addComponent<GridComponent>(entity, cells);
            return entity;
        }

        std::unique_ptr<TilemapLayer> ruleLayer(const char* name, Entity parent) {
            auto layer = std::make_unique<TilemapLayer>(scene.get());
            scene->addEntityChild(parent, layer->getEntity(), false);
            TilemapLayerComponent& component = layer->getComponent<TilemapLayerComponent>();
            component.tileset = AssetRef(VALUES_TILESET);
            component.tileRules = AssetRef(VALUES_RULES);
            component.ruleLayer = name;
            component.valueSource = values->getEntity();
            component.chunkSize = 8;
            return layer;
        }

        void addCollider() {
            Rigidbody2DComponent body;
            body.type = BodyType::STATIC;
            scene->addComponent<Rigidbody2DComponent>(values->getEntity(), body);
            TilemapCollider2DComponent collider;
            collider.source = TileColliderSource::Values;
            scene->addComponent<TilemapCollider2DComponent>(values->getEntity(), collider);
        }

        void resolveTransforms() {
            auto transforms = scene->getComponentArray<Transform>();
            for (size_t i = 0; i < transforms->size(); i++) {
                Transform& transform = transforms->getComponentFromIndex(i);
                if (transform.needUpdate) scene->getSystem<RenderSystem>()->updateTransform(transform, transforms->getEntity(i));
            }
        }

        void frame(int count = 1) {
            for (int i = 0; i < count; i++) {
                resolveTransforms();
                tilemaps->update(VALUES_DT);
                Input::beginFixedStep();
                scene->fixedUpdate(VALUES_DT);
                Input::endFixedStep();
            }
        }

        static std::vector<TileEntry> entriesAt(const TilemapLayer& layer, int x, int y) {
            return layer.getGeneratedTiles(x, y);
        }

        static int tileAt(const TilemapLayer& layer, int x, int y) {
            const std::vector<TileEntry> entries = layer.getGeneratedTiles(x, y);
            return entries.empty() ? NO_TILE : cellValueTile(entries.front().value);
        }

        // the right edge of the Values collider's shapes, in pixels (-1: none)
        double colliderRight() {
            const TilemapCollider2DComponent& collider = values->getComponent<TilemapCollider2DComponent>();
            double right = -1.0;
            if (!collider.state) return right;
            for (const auto& [coord, chunk] : collider.state->built) {
                for (const auto* list : {&chunk.loops, &chunk.chains, &chunk.oneWay})
                    for (const TileColliderChain& chain : *list)
                        for (const TilePoint& point : chain.points) right = std::max(right, point.x);
                for (const TileColliderPolygon& polygon : chunk.sensors)
                    for (const TilePoint& point : polygon.points) right = std::max(right, point.x);
            }
            return right;
        }
    };

}

// R1, R2, R5: values by number and name through the plane, with the table's names; 0 erases; a
// number or name the table lacks is unknown_value; the cells holding a value, the used rect
TEST_F(TileValues, ValuesReadAndWriteThroughThePlaneWithATable) {
    std::string error;
    EXPECT_TRUE(values->isValuesLayer());
    EXPECT_FALSE(values->isRuleLayer());
    ASSERT_TRUE(values->setValue(4, -2, 1, error)) << error;
    EXPECT_EQ(values->getValue(4, -2), 1);
    EXPECT_EQ(values->readCells().getTerrainValue(CellCoord{4, -2}), 1) << "D1: the value lives in the terrain plane";
    EXPECT_EQ(values->readCells().getTile(CellCoord{4, -2}), NO_TILE) << "a value is no tile";
    EXPECT_EQ(values->findValue("Water"), 2);
    EXPECT_EQ(values->findValue("Lava"), 0);
    EXPECT_EQ(values->getValueName(3), "Platform");
    EXPECT_EQ(values->getValueName(9), "");
    const TileValueTableRef table = values->getValueTable();
    ASSERT_TRUE(table.known());
    ASSERT_EQ(table.values->size(), 3u);
    EXPECT_EQ((*table.values)[1].navArea, 3);

    TileValueWrite written;
    ASSERT_TRUE(values->fillValue(0, 0, 9, 3, values->findValue("Water"), error, &written)) << error;
    EXPECT_EQ(written.written, 40u);
    EXPECT_EQ(written.clipped, 0u) << "R4: no Level, nothing clipped";
    std::vector<CellCoord> cells;
    ASSERT_TRUE(values->findValueCells(CellRect{0, 0, 4, 0}, 2, cells));
    EXPECT_EQ(cells.size(), 5u);
    const CellRect used = values->getValueUsedRect();
    EXPECT_EQ(used, (CellRect{0, -2, 9, 3}));

    EXPECT_FALSE(values->setValue(1, 1, 7, error)) << "7 is not a value of the table";
    EXPECT_NE(error.find("unknown_value"), std::string::npos) << error;
    EXPECT_EQ(values->getValue(1, 1), 2) << "a refused write writes nothing";
    std::string nameError;
    EXPECT_EQ(tilemapvalues::valueByName(table, "Lava", nameError), 0);
    EXPECT_NE(nameError.find("unknown_value"), std::string::npos) << nameError;
    EXPECT_NE(nameError.find("Solid, Water, Platform"), std::string::npos) << "the error lists the values: " << nameError;
    EXPECT_FALSE(values->fillValue(0, 0, 2000, 2000, 1, error)) << "R79's region limit";
    EXPECT_NE(error.find("region_too_large"), std::string::npos);

    ASSERT_TRUE(values->setValue(4, -2, 0, error));
    EXPECT_EQ(values->getValue(4, -2), 0) << "0 erases";
    EXPECT_NO_ENGINE_ERRORS();
}

// R3, R11: two Rule layers read one Values layer; one under another Grid is refused (it draws no
// generated tiles and says why once)
TEST_F(TileValues, TwoRuleLayersReadOneValuesLayerAndAnotherGridIsRefused) {
    std::string error;
    ASSERT_TRUE(values->fillValue(0, 0, 3, 0, 1, error));
    std::unique_ptr<TilemapLayer> walls = ruleLayer("Walls", grid);
    std::unique_ptr<TilemapLayer> shadows = ruleLayer("Shadows", grid);
    const Entity otherGrid = makeGrid();
    std::unique_ptr<TilemapLayer> stray = ruleLayer("Walls", otherGrid);
    frame();
    for (int x = 0; x <= 3; x++) {
        EXPECT_EQ(tileAt(*walls, x, 0), 0) << "Walls at x " << x;
        EXPECT_EQ(tileAt(*shadows, x, 0), 1) << "Shadows at x " << x;
    }
    EXPECT_EQ(tileAt(*walls, 4, 0), NO_TILE);
    EXPECT_EQ(walls->getComponent<TilemapLayerComponent>().generatedTiles, 4u);
    EXPECT_TRUE(entriesAt(*stray, 0, 0).empty()) << "a reader under another Grid is refused";
    EXPECT_EQ(TilemapSystem::drawnEntries(stray->getComponent<TilemapLayerComponent>()), nullptr);
    frame(2);
    EXPECT_EQ(jasperengine::test::LogCapture::sinceTestStart().count(D_LOG_WARN, "is under another Grid"), 1u) << "said once";

    // a value write re-solves both readers' neighbourhoods (Edit mode: every change)
    tilemaps->setEditMode(true);
    ASSERT_TRUE(values->setValue(1, 1, 1, error));
    frame();
    EXPECT_EQ(tileAt(*walls, 1, 1), 0);
    EXPECT_EQ(tileAt(*shadows, 1, 0), NO_TILE) << "the cell above (1, 0) is no longer empty";
    EXPECT_EQ(tileAt(*shadows, 1, 1), 1);
}

// R2: a tile or terrain write on a Values layer is refused, through every C++ path
TEST_F(TileValues, TileAndTerrainWritesOnAValuesLayerAreRefused) {
    std::string error;
    EXPECT_FALSE(values->setCell(0, 0, 1));
    EXPECT_FALSE(values->eraseCell(0, 0));
    EXPECT_FALSE(values->fill(0, 0, 3, 3, 1));
    EXPECT_FALSE(values->paintTerrain(CellRect{0, 0, 1, 1}, 0, error));
    EXPECT_EQ(error.rfind("values_layer", 0), 0u) << error;
    error.clear();
    EXPECT_FALSE(values->refreshAutotile(CellRect{0, 0, 1, 1}, error));
    EXPECT_EQ(error.rfind("values_layer", 0), 0u) << error;
    EXPECT_EQ(values->readCells().cellCount(), 0u) << "nothing was written";
    EXPECT_TRUE(values->readCells().empty());
}

// R4: writes outside the bounds are dropped and counted; values left outside a shrunken rectangle
// stay stored but no rule, collider or NavGrid reads them until it grows back
TEST_F(TileValues, BoundsClipAndCountAndOutsideValuesAreStoredButNotRead) {
    tilemapvalues::setBoundsProvider([](Scene*, Entity) { return g_valuesBounds; });
    // the editor's scenes: a Rule layer re-solves when the rectangle moves
    tilemaps->setEditMode(true);
    std::string error;
    TileValueWrite written;
    g_valuesBounds = TileLayerBounds{true, CellRect{0, 0, 4, 9}};
    ASSERT_TRUE(values->fillValue(0, 0, 9, 1, 1, error, &written)) << error;
    EXPECT_EQ(written.written, 10u);
    EXPECT_EQ(written.clipped, 10u) << "clipped_cells: x 5 to 9 on two rows";
    EXPECT_EQ(values->readCells().getTerrainValue(CellCoord{7, 0}), 0) << "dropped, not stored";

    // unbounded: the whole floor is written
    g_valuesBounds = TileLayerBounds();
    ASSERT_TRUE(values->fillValue(0, 0, 9, 1, 1, error, &written));
    EXPECT_EQ(written.clipped, 0u);
    addCollider();
    std::unique_ptr<TilemapLayer> walls = ruleLayer("Walls", grid);
    const Entity navEntity = test::makeTransformEntity(*scene);
    NavGridComponent nav;
    nav.width = 10;
    nav.height = 2;
    nav.cellSize = (float)VALUES_CELL;
    nav.plane = nav::NavPlane::XY;
    nav.source = NavGridSource::TILEMAP;
    nav.sourceEntity = values->getEntity();
    nav.autoRebuild = false;
    scene->addComponent<NavGridComponent>(navEntity, nav);
    frame(2);
    NavGrid navGrid(scene.get(), navEntity);
    ASSERT_TRUE(navGrid.rebuild());
    EXPECT_EQ(tileAt(*walls, 7, 0), 0);
    EXPECT_DOUBLE_EQ(colliderRight(), 10.0 * VALUES_CELL);
    EXPECT_EQ(navGrid.getCellArea(nav::GridCell{7, 0}), nav::AREA_NOT_WALKABLE) << "R7: a solid value without an area";

    // shrunk: stored, not read
    g_valuesBounds = TileLayerBounds{true, CellRect{0, 0, 4, 9}};
    frame(2);
    ASSERT_TRUE(navGrid.rebuild());
    EXPECT_EQ(values->readCells().getTerrainValue(CellCoord{7, 0}), 1) << "kept";
    EXPECT_EQ(values->getValue(7, 0), 0) << "not read outside";
    EXPECT_EQ(values->getValue(2, 0), 1);
    EXPECT_EQ(tileAt(*walls, 7, 0), NO_TILE) << "no rule reads it";
    EXPECT_EQ(tileAt(*walls, 2, 0), 0);
    EXPECT_DOUBLE_EQ(colliderRight(), 5.0 * VALUES_CELL) << "no collider reads it";
    EXPECT_EQ(navGrid.getCellArea(nav::GridCell{7, 0}), nav::AREA_WALKABLE) << "no NavGrid reads it";
    EXPECT_EQ(navGrid.getCellArea(nav::GridCell{2, 0}), nav::AREA_NOT_WALKABLE);

    // grown back: read again
    g_valuesBounds = TileLayerBounds();
    frame(2);
    ASSERT_TRUE(navGrid.rebuild());
    EXPECT_EQ(tileAt(*walls, 7, 0), 0);
    EXPECT_DOUBLE_EQ(colliderRight(), 10.0 * VALUES_CELL);
    EXPECT_EQ(navGrid.getCellArea(nav::GridCell{7, 0}), nav::AREA_NOT_WALKABLE);
}

// R4, R59 with a real Level: the Values layer under a Level reads and writes only the cells whose
// centre lies inside its rectangle; shrinking the Level keeps the values outside stored but no rule,
// collider or NavGrid reads them; growing it back reads them again
TEST_F(TileValues, ALevelBoundsTheValuesAndFollowsAResize) {
    const Entity level = test::makeTransformEntity(*scene);
    LevelComponent rect;
    rect.size = Vector2(10.0f * VALUES_CELL, 2.0f * VALUES_CELL);
    scene->addComponent<LevelComponent>(level, rect);
    scene->addEntityChild(level, grid, false);
    tilemaps->setEditMode(true);
    addCollider();
    std::unique_ptr<TilemapLayer> walls = ruleLayer("Walls", grid);
    const Entity navEntity = test::makeTransformEntity(*scene);
    NavGridComponent nav;
    nav.width = 12;
    nav.height = 2;
    nav.cellSize = (float)VALUES_CELL;
    nav.plane = nav::NavPlane::XY;
    nav.source = NavGridSource::TILEMAP;
    nav.sourceEntity = values->getEntity();
    nav.autoRebuild = false;
    scene->addComponent<NavGridComponent>(navEntity, nav);
    frame();

    std::string error;
    TileValueWrite written;
    ASSERT_TRUE(values->fillValue(0, 0, 11, 1, 1, error, &written)) << error;
    EXPECT_EQ(written.written, 20u);
    EXPECT_EQ(written.clipped, 4u) << "clipped_cells: columns 10 and 11 lie outside the Level";
    EXPECT_EQ(values->readCells().getTerrainValue(CellCoord{10, 0}), 0) << "dropped";
    frame(2);
    NavGrid navGrid(scene.get(), navEntity);
    ASSERT_TRUE(navGrid.rebuild());
    EXPECT_EQ(tileAt(*walls, 9, 0), 0);
    EXPECT_DOUBLE_EQ(colliderRight(), 10.0 * VALUES_CELL);
    EXPECT_EQ(navGrid.getCellArea(nav::GridCell{7, 0}), nav::AREA_NOT_WALKABLE);

    // shrunk to five columns: stored, not read
    scene->getComponent<LevelComponent>(level).size = Vector2(5.0f * VALUES_CELL, 2.0f * VALUES_CELL);
    frame(2);
    ASSERT_TRUE(navGrid.rebuild());
    EXPECT_EQ(values->readCells().getTerrainValue(CellCoord{7, 0}), 1) << "R59: kept";
    EXPECT_EQ(values->getValue(7, 0), 0);
    EXPECT_EQ(tileAt(*walls, 7, 0), NO_TILE) << "no rule reads it";
    EXPECT_EQ(tileAt(*walls, 4, 0), 0);
    EXPECT_DOUBLE_EQ(colliderRight(), 5.0 * VALUES_CELL) << "no collider reads it";
    EXPECT_EQ(navGrid.getCellArea(nav::GridCell{7, 0}), nav::AREA_WALKABLE) << "no NavGrid reads it";
    ASSERT_TRUE(values->setValue(8, 0, 2, error, &written));
    EXPECT_EQ(written.clipped, 1u);
    EXPECT_EQ(values->readCells().getTerrainValue(CellCoord{8, 0}), 1) << "a write outside changes nothing stored";

    // grown back
    scene->getComponent<LevelComponent>(level).size = Vector2(10.0f * VALUES_CELL, 2.0f * VALUES_CELL);
    frame(2);
    ASSERT_TRUE(navGrid.rebuild());
    EXPECT_EQ(values->getValue(7, 0), 1);
    EXPECT_EQ(tileAt(*walls, 7, 0), 0);
    EXPECT_DOUBLE_EQ(colliderRight(), 10.0 * VALUES_CELL);
    EXPECT_EQ(navGrid.getCellArea(nav::GridCell{7, 0}), nav::AREA_NOT_WALKABLE);
}

// R8 (AC1's red control: the TilemapSystem's tileset check put back in front of a Values layer's
// chunks): a Values layer without a tileset reports its changed chunks to its collider, which
// builds from the values; each later edit dirties its chunk
TEST_F(TileValues, ALayerWithoutATilesetReportsDirtyChunks) {
    ASSERT_TRUE(values->getComponent<TilemapLayerComponent>().tileset.empty());
    addCollider();
    std::string error;
    ASSERT_TRUE(values->fillValue(0, 0, 3, 0, 1, error));
    frame(2);
    const TilemapCollider2DComponent& collider = values->getComponent<TilemapCollider2DComponent>();
    ASSERT_TRUE(collider.state);
    EXPECT_GT(collider.generatedChains + collider.generatedPolygons, 0u) << "the solid values collide";
    EXPECT_DOUBLE_EQ(colliderRight(), 4.0 * VALUES_CELL);
    const uint64_t built = collider.state->chunksBuilt;
    ASSERT_TRUE(values->setValue(20, 0, 1, error));
    frame();
    EXPECT_GT(collider.state->chunksBuilt, built) << "the edited chunk was reported";
    EXPECT_DOUBLE_EQ(colliderRight(), 21.0 * VALUES_CELL);
    EXPECT_TRUE(values->getComponent<TilemapLayerComponent>().state->chunks.empty()) << "R2: a Values layer draws nothing";
    EXPECT_TRUE(values->getComponent<TilemapLayerComponent>().state->list.chunks.empty());
}

// R134: tileRules on a layer whose plane holds terrains is refused; clearing the terrain lets it
TEST_F(TileValues, TileRulesOnALayerWithTerrainIsRefused) {
    TilemapLayer layer(scene.get());
    layer.editCells().setTerrainValue(CellCoord{2, 2}, 3);
    std::string error;
    EXPECT_FALSE(layer.setTileRules(AssetRef(VALUES_RULES), error));
    EXPECT_NE(error.find("clear the terrain or use a new layer"), std::string::npos) << error;
    EXPECT_TRUE(layer.getComponent<TilemapLayerComponent>().tileRules.empty());
    layer.editCells().setTerrainValue(CellCoord{2, 2}, 0);
    EXPECT_TRUE(layer.setTileRules(AssetRef(VALUES_RULES), error)) << error;
    EXPECT_TRUE(layer.isValuesLayer());
}

// R9, R88: in a game a value write re-solves the Rule layers only with Runtime Rules on (off: one
// warning per layer naming the checkbox, no solve); 100 writes in a frame are one solve
TEST_F(TileValues, RuntimeRulesGatesSolvesAndBatchesWrites) {
    std::string error;
    ASSERT_TRUE(values->fillValue(0, 0, 3, 0, 1, error));
    std::unique_ptr<TilemapLayer> walls = ruleLayer("Walls", grid);
    frame();
    const TilemapLayerComponent& wallsComponent = walls->getComponent<TilemapLayerComponent>();
    EXPECT_EQ(wallsComponent.ruleSolves, 1u) << "a scene without cooked tiles solves once at its first frame";
    ASSERT_TRUE(values->setValue(6, 0, 1, error));
    ASSERT_TRUE(values->setValue(7, 0, 1, error));
    frame(2);
    EXPECT_EQ(wallsComponent.ruleSolves, 1u) << "Runtime Rules off: no solve";
    EXPECT_EQ(tileAt(*walls, 6, 0), NO_TILE);
    EXPECT_EQ(jasperengine::test::LogCapture::sinceTestStart().count(D_LOG_WARN, "Runtime Rules"), 1u) << "one warning for the layer";

    values->getComponent<TilemapLayerComponent>().runtimeRules = true;
    for (int i = 0; i < 100; i++)
        ASSERT_TRUE(values->setValue(10 + (i % 25), 5 + i / 25, 1, error));
    frame();
    EXPECT_EQ(wallsComponent.ruleSolves, 2u) << "100 writes, one solve";
    EXPECT_EQ(tileAt(*walls, 10, 5), 0);
    EXPECT_EQ(tileAt(*walls, 34, 8), 0);
    frame(2);
    EXPECT_EQ(wallsComponent.ruleSolves, 2u) << "nothing changed: no solve";
    walls->getComponent<TilemapLayerComponent>().seed = 5;
    frame();
    EXPECT_EQ(wallsComponent.ruleSolves, 3u) << "a changed seed is a full solve";
    std::string refresh;
    EXPECT_TRUE(walls->refreshRules(refresh)) << refresh;
    frame();
    EXPECT_EQ(wallsComponent.ruleSolves, 4u);
}

// R42: getCellAt finds a generated tile by its anchor cell; R26: a painted tile hides the cell's
// generated tiles and erasing shows them again
TEST_F(TileValues, PaintedCellsHideGeneratedTilesAndGetCellAtFindsThem) {
    std::string error;
    ASSERT_TRUE(values->setValue(2, 1, 1, error));
    std::unique_ptr<TilemapLayer> walls = ruleLayer("Walls", grid);
    frame();
    resolveTransforms();
    int tile = NO_TILE;
    CellCoord cell;
    EXPECT_TRUE(walls->getCellAt(Vector3(2.5f * VALUES_CELL, 1.5f * VALUES_CELL, 0.0f), tile, cell));
    EXPECT_EQ(tile, 0);
    EXPECT_EQ(cell, (CellCoord{2, 1}));
    EXPECT_TRUE(walls->setCell(2, 1, 3)) << "a Rule layer takes painted tiles";
    EXPECT_TRUE(walls->getCellAt(Vector3(2.5f * VALUES_CELL, 1.5f * VALUES_CELL, 0.0f), tile, cell));
    EXPECT_EQ(tile, 3) << "the painted tile shows";
    EXPECT_FALSE(entriesAt(*walls, 2, 1).empty()) << "the generated tiles stay, hidden";
    walls->eraseCell(2, 1);
    EXPECT_TRUE(walls->getCellAt(Vector3(2.5f * VALUES_CELL, 1.5f * VALUES_CELL, 0.0f), tile, cell));
    EXPECT_EQ(tile, 0) << "erasing shows them again";
}

namespace {

    // a resolved tileset of four 16 x 16 tiles on one page, for the chunk builder alone
    std::shared_ptr<TilesetRuntime> valuesRuntime() {
        auto runtime = std::make_shared<TilesetRuntime>();
        runtime->data = valuesTileset();
        runtime->pages = {"values.png"};
        runtime->tiles.assign(4, TileRenderInfo());
        for (int i = 0; i < 4; i++) {
            TileRenderInfo& info = runtime->tiles[(size_t)i];
            info.valid = true;
            info.u0 = (float)i / 4.0f;
            info.u1 = (float)(i + 1) / 4.0f;
            info.v1 = 1.0f;
            info.x1 = (float)VALUES_CELL;
            info.y1 = (float)VALUES_CELL;
            info.width = VALUES_CELL;
            info.height = VALUES_CELL;
        }
        return runtime;
    }

    TilemapChunkParams valuesParams(const TileCells& cells, const TilesetRuntime& runtime, const TileEntries* entries, bool hide) {
        TilemapChunkParams params;
        params.cells = &cells;
        params.grid.cellWidth = VALUES_CELL;
        params.grid.cellHeight = VALUES_CELL;
        params.tileset = &runtime;
        params.pixelsPerUnit = 1.0;
        params.entries = entries;
        params.cellsHideEntries = hide;
        return params;
    }

    TileEntry valuesEntry(int tile, uint16_t order, int16_t x = 0, int16_t y = 0, uint8_t alpha = 255) {
        TileEntry entry;
        entry.value = makeCellValue(tile, 0);
        entry.order = order;
        entry.offsetX = x;
        entry.offsetY = y;
        entry.alpha = alpha;
        return entry;
    }

    // which tile an instance draws: its texture rect's left edge over the page's four tiles
    int instanceTile(const InstanceRenderData& instance) {
        return (int)(instance.textureRect.getX() * 4.0f + 0.5f);
    }

}

// R36, R37, R40: a cell's tile first, then its entries bottom to top in reverse rule order; each at
// the anchor plus its offset, its alpha in the colour; a baked layer's cell does not hide its
// entries, a Rule layer's painted cell does (R26)
TEST(TileValuesBuild, EntriesDrawInReverseRuleOrderWithOffsetsAndAlpha) {
    const std::shared_ptr<TilesetRuntime> runtime = valuesRuntime();
    TileCells cells(8);
    TileEntries entries(8);
    const TileEntry stack[] = {valuesEntry(1, 0), valuesEntry(2, 1, 3, -2, 128), valuesEntry(3, 2)};
    entries.replaceAt(CellCoord{1, 1}, stack);
    cells.setTile(CellCoord{1, 1}, 0);

    // baked (R40): the cell, then orders 2, 1, 0
    SpriteInstanceBatch batch;
    TilemapChunkBuild build;
    tilechunk::build(valuesParams(cells, *runtime, &entries, false), ChunkCoord{0, 0}, batch, build);
    ASSERT_EQ(batch.getCount(), 4u);
    EXPECT_EQ(instanceTile(batch.instances()[0]), 0) << "the cell's own tile at the bottom";
    EXPECT_EQ(instanceTile(batch.instances()[1]), 3);
    EXPECT_EQ(instanceTile(batch.instances()[2]), 2);
    EXPECT_EQ(instanceTile(batch.instances()[3]), 1) << "the first rule on top";
    const InstanceRenderData& offset = batch.instances()[2];
    EXPECT_FLOAT_EQ(offset.instanceMatrix[3][0], (float)(VALUES_CELL + 3)) << "R37: the anchor plus the pixel offset";
    EXPECT_FLOAT_EQ(offset.instanceMatrix[3][1], (float)(VALUES_CELL - 2));
    EXPECT_NEAR(offset.color.w, 128.0f / 255.0f, 1e-6f) << "R37: alpha in the instance colour";
    EXPECT_FLOAT_EQ(batch.instances()[1].color.w, 1.0f);

    // a Rule layer (R26): the painted cell hides the entries anchored there
    tilechunk::build(valuesParams(cells, *runtime, &entries, true), ChunkCoord{0, 0}, batch, build);
    ASSERT_EQ(batch.getCount(), 1u);
    EXPECT_EQ(instanceTile(batch.instances()[0]), 0);
    cells.setTile(CellCoord{1, 1}, NO_TILE);
    tilechunk::build(valuesParams(cells, *runtime, &entries, true), ChunkCoord{0, 0}, batch, build);
    EXPECT_EQ(batch.getCount(), 3u) << "erased: they show again";

    // an entry of an id the tileset lacks draws nothing (R25)
    const TileEntry missing[] = {valuesEntry(9, 0)};
    entries.replaceAt(CellCoord{2, 2}, missing);
    tilechunk::build(valuesParams(cells, *runtime, &entries, true), ChunkCoord{0, 0}, batch, build);
    EXPECT_EQ(batch.getCount(), 3u);
}

}  // namespace TileValuesTest_cpp
