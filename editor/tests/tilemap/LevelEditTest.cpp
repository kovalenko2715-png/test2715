// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The editor's Level edits (docs/specs/S106-level-design.md R56, R59, R64, R65, R108, R117, D11; the
// prefab part of AC14): a new Level at a corner or beside another, placed by the Level World's rule
// with the Levels the rule moves, a Level's rectangle set by the rule (Grid snaps, Horizontal
// reorders), each one undo step that undoes exactly; only rectangles change, never what a Level
// holds; the GameObject > 2D Object creations; a Level made a prefab keeps its rectangle and
// neighbours, re-imported too.

#include "tilemap/LevelEdit.h"

#include "Project.h"
#include "Stream.h"
#include "command/CommandHandle.h"
#include "command/type/CreatePrefabCmd.h"
#include "component/GridComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "component/ObjectLayerComponent.h"
#include "component/Transform.h"
#include "level/LevelQueries.h"
#include "subsystem/TransformPropagation.h"
#include "support/EditorTestSupport.h"
#include "support/TestTempDir.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace LevelEditTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    class LevelEditTest : public ::testing::Test {
    protected:
        jasperengine::test::TestTempDir dir{"level-edit"};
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

        Entity makeWorld(LevelLayout layout, float spacing = 0.0f, Vector2 cellSize = Vector2(320.0f, 176.0f)) {
            const Entity world = leveledit::createLevelWorld(project.get(), sceneId, NULL_ENTITY, false);
            EXPECT_NE(world, NULL_ENTITY);
            LevelWorldComponent& component = scene->getComponent<LevelWorldComponent>(world);
            component.layout = layout;
            component.spacing = spacing;
            component.cellSize = cellSize;
            return world;
        }

        Entity addLevel(Entity parent, Vector2 size, Vector2 at = Vector2(0, 0)) {
            leveledit::NewLevel level;
            level.size = size;
            level.at = at;
            const leveledit::LevelPlan plan = leveledit::createLevel(project.get(), sceneId, parent, level);
            EXPECT_TRUE(plan.error.empty()) << plan.error;
            return plan.entity;
        }

        std::vector<float> xs(Entity world) {
            std::vector<float> out;
            for (Entity level : levels::levelsOf(scene, world)) out.push_back(scene->getComponent<Transform>(level).position.x);
            return out;
        }
    };

}

TEST_F(LevelEditTest, ALevelWorldStartsWithOneLevelInOneStep) {
    const size_t before = history->position();
    const Entity world = leveledit::createLevelWorld(project.get(), sceneId, NULL_ENTITY, false);
    ASSERT_NE(world, NULL_ENTITY);
    EXPECT_EQ(history->position(), before + 1) << "one undo step";
    const std::vector<Entity> levels = levels::levelsOf(scene, world);
    ASSERT_EQ(levels.size(), 1u);
    EXPECT_EQ(scene->getEntityName(levels[0]), "Level 1");
    EXPECT_EQ(scene->getComponent<LevelComponent>(levels[0]).size, Vector2(320, 180));
    ASSERT_TRUE(history->undo());
    EXPECT_FALSE(scene->isEntityCreated(world));
    EXPECT_FALSE(scene->isEntityCreated(levels[0]));
    ASSERT_TRUE(history->redo());
    EXPECT_TRUE(scene->isEntityCreated(world));
    EXPECT_EQ(levels::levelsOf(scene, world).size(), 1u);
}

TEST_F(LevelEditTest, NewLevelsTakeTheLeastUsedColours) {
    const Entity world = makeWorld(LevelLayout::Free);
    const Entity second = addLevel(world, Vector2(100, 100), Vector2(400, 0));
    const Entity third = addLevel(world, Vector2(100, 100), Vector2(600, 0));
    // the fixture scene's Levels: only these three
    EXPECT_EQ(scene->getComponent<LevelComponent>(levels::levelsOf(scene, world)[0]).color, levels::paletteColor(0));
    EXPECT_EQ(scene->getComponent<LevelComponent>(second).color, levels::paletteColor(1));
    EXPECT_EQ(scene->getComponent<LevelComponent>(third).color, levels::paletteColor(2));
}

TEST_F(LevelEditTest, ALevelBesideAnotherInAHorizontalWorldMovesTheOnesAfterIt) {
    const Entity world = makeWorld(LevelLayout::Horizontal, 10.0f);
    const Entity first = levels::levelsOf(scene, world)[0];
    const Entity second = addLevel(world, Vector2(100, 50), Vector2(10000, 0));
    EXPECT_EQ(xs(world), (std::vector<float>{0, 330})) << "laid out after the first";
    EXPECT_EQ(scene->getComponent<Transform>(second).position.y, -50.0f) << "tops on the World's y = 0";

    leveledit::NewLevel middle;
    middle.size = Vector2(60, 40);
    middle.beside = first;
    middle.side = levels::LevelSide::East;
    const size_t before = history->position();
    const leveledit::LevelPlan plan = leveledit::createLevel(project.get(), sceneId, NULL_ENTITY, middle);
    ASSERT_TRUE(plan.error.empty()) << plan.error;
    EXPECT_EQ(history->position(), before + 1) << "the Level, its place and the moves: one step";
    EXPECT_EQ(levels::levelsOf(scene, world), (std::vector<Entity>{first, plan.entity, second}));
    EXPECT_EQ(xs(world), (std::vector<float>{0, 330, 400}));

    ASSERT_TRUE(history->undo());
    EXPECT_FALSE(scene->isEntityCreated(plan.entity));
    EXPECT_EQ(levels::levelsOf(scene, world), (std::vector<Entity>{first, second}));
    EXPECT_EQ(xs(world), (std::vector<float>{0, 330})) << "the moved Level back where it was";

    leveledit::NewLevel north = middle;
    north.side = levels::LevelSide::North;
    const leveledit::LevelPlan refused = leveledit::createLevel(project.get(), sceneId, NULL_ENTITY, north);
    EXPECT_NE(refused.error.find("use side e or w"), std::string::npos) << refused.error;
    EXPECT_EQ(history->position(), before) << "a refused creation writes nothing";
}

TEST_F(LevelEditTest, ALevelsRectangleFollowsTheGridAndOnlyItChanges) {
    const Entity world = makeWorld(LevelLayout::Grid);
    const Entity level = levels::levelsOf(scene, world)[0];
    // what it holds: a child inside, one outside the new rectangle
    const Entity inside = scene->createEntity();
    scene->addComponent<Transform>(inside);
    scene->addEntityChild(level, inside, false);
    scene->getComponent<Transform>(inside).position = Vector3(10, 10, 0);
    const Entity outside = scene->createEntity();
    scene->addComponent<Transform>(outside);
    scene->addEntityChild(level, outside, false);
    scene->getComponent<Transform>(outside).position = Vector3(900, 10, 0);

    const leveledit::LevelPlan preview = leveledit::planLevelRect(project.get(), sceneId, level, Vector2(330, -170), Vector2(600, 190));
    EXPECT_EQ(preview.box, (levels::LevelBox{320, -176, 640, 176, 0})) << "snapped to whole cells";
    EXPECT_EQ(scene->getComponent<Transform>(level).position, Vector3(0, 0, 0)) << "a plan writes nothing";

    const size_t before = history->position();
    const leveledit::LevelPlan plan = leveledit::setLevelRect(project.get(), sceneId, level, Vector2(330, -170), Vector2(600, 190));
    ASSERT_TRUE(plan.error.empty()) << plan.error;
    EXPECT_EQ(history->position(), before + 1);
    EXPECT_EQ(scene->getComponent<Transform>(level).position, Vector3(320, -176, 0));
    EXPECT_EQ(scene->getComponent<LevelComponent>(level).size, Vector2(640, 176));
    EXPECT_EQ(scene->getComponent<Transform>(inside).position, Vector3(10, 10, 0)) << "R59: content keeps its place";
    EXPECT_EQ(scene->getComponent<Transform>(outside).position, Vector3(900, 10, 0));
    EXPECT_TRUE(scene->isParentOf(level, outside)) << "R59: content outside is kept, not deleted";

    EXPECT_TRUE(leveledit::setLevelRect(project.get(), sceneId, level, Vector2(320, -176), Vector2(640, 176)).unchanged);
    EXPECT_EQ(history->position(), before + 1) << "no change, no step";

    ASSERT_TRUE(history->undo());
    EXPECT_EQ(scene->getComponent<Transform>(level).position, Vector3(0, 0, 0));
    EXPECT_EQ(scene->getComponent<LevelComponent>(level).size, Vector2(320, 180));
}

TEST_F(LevelEditTest, MovingALevelOfAHorizontalWorldReordersItsSiblings) {
    const Entity world = makeWorld(LevelLayout::Horizontal);
    const Entity a = levels::levelsOf(scene, world)[0];
    scene->getComponent<LevelComponent>(a).size = Vector2(100, 50);
    const Entity b = addLevel(world, Vector2(100, 50), Vector2(10000, 0));
    const Entity c = addLevel(world, Vector2(100, 50), Vector2(10000, 0));
    ASSERT_EQ(xs(world), (std::vector<float>{0, 100, 200}));

    const size_t before = history->position();
    const leveledit::LevelPlan plan = leveledit::setLevelRect(project.get(), sceneId, a, Vector2(250, -50), Vector2(100, 50));
    ASSERT_TRUE(plan.error.empty()) << plan.error;
    EXPECT_EQ(history->position(), before + 1);
    EXPECT_EQ(levels::levelsOf(scene, world), (std::vector<Entity>{b, c, a})) << "dropped past c: last";
    EXPECT_EQ(xs(world), (std::vector<float>{0, 100, 200}));
    EXPECT_EQ(scene->getComponent<Transform>(a).position.x, 200.0f);

    ASSERT_TRUE(history->undo());
    EXPECT_EQ(levels::levelsOf(scene, world), (std::vector<Entity>{a, b, c}));
    EXPECT_EQ(scene->getComponent<Transform>(a).position.x, 0.0f);
    EXPECT_EQ(scene->getComponent<Transform>(b).position.x, 100.0f);
}

TEST_F(LevelEditTest, TheMenusMakeLevelsWhereTheSelectionSays) {
    const Entity world = makeWorld(LevelLayout::Free);
    const Entity first = levels::levelsOf(scene, world)[0];
    // a Level selected: one beside it (east), same size
    const Entity beside = leveledit::createLevelFromMenu(project.get(), sceneId, first, false);
    ASSERT_NE(beside, NULL_ENTITY);
    EXPECT_EQ(levels::worldOf(scene, beside), world);
    EXPECT_EQ(levels::localBox(scene, beside), (levels::LevelBox{320, 0, 320, 180, 0}));
    // the World selected: beside its last Level
    const Entity next = leveledit::createLevelFromMenu(project.get(), sceneId, world, false);
    EXPECT_EQ(levels::localBox(scene, next).x, 640.0f);
    EXPECT_EQ(project->getSelectedEntities(sceneId), (std::vector<Entity>{next}));
    ASSERT_TRUE(history->undo());
    EXPECT_FALSE(scene->isEntityCreated(next));
}

TEST_F(LevelEditTest, AnObjectLayerGoesUnderAGrid) {
    const Entity grid = scene->createEntity();
    scene->addComponent<Transform>(grid);
    scene->addComponent<GridComponent>(grid, GridComponent());
    sceneProject->entities.push_back(grid);
    const Entity layer = scene->createEntity();
    scene->addComponent<Transform>(layer);
    scene->addEntityChild(grid, layer, false);
    sceneProject->entities.push_back(layer);

    const Entity objects = leveledit::createObjectLayer(project.get(), sceneId, layer, false);
    ASSERT_NE(objects, NULL_ENTITY);
    EXPECT_EQ(scene->getComponent<Transform>(objects).parent, grid) << "under the nearest Grid above the selection";
    EXPECT_EQ(scene->getComponent<ObjectLayerComponent>(objects).snap, ObjectSnap::CellCenter);

    const size_t before = history->position();
    const Entity alone = leveledit::createObjectLayer(project.get(), sceneId, NULL_ENTITY, false);
    ASSERT_NE(alone, NULL_ENTITY);
    const Entity madeGrid = scene->getComponent<Transform>(alone).parent;
    EXPECT_TRUE(scene->findComponent<GridComponent>(madeGrid)) << "no Grid: a new one";
    EXPECT_EQ(history->position(), before + 1);
    ASSERT_TRUE(history->undo());
    EXPECT_FALSE(scene->isEntityCreated(alone));
    EXPECT_FALSE(scene->isEntityCreated(madeGrid));
}

TEST_F(LevelEditTest, ALevelMadeAPrefabKeepsItsRectangleAndNeighbours) {
    // R64, AC14: one file per Level
    const Entity world = makeWorld(LevelLayout::Free);
    const Entity a = levels::levelsOf(scene, world)[0];
    const Entity b = addLevel(world, Vector2(320, 180), Vector2(320, 0));
    const Entity crate = scene->createEntity();
    scene->setEntityName(crate, "Crate");
    scene->addComponent<Transform>(crate);
    scene->addEntityChild(b, crate, false);
    sceneProject->entities.push_back(crate);
    updateWorldTransforms(*scene);
    const levels::LevelBox boxBefore = levels::worldBox(scene, b);
    ASSERT_EQ(levels::neighboursOf(scene, a).size(), 1u);

    fs::create_directories(dir.path() / "levels");
    ASSERT_TRUE(history->addCommandNoMerge(new CreatePrefabCmd(project.get(), sceneId, fs::path("levels") / "Room.prefab",
                                                               Stream::encodeEntity(b, scene, project.get(), sceneProject))));
    ASSERT_TRUE(project->isPrefabInstanceRoot(sceneId, b));
    updateWorldTransforms(*scene);
    EXPECT_EQ(levels::worldBox(scene, b), boxBefore);
    std::vector<levels::LevelNeighbourOf> neighbours = levels::neighboursOf(scene, a);
    ASSERT_EQ(neighbours.size(), 1u);
    EXPECT_EQ(neighbours[0].level, b);
    EXPECT_EQ(neighbours[0].side, levels::LevelSide::East);

    // imported again from its file (what an Apply does to every instance)
    ASSERT_TRUE(project->reimportPrefabInstance(sceneProject, b, YAML::Node()));
    updateWorldTransforms(*scene);
    EXPECT_EQ(levels::worldBox(scene, b), boxBefore);
    neighbours = levels::neighboursOf(scene, a);
    ASSERT_EQ(neighbours.size(), 1u);
    EXPECT_EQ(neighbours[0].side, levels::LevelSide::East);
    EXPECT_EQ(levels::levelOf(scene, scene->findEntity("Crate", b)), b) << "its content is still its own";
}

}  // namespace LevelEditTest_cpp
