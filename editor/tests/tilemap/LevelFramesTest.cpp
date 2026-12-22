// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Levels in the Scene view and for agents (docs/specs/S106-level-design.md R92, R116, R121): the
// frames' hit-testing ("+" marks and handles before insides, the smallest inside first), Free
// snapping to cells and to other Levels' edges, resizing that never passes the opposite side; the
// thumbnail drawn from a Level's layers, made stale by exactly the changes that alter it, within its
// build budget; the overview's neighbours, spans and counts and its image's stable bytes; Ctrl+D on
// Levels placing each copy by the layout's rule in one undo step.

#include "tilemap/LevelFrames.h"
#include "tilemap/LevelOverview.h"

#include "Project.h"
#include "command/CommandHandle.h"
#include "command/type/CreateEntityCmd.h"
#include "component/GridComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "component/TilemapLayerComponent.h"
#include "level/LevelQueries.h"
#include "mcp/McpValues.h"
#include "support/EditorTestSupport.h"
#include "support/TestTempDir.h"
#include "tilemap/LevelEdit.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace LevelFramesTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using levelframes::FramePart;
using levelframes::ScreenBox;

namespace {

    levelframes::HitSettings hitSettings() {
        levelframes::HitSettings settings;
        settings.grab = 4.0f;
        settings.plusOffset = 12.0f;
        settings.plusRadius = 6.0f;
        return settings;
    }

    // tile id t draws as (t * 10, 255 - t * 10, 0) opaque
    leveloverview::TileColor fakeColors() {
        return [](const std::string&, int32_t tile, uint32_t& rgba) {
            if (tile < 0 || tile > 20) return false;
            rgba = static_cast<uint32_t>(tile * 10) | (static_cast<uint32_t>(255 - tile * 10) << 8) | (0xffu << 24);
            return true;
        };
    }

    class LevelFramesTest : public ::testing::Test {
    protected:
        jasperengine::test::TestTempDir dir{"level-frames"};
        std::unique_ptr<Project> project;
        SceneProject* sceneProject = nullptr;
        Scene* scene = nullptr;
        uint32_t sceneId = 0;
        CommandHistory* history = nullptr;

        void SetUp() override {
            fs::copy(fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/prefab-runtime", dir.path(), fs::copy_options::recursive | fs::copy_options::overwrite_existing);
            project = std::make_unique<Project>();
            project->setSkipProjectLock(true);
            ASSERT_TRUE(project->loadProject(dir.path(), false));
            for (SceneProject& candidate : project->getScenes()) {
                if (!candidate.filepath.empty() && !candidate.scene) project->loadScene(candidate.filepath, false, false, true);
            }
            for (SceneProject& candidate : project->getScenes()) {
                if (candidate.scene && candidate.name == "Main Scene") sceneProject = &candidate;
            }
            ASSERT_NE(sceneProject, nullptr);
            scene = sceneProject->scene;
            sceneId = sceneProject->id;
            project->setSelectedSceneId(sceneId);
            history = CommandHandle::get(sceneId);
        }

        void TearDown() override {
            if (project) editor::test::closeProject(*project);
        }

        Entity makeWorld(LevelLayout layout) {
            const Entity world = leveledit::createLevelWorld(project.get(), sceneId, NULL_ENTITY, false);
            EXPECT_NE(world, NULL_ENTITY);
            scene->getComponent<LevelWorldComponent>(world).layout = layout;
            return world;
        }

        Entity firstLevel(Entity world) {
            const std::vector<Entity> levels = levels::levelsOf(scene, world);
            return levels.empty() ? NULL_ENTITY : levels.front();
        }

        Entity addLevel(Entity parent, Vector2 size, Vector2 at) {
            leveledit::NewLevel level;
            level.size = size;
            level.at = at;
            const leveledit::LevelPlan plan = leveledit::createLevel(project.get(), sceneId, parent, level);
            EXPECT_TRUE(plan.error.empty()) << plan.error;
            return plan.entity;
        }

        void setRect(Entity level, Vector2 at, Vector2 size) {
            levels::setLocalPosition(scene, level, Vector3(at.x, at.y, 0.0f));
            scene->getComponent<LevelComponent>(level).size = size;
        }

        Entity create(const char* name, EntityCreationType type, Entity parent) {
            auto* command = new CreateEntityCmd(project.get(), sceneId, name, type, parent);
            EXPECT_TRUE(history->addCommandNoMerge(command));
            return command->getEntity();
        }

        // a Grid of 1 x 1 cells at the Level's corner with a layer that fills `cells` with `tile`
        Entity paintedLayer(Entity level, Entity grid, int32_t tile, int width, int height, int order) {
            const Entity layer = create("Layer", EntityCreationType::TILEMAP_LAYER, grid);
            TilemapLayerComponent& component = scene->getComponent<TilemapLayerComponent>(layer);
            component.tileset = AssetRef("tiles/test.tileset");
            TileCells& cells = component.cells.edit();
            for (int y = 0; y < height; y++) {
                for (int x = 0; x < width; x++) cells.setTile(CellCoord{x, y}, tile);
            }
            (void)level;
            (void)order;
            return layer;
        }

        Entity gridIn(Entity level) {
            const Entity grid = create("Grid", EntityCreationType::TILEMAP_GRID, level);
            scene->getComponent<GridComponent>(grid).cellSize = Vector2(1.0f, 1.0f);
            return grid;
        }

        void refresh() {
            mcp::McpValues::refreshTransforms(sceneProject);
        }
    };

}

// ---------------------------------------------------------------- hit-testing

TEST(LevelFrames, PlusMarksFollowTheLayout) {
    EXPECT_EQ(levelframes::plusSides(LevelLayout::Free), 15);
    EXPECT_EQ(levelframes::plusSides(LevelLayout::Grid), 15);
    EXPECT_EQ(levelframes::plusSides(LevelLayout::Horizontal), 2 | 8) << "east and west only";
    EXPECT_EQ(levelframes::plusSides(LevelLayout::Vertical), 1 | 4) << "north and south only";
}

TEST(LevelFrames, APointFallsOnAMarkAHandleOrTheInside) {
    const ScreenBox box{100.0f, 100.0f, 200.0f, 160.0f};
    const levelframes::HitSettings settings = hitSettings();
    EXPECT_EQ(levelframes::hitPart(box, 150.0f, 130.0f, 15, settings), FramePart::Inside);
    EXPECT_EQ(levelframes::hitPart(box, 150.0f, 101.0f, 15, settings), FramePart::North);
    EXPECT_EQ(levelframes::hitPart(box, 150.0f, 162.0f, 15, settings), FramePart::South);
    EXPECT_EQ(levelframes::hitPart(box, 203.0f, 130.0f, 15, settings), FramePart::East);
    EXPECT_EQ(levelframes::hitPart(box, 98.0f, 130.0f, 15, settings), FramePart::West);
    EXPECT_EQ(levelframes::hitPart(box, 201.0f, 99.0f, 15, settings), FramePart::NorthEast);
    EXPECT_EQ(levelframes::hitPart(box, 99.0f, 161.0f, 15, settings), FramePart::SouthWest);
    // the marks sit `plusOffset` outside each side's middle
    EXPECT_EQ(levelframes::hitPart(box, 150.0f, 88.0f, 15, settings), FramePart::PlusNorth);
    EXPECT_EQ(levelframes::hitPart(box, 212.0f, 130.0f, 15, settings), FramePart::PlusEast);
    EXPECT_EQ(levelframes::hitPart(box, 150.0f, 172.0f, 15, settings), FramePart::PlusSouth);
    EXPECT_EQ(levelframes::hitPart(box, 88.0f, 130.0f, 15, settings), FramePart::PlusWest);
    // a mark the layout does not offer is not there
    EXPECT_EQ(levelframes::hitPart(box, 150.0f, 88.0f, 2 | 8, settings), FramePart::None);
    EXPECT_EQ(levelframes::hitPart(box, 300.0f, 130.0f, 15, settings), FramePart::None);
    // a frame narrower than its handles: the nearer side
    const ScreenBox thin{100.0f, 100.0f, 104.0f, 160.0f};
    EXPECT_EQ(levelframes::hitPart(thin, 100.5f, 130.0f, 0, settings), FramePart::West);
    EXPECT_EQ(levelframes::hitPart(thin, 103.5f, 130.0f, 0, settings), FramePart::East);
}

TEST(LevelFrames, HandlesWinOverInsidesAndTheSmallestInsideWins) {
    const levelframes::HitSettings settings = hitSettings();
    // a big frame drawn first, a small one inside it drawn last
    const std::vector<ScreenBox> boxes = {{0.0f, 0.0f, 300.0f, 300.0f}, {100.0f, 100.0f, 150.0f, 150.0f}};
    const std::vector<uint8_t> masks = {15, 0};
    levelframes::FrameHit hit = levelframes::hitTest(boxes, masks, 120.0f, 120.0f, settings);
    EXPECT_EQ(hit.frame, 1);
    EXPECT_EQ(hit.part, FramePart::Inside);
    hit = levelframes::hitTest(boxes, masks, 50.0f, 50.0f, settings);
    EXPECT_EQ(hit.frame, 0);
    EXPECT_EQ(hit.part, FramePart::Inside);
    // the small frame's edge, though the point is inside the big one
    hit = levelframes::hitTest(boxes, masks, 150.0f, 125.0f, settings);
    EXPECT_EQ(hit.frame, 1);
    EXPECT_EQ(hit.part, FramePart::East);
    // two frames sharing an edge: the one drawn last takes it
    const std::vector<ScreenBox> pair = {{0.0f, 0.0f, 100.0f, 100.0f}, {100.0f, 0.0f, 200.0f, 100.0f}};
    hit = levelframes::hitTest(pair, std::vector<uint8_t>{0, 0}, 100.0f, 50.0f, settings);
    EXPECT_EQ(hit.frame, 1);
    EXPECT_EQ(hit.part, FramePart::West);
    hit = levelframes::hitTest(pair, std::vector<uint8_t>{0, 0}, 400.0f, 50.0f, settings);
    EXPECT_EQ(hit.frame, -1);
    levels::LevelSide side;
    ASSERT_TRUE(levelframes::plusSide(FramePart::PlusWest, side));
    EXPECT_EQ(side, levels::LevelSide::West);
    EXPECT_FALSE(levelframes::plusSide(FramePart::Inside, side));
}

// ---------------------------------------------------------------- snapping

TEST(LevelFrames, AFreeMoveSnapsToEdgesThenToCells) {
    const levels::LevelBox moving{0.0f, 0.0f, 40.0f, 22.0f, 0};
    const std::vector<levels::LevelBox> others = {{100.0f, 0.0f, 40.0f, 22.0f, 0}};
    // its right edge 3 units from the other's left edge: onto it
    Vector2 corner = levelframes::snapMove(moving, Vector2(57.0f, 2.4f), others, Vector2(1.0f, 1.0f), 4.0f);
    EXPECT_FLOAT_EQ(corner.x, 60.0f);
    EXPECT_FLOAT_EQ(corner.y, 0.0f) << "the bottom edge 2.4 from the other's bottom edge";
    // its left edge onto the other's right edge
    corner = levelframes::snapMove(moving, Vector2(141.5f, 30.6f), others, Vector2(1.0f, 1.0f), 4.0f);
    EXPECT_FLOAT_EQ(corner.x, 140.0f);
    EXPECT_FLOAT_EQ(corner.y, 31.0f) << "no edge near: a whole cell";
    // far from every edge: whole cells of 16
    corner = levelframes::snapMove(moving, Vector2(-37.0f, -70.0f), others, Vector2(16.0f, 16.0f), 4.0f);
    EXPECT_FLOAT_EQ(corner.x, -32.0f);
    EXPECT_FLOAT_EQ(corner.y, -64.0f);
    // no Grid in the Level and no edge near: where it was dropped
    corner = levelframes::snapMove(moving, Vector2(-37.25f, 300.5f), others, Vector2(0.0f, 0.0f), 4.0f);
    EXPECT_FLOAT_EQ(corner.x, -37.25f);
    EXPECT_FLOAT_EQ(corner.y, 300.5f);
}

TEST(LevelFrames, AResizeMovesOnlyItsEdgesAndNeverPassesTheOpposite) {
    const levels::LevelBox start{0.0f, 0.0f, 40.0f, 22.0f, 2};
    const std::vector<levels::LevelBox> others = {{60.0f, 0.0f, 10.0f, 10.0f, 2}};
    levels::LevelBox box = levelframes::resizeBox(start, FramePart::East, Vector2(17.6f, 5.0f), others, Vector2(1.0f, 1.0f), 4.0f, true);
    EXPECT_FLOAT_EQ(box.x, 0.0f);
    EXPECT_FLOAT_EQ(box.width, 60.0f) << "the east edge onto the other's west edge";
    EXPECT_FLOAT_EQ(box.height, 22.0f) << "an east handle leaves the height";
    EXPECT_EQ(box.depth, 2);
    box = levelframes::resizeBox(start, FramePart::NorthWest, Vector2(-3.3f, 4.6f), others, Vector2(1.0f, 1.0f), 0.5f, true);
    EXPECT_FLOAT_EQ(box.x, -3.0f);
    EXPECT_FLOAT_EQ(box.width, 43.0f);
    EXPECT_FLOAT_EQ(box.y, 0.0f);
    EXPECT_FLOAT_EQ(box.height, 27.0f);
    // dragged past the opposite side: one cell remains
    box = levelframes::resizeBox(start, FramePart::South, Vector2(0.0f, 100.0f), others, Vector2(2.0f, 2.0f), 0.5f, true);
    EXPECT_FLOAT_EQ(box.top(), 22.0f);
    EXPECT_FLOAT_EQ(box.height, 2.0f);
    // Ctrl: no snapping at all
    box = levelframes::resizeBox(start, FramePart::East, Vector2(17.6f, 0.0f), others, Vector2(1.0f, 1.0f), 4.0f, false);
    EXPECT_FLOAT_EQ(box.width, 57.6f);
}

// ---------------------------------------------------------------- thumbnails and the overview

TEST_F(LevelFramesTest, AThumbnailDrawsTheLayersTopLast) {
    const Entity world = makeWorld(LevelLayout::Free);
    const Entity level = firstLevel(world);
    setRect(level, Vector2(0.0f, 0.0f), Vector2(4.0f, 2.0f));
    const Entity grid = gridIn(level);
    const Entity bottom = paintedLayer(level, grid, 1, 4, 2, 0);
    const Entity top = paintedLayer(level, grid, 5, 1, 1, 1);
    scene->getComponent<TilemapLayerComponent>(top).cells.edit().setTile(CellCoord{3, 1}, 5);
    (void)bottom;
    refresh();
    int width = 0, height = 0;
    leveloverview::thumbnailSize(scene, level, levelframes::THUMBNAIL_MAX_SIDE, width, height);
    EXPECT_EQ(width, 4) << "one pixel per cell";
    EXPECT_EQ(height, 2);
    editor::pixelart::PixelImage image(width, height);
    leveloverview::drawLevel(scene, level, image, 0, 0, width, height, fakeColors());
    // row 0 is the top row (y 1): cell (3, 1) holds the top layer's tile 5
    EXPECT_EQ(image.at(3, 0), (editor::pixelart::PixelRgba{50, 205, 0, 255}));
    EXPECT_EQ(image.at(0, 0), (editor::pixelart::PixelRgba{10, 245, 0, 255}));
    // the bottom row: (0, 0) has the top layer's tile, (1, 0) only the bottom one's
    EXPECT_EQ(image.at(0, 1), (editor::pixelart::PixelRgba{50, 205, 0, 255}));
    EXPECT_EQ(image.at(1, 1), (editor::pixelart::PixelRgba{10, 245, 0, 255}));
}

TEST_F(LevelFramesTest, AThumbnailGoesStaleExactlyWhenItsPictureChanges) {
    const Entity world = makeWorld(LevelLayout::Free);
    const Entity level = firstLevel(world);
    setRect(level, Vector2(0.0f, 0.0f), Vector2(8.0f, 8.0f));
    const Entity grid = gridIn(level);
    const Entity layer = paintedLayer(level, grid, 2, 8, 8, 0);
    refresh();
    const uint64_t first = leveloverview::contentSignature(scene, level);
    EXPECT_EQ(leveloverview::contentSignature(scene, level), first) << "nothing changed";
    // another Level's edits leave it alone
    const Entity other = addLevel(world, Vector2(8.0f, 8.0f), Vector2(20.0f, 0.0f));
    paintedLayer(other, gridIn(other), 3, 2, 2, 0);
    refresh();
    EXPECT_EQ(leveloverview::contentSignature(scene, level), first) << "a sibling's layers are not this Level's";
    // a cell
    scene->getComponent<TilemapLayerComponent>(layer).cells.edit().setTile(CellCoord{1, 1}, 4);
    const uint64_t painted = leveloverview::contentSignature(scene, level);
    EXPECT_NE(painted, first);
    // the layer's tint
    scene->getComponent<TilemapLayerComponent>(layer).tint = Vector4(1.0f, 0.5f, 0.5f, 1.0f);
    const uint64_t tinted = leveloverview::contentSignature(scene, level);
    EXPECT_NE(tinted, painted);
    // the Level's size
    scene->getComponent<LevelComponent>(level).size = Vector2(9.0f, 8.0f);
    const uint64_t resized = leveloverview::contentSignature(scene, level);
    EXPECT_NE(resized, tinted);
    // the Grid moved inside it
    levels::setLocalPosition(scene, grid, Vector3(1.0f, 0.0f, 0.0f));
    refresh();
    EXPECT_NE(leveloverview::contentSignature(scene, level), resized);
    // moving the whole Level moves its Grid with it: the picture is the same
    const uint64_t placed = leveloverview::contentSignature(scene, level);
    levels::setLocalPosition(scene, level, Vector3(-50.0f, 7.0f, 0.0f));
    refresh();
    EXPECT_EQ(leveloverview::contentSignature(scene, level), placed);
}

TEST_F(LevelFramesTest, AThumbnailBuildsWithinItsBudget) {
    // R92: 2 ms per thumbnail; a large Level of three full layers, capped at THUMBNAIL_MAX_SIDE
    const Entity world = makeWorld(LevelLayout::Free);
    const Entity level = firstLevel(world);
    setRect(level, Vector2(0.0f, 0.0f), Vector2(320.0f, 180.0f));
    const Entity grid = gridIn(level);
    for (int k = 0; k < 3; k++) paintedLayer(level, grid, k + 1, 320, 180, k);
    refresh();
    const leveloverview::TileColor colors = fakeColors();
    int width = 0, height = 0;
    double best = 1e9;
    for (int run = 0; run < 5; run++) {
        const auto start = std::chrono::steady_clock::now();
        leveloverview::thumbnailSize(scene, level, levelframes::THUMBNAIL_MAX_SIDE, width, height);
        editor::pixelart::PixelImage image(width, height);
        leveloverview::drawLevel(scene, level, image, 0, 0, width, height, colors);
        best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        EXPECT_EQ(image.at(width / 2, height / 2)[3], 255) << "drawn";
    }
    EXPECT_EQ(width, levelframes::THUMBNAIL_MAX_SIDE);
    EXPECT_EQ(height, 36);
    std::printf("[bench] a %dx%d thumbnail of three 320x180 layers: %.3f ms (budget 2)\n", width, height, best);
    const double slack = editor::test::perfSlack();
    if (slack > 0.0) {
        EXPECT_LT(best, 2.0 * slack);
    }
}

TEST_F(LevelFramesTest, TheOverviewListsNeighboursSpansAndCounts) {
    const Entity world = makeWorld(LevelLayout::Free);
    const Entity a = firstLevel(world);
    setRect(a, Vector2(0.0f, 0.0f), Vector2(40.0f, 22.0f));
    const Entity b = addLevel(world, Vector2(40.0f, 10.0f), Vector2(40.0f, 6.0f));
    const Entity grid = gridIn(a);
    paintedLayer(a, grid, 1, 2, 2, 0);
    paintedLayer(a, grid, 2, 2, 2, 1);
    const Entity objects = create("Objects", EntityCreationType::OBJECT_LAYER, grid);
    create("Coin", EntityCreationType::GAMEOBJECT, objects);
    create("Key", EntityCreationType::GAMEOBJECT, objects);
    refresh();
    const leveloverview::Overview overview = leveloverview::overviewOf(scene, world);
    EXPECT_EQ(overview.world, world);
    ASSERT_EQ(overview.levels.size(), 2u);
    const leveloverview::LevelSummary& first = overview.levels[0];
    EXPECT_EQ(first.entity, a);
    EXPECT_EQ(first.box, (levels::LevelBox{0.0f, 0.0f, 40.0f, 22.0f, 0}));
    EXPECT_EQ(first.content.grids, 1u);
    EXPECT_EQ(first.content.layers, 2u);
    EXPECT_EQ(first.content.objects, 2u) << "the children of its Object Layer";
    ASSERT_EQ(first.neighbours.size(), 1u);
    EXPECT_EQ(first.neighbours[0].level, b);
    EXPECT_EQ(first.neighbours[0].side, levels::LevelSide::East);
    EXPECT_FLOAT_EQ(first.neighbours[0].from, 6.0f);
    EXPECT_FLOAT_EQ(first.neighbours[0].to, 16.0f);
    EXPECT_EQ(overview.levels[1].content.layers, 0u);
    // a Level: itself alone, its neighbours still those in its World
    const leveloverview::Overview one = leveloverview::overviewOf(scene, b);
    ASSERT_EQ(one.levels.size(), 1u);
    EXPECT_EQ(one.levels[0].index, 1u);
    ASSERT_EQ(one.levels[0].neighbours.size(), 1u);
    EXPECT_EQ(one.levels[0].neighbours[0].side, levels::LevelSide::West);
    EXPECT_TRUE(leveloverview::overviewOf(scene, grid).levels.empty()) << "a Grid is no Level";

    // the image: the same scene, the same bytes
    double scale = 0.0;
    const editor::pixelart::PixelImage image = leveloverview::overviewImage(scene, overview, fakeColors(), 1024, scale);
    EXPECT_EQ(image.width(), 80) << "one pixel per cell of the smallest Grid";
    EXPECT_EQ(image.height(), 22);
    EXPECT_DOUBLE_EQ(scale, 1.0);
    const editor::pixelart::PixelImage again = leveloverview::overviewImage(scene, overview, fakeColors(), 1024, scale);
    EXPECT_EQ(image.hash(), again.hash());
    EXPECT_EQ(image.encodePng(), again.encodePng());
    // capped: the longest side at most maxSide
    const editor::pixelart::PixelImage small = leveloverview::overviewImage(scene, overview, fakeColors(), 40, scale);
    EXPECT_EQ(small.width(), 40);
    EXPECT_DOUBLE_EQ(scale, 0.5);
}

// ---------------------------------------------------------------- Ctrl+D

TEST_F(LevelFramesTest, ADuplicatedFreeLevelLandsBesideItsSourceInOneStep) {
    const Entity world = makeWorld(LevelLayout::Free);
    const Entity a = firstLevel(world);
    setRect(a, Vector2(0.0f, 0.0f), Vector2(40.0f, 22.0f));
    // east of it is taken: the copy goes south
    addLevel(world, Vector2(40.0f, 22.0f), Vector2(40.0f, 0.0f));
    gridIn(a);
    refresh();
    const size_t before = history->position();
    std::vector<Entity> copies;
    ASSERT_TRUE(leveloverview::duplicateLevels(project.get(), sceneId, {a}, &copies));
    EXPECT_EQ(history->position(), before + 1) << "one undo step";
    ASSERT_EQ(copies.size(), 1u);
    const levels::LevelBox copy = levels::localBox(scene, copies[0]);
    EXPECT_EQ(copy, (levels::LevelBox{0.0f, -22.0f, 40.0f, 22.0f, 0}));
    EXPECT_EQ(leveloverview::contentOf(scene, copies[0]).grids, 1u) << "the copy holds what its source held";
    EXPECT_NE(scene->getComponent<LevelComponent>(copies[0]).color, scene->getComponent<LevelComponent>(a).color)
        << "a new Level takes the least used colour (R108)";
    EXPECT_EQ(project->getSelectedEntities(sceneId), copies) << "the copy is selected";
    EXPECT_EQ(levels::levelsOf(scene, world).size(), 3u);
    ASSERT_TRUE(history->undo());
    EXPECT_EQ(levels::levelsOf(scene, world).size(), 2u) << "undo takes the copy away";
    // not a Level: not this duplicate's
    EXPECT_FALSE(leveloverview::duplicateLevels(project.get(), sceneId, {world}));
}

TEST_F(LevelFramesTest, ADuplicatedLinearLevelComesRightAfterItsSource) {
    const Entity world = makeWorld(LevelLayout::Horizontal);
    const Entity a = firstLevel(world);
    const Entity b = addLevel(world, Vector2(100.0f, 50.0f), Vector2(1000.0f, 0.0f));
    // a Horizontal World lays its Levels out left to right with their tops on y = 0
    setRect(a, Vector2(0.0f, -180.0f), Vector2(320.0f, 180.0f));
    setRect(b, Vector2(320.0f, -50.0f), Vector2(100.0f, 50.0f));
    refresh();
    std::vector<Entity> copies;
    ASSERT_TRUE(leveloverview::duplicateLevels(project.get(), sceneId, {a}, &copies));
    ASSERT_EQ(copies.size(), 1u);
    const std::vector<Entity> order = levels::levelsOf(scene, world);
    ASSERT_EQ(order.size(), 3u);
    EXPECT_EQ(order[0], a);
    EXPECT_EQ(order[1], copies[0]) << "right after its source";
    EXPECT_EQ(order[2], b);
    EXPECT_EQ(levels::localBox(scene, copies[0]), (levels::LevelBox{320.0f, -180.0f, 320.0f, 180.0f, 0}));
    EXPECT_FLOAT_EQ(levels::localBox(scene, b).x, 640.0f) << "the layout moved the Level after it";
    EXPECT_FLOAT_EQ(levels::localBox(scene, a).x, 0.0f);
    ASSERT_TRUE(history->undo());
    EXPECT_FLOAT_EQ(levels::localBox(scene, b).x, 320.0f);
    EXPECT_EQ(levels::levelsOf(scene, world).size(), 2u);
}

}  // namespace LevelFramesTest_cpp
