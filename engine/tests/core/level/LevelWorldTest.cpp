// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Levels and Level Worlds (docs/specs/S106-level-design.md AC14: R55-R59, R63-R66, R108): the pure
// rules of level/LevelLayout.h (neighbours with sides, spans, corners, overlap and depth; the Grid,
// Horizontal and Vertical layouts, a move that reorders, a new Level placed at a corner or beside
// another, the palette) and the scene queries of level/LevelQueries.h (the Levels of a World in
// sibling order, the Level at a point and depth, neighbours, a Level's cells in a Grid, a Level
// alone). A copy of a World (what a prefab instance or GameObject.instantiate makes) gives the
// same rectangles and neighbours, its focus and Map Import ids remapped to the copies. The Level
// World system in Play is editor/tests/engine/subsystem/LevelWorldSystemTest.cpp; the editor's
// undoable Level edits and a Level made a prefab are editor/tests/tilemap/LevelEditTest.cpp.

#include "Scene.h"
#include "component/GridComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "component/MapImportComponent.h"
#include "component/Transform.h"
#include "level/LevelLayout.h"
#include "level/LevelQueries.h"
#include "object/GameObject.h"
#include "subsystem/TransformPropagation.h"
#include "../ecs/EcsTestUtil.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace LevelWorldTest_cpp {

using namespace jasperengine;
using namespace jasperengine::levels;

namespace {

    LevelBox box(float x, float y, float width, float height, int32_t depth = 0) {
        return LevelBox{x, y, width, height, depth};
    }

    // how b lies relative to a, "" when it is no neighbour; "e 10 50" with the span of a side
    std::string relation(const LevelBox& a, const LevelBox& b) {
        LevelNeighbour neighbour;
        if (!relate(a, b, neighbour)) return "";
        std::string text = sideName(neighbour.side);
        if (neighbour.from != 0.0f || neighbour.to != 0.0f) {
            text += " " + std::to_string(static_cast<int>(neighbour.from)) + " " + std::to_string(static_cast<int>(neighbour.to));
        }
        return text;
    }

    std::vector<float> xs(const std::vector<LevelBox>& boxes) {
        std::vector<float> out;
        for (const LevelBox& b : boxes) out.push_back(b.x);
        return out;
    }

    std::vector<float> ys(const std::vector<LevelBox>& boxes) {
        std::vector<float> out;
        for (const LevelBox& b : boxes) out.push_back(b.y);
        return out;
    }

    LayoutSettings layoutOfKind(LevelLayout layout, float spacing = 0.0f, Vector2 cellSize = Vector2(320.0f, 176.0f)) {
        LayoutSettings settings;
        settings.layout = layout;
        settings.spacing = spacing;
        settings.cellSize = cellSize;
        return settings;
    }

    // a scene with a Level World and Levels under it, its transforms updated
    class LevelScene : public ::testing::Test {
    protected:
        std::unique_ptr<Scene> scene;
        Entity world = NULL_ENTITY;

        void SetUp() override {
            scene = std::make_unique<Scene>();
            test::disableSubSystems(*scene);
            world = object(Vector3(1000.0f, 0.0f, 0.0f));
            scene->addComponent<LevelWorldComponent>(world, LevelWorldComponent());
        }

        Entity object(const Vector3& position, Entity parent = NULL_ENTITY) {
            const Entity entity = test::makeTransformEntity(*scene, parent);
            Transform& transform = scene->getComponent<Transform>(entity);
            transform.position = position;
            transform.needUpdate = true;
            return entity;
        }

        Entity level(float x, float y, float width, float height, int32_t depth = 0, Entity parent = 0) {
            const Entity entity = object(Vector3(x, y, 0.0f), parent == 0 ? world : parent);
            LevelComponent component;
            component.size = Vector2(width, height);
            component.depth = depth;
            scene->addComponent<LevelComponent>(entity, component);
            return entity;
        }

        void settle() {
            updateWorldTransforms(*scene);
        }
    };

}

TEST(LevelWorld, NeighboursOnEachSideCarryTheSharedSpan) {
    const LevelBox a = box(0, 0, 100, 50);
    EXPECT_EQ(relation(a, box(100, 10, 80, 100)), "e 10 50");
    EXPECT_EQ(relation(box(100, 10, 80, 100), a), "w 10 50") << "seen from the other side: the same span";
    EXPECT_EQ(relation(a, box(20, 50, 30, 20)), "n 20 50");
    EXPECT_EQ(relation(a, box(-60, -30, 60, 40)), "w 0 10");
    EXPECT_EQ(relation(a, box(50, -20, 100, 20)), "s 50 100");
    EXPECT_EQ(relation(a, box(100.0005f, 0, 10, 50)), "e 0 50") << "edges closer than LEVEL_EDGE_EPSILON are one edge";
    EXPECT_EQ(relation(a, box(101, 0, 10, 50)), "") << "a gap is no neighbour";
}

TEST(LevelWorld, CornersOverlapAndDepthsAreTheirOwnKinds) {
    const LevelBox a = box(0, 0, 100, 50);
    EXPECT_EQ(relation(a, box(100, 50, 10, 10)), "ne");
    EXPECT_EQ(relation(a, box(-10, 50, 10, 10)), "nw");
    EXPECT_EQ(relation(a, box(100, -10, 10, 10)), "se");
    EXPECT_EQ(relation(a, box(-10, -10, 10, 10)), "sw");
    EXPECT_EQ(relation(a, box(50, 25, 100, 50)), "overlap");
    EXPECT_EQ(relation(a, box(0, 0, 100, 50, 1)), "above") << "one depth up and intersecting";
    EXPECT_EQ(relation(box(0, 0, 100, 50, 1), a), "below");
    EXPECT_EQ(relation(a, box(10, 10, 20, 20, 2)), "") << "two depths apart";
    EXPECT_EQ(relation(a, box(100, 0, 10, 50, 1)), "") << "touching at another depth is no neighbour";
    for (int side = 0; side <= static_cast<int>(LevelSide::Below); side++) {
        LevelSide parsed = LevelSide::North;
        ASSERT_TRUE(sideFromName(sideName(static_cast<LevelSide>(side)), parsed));
        EXPECT_EQ(static_cast<int>(parsed), side);
    }
    LevelSide unused;
    EXPECT_FALSE(sideFromName("up", unused));
}

TEST(LevelWorld, NeighbourStepsWalkSidesAndCornersAtOneDepth) {
    // a row of four, a corner neighbour of the last, one above the first, one overlapping the second
    const std::vector<LevelBox> boxes = {box(0, 0, 10, 10), box(10, 0, 10, 10), box(20, 0, 10, 10), box(30, 0, 10, 10), box(40, 10, 10, 10),
                                         box(0, 0, 10, 10, 1), box(12, 2, 4, 4)};
    const size_t first = 0;
    EXPECT_EQ(withinSteps(boxes, std::span<const size_t>(&first, 1), 0), (std::vector<size_t>{0}));
    EXPECT_EQ(withinSteps(boxes, std::span<const size_t>(&first, 1), 1), (std::vector<size_t>{0, 1}));
    EXPECT_EQ(withinSteps(boxes, std::span<const size_t>(&first, 1), 3), (std::vector<size_t>{0, 1, 2, 3}));
    EXPECT_EQ(withinSteps(boxes, std::span<const size_t>(&first, 1), 4), (std::vector<size_t>{0, 1, 2, 3, 4})) << "a corner is a step";
    const std::vector<size_t> starts = {0, 3};
    EXPECT_EQ(withinSteps(boxes, starts, 1), (std::vector<size_t>{0, 1, 2, 3, 4}));
}

TEST(LevelWorld, GridLayoutSnapsPositionsAndSizes) {
    const LayoutSettings grid = layoutOfKind(LevelLayout::Grid);
    const std::vector<LevelBox> boxes = {box(0, 0, 320, 176), box(320, 0, 320, 176)};
    const LayoutChange change = setRect(boxes, 1, box(330, -170, 600, 190), grid);
    EXPECT_EQ(change.boxes[1], box(320, -176, 640, 176));
    EXPECT_EQ(change.boxes[0], boxes[0]) << "the others do not move";
    EXPECT_EQ(change.order, (std::vector<size_t>{0, 1}));
    EXPECT_EQ(snapToGrid(box(10, 10, 20, 20), grid.cellSize), box(0, 0, 320, 176)) << "at least one cell";

    const LevelPlacement at = placeAt(boxes, Vector2(300, 100), Vector2(650, 170), 0, grid);
    EXPECT_EQ(at.box, box(640, 176, 320, 176));
    EXPECT_EQ(at.index, 2u);
    LevelPlacement beside;
    std::string error;
    ASSERT_TRUE(placeBeside(boxes, Vector2(320, 176), 1, LevelSide::North, grid, beside, error)) << error;
    EXPECT_EQ(beside.box, box(320, 176, 320, 176));
    EXPECT_FALSE(beside.overlaps);
}

TEST(LevelWorld, LinearLayoutsFollowTheSiblingOrder) {
    const std::vector<Vector2> sizes = {Vector2(100, 50), Vector2(80, 60), Vector2(40, 40)};
    const std::vector<Vector2> horizontal = linearPositions(sizes, LevelLayout::Horizontal, 10.0f);
    EXPECT_EQ(horizontal, (std::vector<Vector2>{Vector2(0, -50), Vector2(110, -60), Vector2(200, -40)})) << "left to right, tops on y = 0";
    const std::vector<Vector2> vertical = linearPositions(sizes, LevelLayout::Vertical, 10.0f);
    EXPECT_EQ(vertical, (std::vector<Vector2>{Vector2(0, -50), Vector2(0, -120), Vector2(0, -170)})) << "top to bottom, left edges on x = 0";

    // a layout rule applied puts misplaced Levels back in sibling order
    const std::vector<LevelBox> misplaced = {box(500, 3, 100, 50), box(-7, 9, 80, 60)};
    EXPECT_EQ(xs(applyLayout(misplaced, layoutOfKind(LevelLayout::Horizontal))), (std::vector<float>{0, 100}));
    EXPECT_EQ(ys(applyLayout(misplaced, layoutOfKind(LevelLayout::Vertical))), (std::vector<float>{-50, -110}));
}

TEST(LevelWorld, MovingOneReordersALinearLayout) {
    const LayoutSettings horizontal = layoutOfKind(LevelLayout::Horizontal);
    const std::vector<LevelBox> row = applyLayout(std::vector<LevelBox>{box(0, 0, 100, 50), box(0, 0, 100, 50), box(0, 0, 100, 50)}, horizontal);
    // the first dropped past the last: it goes last, the others close up
    LayoutChange change = setRect(row, 0, box(250, -50, 100, 50), horizontal);
    EXPECT_EQ(change.order, (std::vector<size_t>{1, 2, 0}));
    EXPECT_EQ(change.index, 2u);
    EXPECT_EQ(xs(change.boxes), (std::vector<float>{0, 100, 200}));
    // the last dropped before the first
    change = setRect(row, 2, box(-50, -50, 100, 50), horizontal);
    EXPECT_EQ(change.order, (std::vector<size_t>{2, 0, 1}));
    // resized in place: the order stays and the Levels after it move by the change
    change = setRect(row, 0, box(0, -50, 160, 50), horizontal);
    EXPECT_EQ(change.order, (std::vector<size_t>{0, 1, 2}));
    EXPECT_EQ(xs(change.boxes), (std::vector<float>{0, 160, 260}));

    const LayoutSettings vertical = layoutOfKind(LevelLayout::Vertical);
    const std::vector<LevelBox> column = applyLayout(std::vector<LevelBox>{box(0, 0, 100, 50), box(0, 0, 100, 50), box(0, 0, 100, 50)}, vertical);
    change = setRect(column, 0, box(0, -140, 100, 50), vertical);
    EXPECT_EQ(change.order, (std::vector<size_t>{1, 2, 0})) << "dropped below the others";
    EXPECT_EQ(ys(change.boxes), (std::vector<float>{-50, -100, -150}));
    EXPECT_EQ(linearIndexFor(column, 1, Vector2(0, 10), Vector2(100, 50), LevelLayout::Vertical), 0u) << "dropped above the first";
    EXPECT_EQ(linearIndexFor(column, 1, Vector2(0, 10), Vector2(100, 50), LevelLayout::Free), 1u) << "Free keeps its place";
}

TEST(LevelWorld, ANewLevelGoesWhereItsLayoutPutsIt) {
    const std::vector<LevelBox> boxes = {box(0, 0, 100, 50), box(100, 0, 100, 50)};
    const LayoutSettings free = layoutOfKind(LevelLayout::Free);
    LevelPlacement placement;
    std::string error;
    ASSERT_TRUE(placeBeside(boxes, Vector2(40, 30), 0, LevelSide::NorthEast, free, placement, error));
    EXPECT_EQ(placement.box, box(100, 50, 40, 30));
    ASSERT_TRUE(placeBeside(boxes, Vector2(40, 30), 0, LevelSide::West, free, placement, error));
    EXPECT_EQ(placement.box, box(-40, 0, 40, 30));
    ASSERT_TRUE(placeBeside(boxes, Vector2(100, 50), 1, LevelSide::Above, free, placement, error));
    EXPECT_EQ(placement.box, box(100, 0, 100, 50, 1)) << "the same rectangle one depth up";
    EXPECT_FALSE(placement.overlaps) << "another depth overlaps nothing";
    EXPECT_FALSE(placeBeside(boxes, Vector2(40, 30), 0, LevelSide::Overlap, free, placement, error));
    EXPECT_TRUE(placeAt(boxes, Vector2(50, 50), Vector2(50, 0), 0, free).overlaps) << "level_overlap";
    EXPECT_FALSE(placeAt(boxes, Vector2(50, 50), Vector2(50, 0), 1, free).overlaps);

    const LayoutSettings horizontal = layoutOfKind(LevelLayout::Horizontal, 10.0f);
    const std::vector<LevelBox> row = applyLayout(boxes, horizontal);
    ASSERT_TRUE(placeBeside(row, Vector2(30, 50), 0, LevelSide::East, horizontal, placement, error));
    EXPECT_EQ(placement.index, 1u) << "east of the first: after it";
    EXPECT_EQ(xs(placement.boxes), (std::vector<float>{0, 110, 150}));
    ASSERT_TRUE(placeBeside(row, Vector2(30, 50), 0, LevelSide::West, horizontal, placement, error));
    EXPECT_EQ(placement.index, 0u);
    EXPECT_FALSE(placeBeside(row, Vector2(30, 50), 0, LevelSide::North, horizontal, placement, error));
    EXPECT_NE(error.find("use side e or w"), std::string::npos) << error;
    const LevelPlacement dropped = placeAt(row, Vector2(30, 50), Vector2(1000, 0), 0, horizontal);
    EXPECT_EQ(dropped.index, 2u) << "dropped past the end: last";

    const LayoutSettings vertical = layoutOfKind(LevelLayout::Vertical);
    const std::vector<LevelBox> column = applyLayout(boxes, vertical);
    ASSERT_TRUE(placeBeside(column, Vector2(100, 20), 1, LevelSide::South, vertical, placement, error));
    EXPECT_EQ(placement.index, 2u);
    EXPECT_EQ(placement.box.y, -120.0f);
    EXPECT_FALSE(placeBeside(column, Vector2(100, 20), 1, LevelSide::East, vertical, placement, error));
}

TEST(LevelWorld, ANewLevelTakesTheLeastUsedPaletteColour) {
    EXPECT_EQ(leastUsedColor({}), paletteColor(0));
    EXPECT_EQ(paletteColor(0), LevelComponent().color) << "a Level's default colour is the palette's first";
    std::vector<Vector4> used = {paletteColor(0), paletteColor(1), paletteColor(0)};
    EXPECT_EQ(leastUsedColor(used), paletteColor(2));
    used.clear();
    for (size_t i = 0; i < PALETTE_SIZE; i++) used.push_back(paletteColor(i));
    used.push_back(paletteColor(0));
    EXPECT_EQ(leastUsedColor(used), paletteColor(1)) << "the first of the least used";
    used.push_back(Vector4(0.12f, 0.34f, 0.56f, 1.0f));
    EXPECT_EQ(leastUsedColor(used), paletteColor(1)) << "a colour off the palette counts for none";
}

TEST_F(LevelScene, LevelAtFindsTheLevelOfAPointAndDepth) {
    const Entity ground = level(0, 0, 100, 50);
    const Entity upstairs = level(0, 0, 100, 50, 1);
    const Entity east = level(100, 0, 60, 50);
    object(Vector3(5, 5, 0), world);   // a child of the World that is no Level
    settle();

    EXPECT_EQ(levelsOf(scene.get(), world), (std::vector<Entity>{ground, upstairs, east})) << "sibling order";
    EXPECT_EQ(worldOf(scene.get(), east), world);
    EXPECT_EQ(worldBox(scene.get(), east), box(1100, 0, 60, 50)) << "world units from the world position";
    EXPECT_EQ(localBox(scene.get(), east), box(100, 0, 60, 50));
    EXPECT_EQ(levelAt(scene.get(), world, Vector3(1050, 25, 0)), ground) << "the depth nearest 0";
    EXPECT_EQ(levelAt(scene.get(), world, Vector3(1050, 25, 0), 1), upstairs);
    EXPECT_EQ(levelAt(scene.get(), world, Vector3(1100, 0, 0)), east) << "the left and bottom edges are inside";
    EXPECT_EQ(levelAt(scene.get(), world, Vector3(1160, 25, 0)), NULL_ENTITY) << "the right edge is not";
    EXPECT_EQ(levelAt(scene.get(), world, Vector3(1050, 25, 0), 3), NULL_ENTITY);

    std::vector<std::string> seen;
    for (const LevelNeighbourOf& neighbour : neighboursOf(scene.get(), ground)) {
        seen.push_back(std::string(sideName(neighbour.side)) + (neighbour.level == east ? " east" : neighbour.level == upstairs ? " upstairs" : " ?") +
                       " " + std::to_string(static_cast<int>(neighbour.from)) + " " + std::to_string(static_cast<int>(neighbour.to)));
    }
    EXPECT_EQ(seen, (std::vector<std::string>{"above upstairs 0 0", "e east 0 50"}));
}

TEST_F(LevelScene, ALevelAloneStillAnswers) {
    // R66: a Level without a Level World
    const Entity alone = level(-500, -500, 40, 40, 0, test::makeTransformEntity(*scene));
    settle();
    EXPECT_EQ(worldOf(scene.get(), alone), NULL_ENTITY);
    EXPECT_TRUE(neighboursOf(scene.get(), alone).empty());
    EXPECT_EQ(levelAtInScene(scene.get(), Vector3(-480, -480, 0)), alone);
    const Entity child = object(Vector3(1, 1, 0), alone);
    const Entity grandchild = object(Vector3(1, 1, 0), child);
    EXPECT_EQ(levelOf(scene.get(), grandchild), alone) << "what bounds an object: the nearest Level above it";
    EXPECT_EQ(levelOf(scene.get(), world), NULL_ENTITY);
}

TEST_F(LevelScene, ALevelsCellsInAGridAreTheOnesWhoseCentresItHolds) {
    const Entity room = level(0, 0, 64, 32);
    const Entity grid = object(Vector3(0, 0, 0), room);
    scene->addComponent<GridComponent>(grid, GridComponent());
    settle();
    const CellRect cells = cellRect(scene.get(), room, grid);
    EXPECT_EQ((std::vector<int>{cells.minX, cells.minY, cells.maxX, cells.maxY}), (std::vector<int>{0, 0, 3, 1}));
    EXPECT_TRUE(cellInside(scene.get(), room, grid, CellCoord{3, 1}));
    EXPECT_FALSE(cellInside(scene.get(), room, grid, CellCoord{4, 1}));

    // half a cell off: the cell whose centre sits on the left edge is inside, the one on the right edge is not
    scene->getComponent<Transform>(grid).position = Vector3(8, 0, 0);
    scene->getComponent<Transform>(grid).needUpdate = true;
    settle();
    const CellRect shifted = cellRect(scene.get(), room, grid);
    EXPECT_EQ((std::vector<int>{shifted.minX, shifted.maxX}), (std::vector<int>{-1, 2}));

    // the other layouts: the rectangle around exactly the cells whose centres are inside, by brute force
    for (TileGridLayout layout : {TileGridLayout::Isometric, TileGridLayout::Hexagon}) {
        scene->getComponent<GridComponent>(grid).layout = layout;
        scene->getComponent<GridComponent>(grid).cellSize = Vector2(16, 8);
        CellRect expected;
        for (int y = -40; y <= 40; y++) {
            for (int x = -40; x <= 40; x++) {
                if (!cellInside(scene.get(), room, grid, CellCoord{x, y})) continue;
                if (expected.isEmpty()) expected = CellRect{x, y, x, y};
                expected.minX = std::min(expected.minX, x);
                expected.minY = std::min(expected.minY, y);
                expected.maxX = std::max(expected.maxX, x);
                expected.maxY = std::max(expected.maxY, y);
            }
        }
        ASSERT_FALSE(expected.isEmpty());
        const CellRect found = cellRect(scene.get(), room, grid);
        EXPECT_EQ((std::vector<int>{found.minX, found.minY, found.maxX, found.maxY}),
                  (std::vector<int>{expected.minX, expected.minY, expected.maxX, expected.maxY})) << static_cast<int>(layout);
    }
}

TEST_F(LevelScene, AResizeChangesTheRectangleOnly) {
    // R59: what a Level holds keeps its place and its components whatever its rectangle becomes
    const Entity room = level(0, 0, 100, 50);
    const Entity crate = object(Vector3(150, 20, 0), room);
    const Entity inside = object(Vector3(10, 10, 0), room);
    settle();
    const std::vector<LevelBox> boxes = localBoxes(scene.get(), {room});
    const LayoutChange change = setRect(boxes, 0, box(0, 0, 40, 20), layoutOfKind(LevelLayout::Free));
    scene->getComponent<LevelComponent>(room).size = Vector2(change.boxes[0].width, change.boxes[0].height);
    settle();
    EXPECT_EQ(worldBox(scene.get(), room), box(1000, 0, 40, 20));
    EXPECT_EQ(scene->getComponent<Transform>(crate).position, Vector3(150, 20, 0));
    EXPECT_EQ(scene->getComponent<Transform>(inside).position, Vector3(10, 10, 0));
    EXPECT_TRUE(scene->isParentOf(room, crate)) << "an object outside the rectangle stays its child";
}

TEST_F(LevelScene, ACopyOfAWorldHasTheSameRectanglesAndNeighbours) {
    const Entity a = level(0, 0, 100, 50);
    const Entity b = level(100, 0, 100, 50);
    const Entity player = object(Vector3(10, 10, 0), a);
    LevelWorldComponent& component = scene->getComponent<LevelWorldComponent>(world);
    component.focus = {player};
    MapImportComponent mapImport;
    mapImport.ids = {MapImportId{"iid-a", a}, MapImportId{"iid-b", b}};
    scene->addComponent<MapImportComponent>(world, mapImport);
    settle();

    const GameObject copy = GameObject::instantiate(GameObject(scene.get(), world));
    ASSERT_NE(copy.getEntity(), NULL_ENTITY);
    settle();
    const std::vector<Entity> copied = levelsOf(scene.get(), copy.getEntity());
    ASSERT_EQ(copied.size(), 2u);
    EXPECT_NE(copied[0], a);
    EXPECT_EQ(localBoxes(scene.get(), copied), localBoxes(scene.get(), {a, b}));
    const std::vector<LevelNeighbourOf> neighbours = neighboursOf(scene.get(), copied[0]);
    ASSERT_EQ(neighbours.size(), 1u);
    EXPECT_EQ(neighbours[0].level, copied[1]) << "a copy's neighbours are its own copies";
    EXPECT_EQ(neighbours[0].side, LevelSide::East);

    const LevelWorldComponent& copiedWorld = scene->getComponent<LevelWorldComponent>(copy.getEntity());
    ASSERT_EQ(copiedWorld.focus.size(), 1u);
    EXPECT_NE(copiedWorld.focus[0], player);
    EXPECT_TRUE(scene->isParentOf(copied[0], copiedWorld.focus[0])) << "the focus is remapped to the copy's player";
    const MapImportComponent& copiedImport = scene->getComponent<MapImportComponent>(copy.getEntity());
    ASSERT_EQ(copiedImport.ids.size(), 2u);
    EXPECT_EQ(copiedImport.ids[0].id, "iid-a");
    EXPECT_EQ(copiedImport.ids[0].entity, copied[0]) << "Map Import ids follow the copies (D12)";
    EXPECT_EQ(copiedImport.ids[1].entity, copied[1]);
}

}  // namespace LevelWorldTest_cpp
