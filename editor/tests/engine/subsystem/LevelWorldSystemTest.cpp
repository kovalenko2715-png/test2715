// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Level World in Play (docs/specs/S106-level-design.md AC15: R60-R62, R91, R93): a focus
// crossing three Levels of a row keeps active its Level and the neighbours within neighbourSteps
// at each step; a Level saved inactive stays inactive; a Level holding the focus as a descendant
// stays active wherever the focus stands; the events fire once each; Camera Follow's bounds follow
// the Level entered; streaming Off with nothing subscribed does no per-frame work; Stop
// (clearSubscriptions) gives back what it deactivated; and an editor scene in Edit mode changes
// nothing. A scene whose scheduled systems are off, LevelWorldSystem driven directly. The rules
// themselves are engine/tests/core/level/LevelWorldTest.cpp.

#include "Project.h"
#include "Scene.h"
#include "component/CameraComponent.h"
#include "component/CameraFollowComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "component/Transform.h"
#include "object/level/LevelWorld.h"
#include "object/level/WorldLevel.h"
#include "subsystem/LevelWorldSystem.h"
#include "subsystem/TransformPropagation.h"
#include "support/EditorTestSupport.h"
#include "support/TestTempDir.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace LevelWorldSystemTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    constexpr double DT = 1.0 / 60.0;

    class LevelWorldSystemTest : public ::testing::Test {
    protected:
        std::unique_ptr<Scene> scene;
        LevelWorldSystem* system = nullptr;
        Entity world = NULL_ENTITY;
        std::vector<Entity> row;
        Entity player = NULL_ENTITY;
        std::vector<std::string> events;

        void SetUp() override {
            // the scene's frames never run: the test drives the system and the transforms itself
            scene = std::make_unique<Scene>();
            system = scene->getSystem<LevelWorldSystem>().get();
            world = object(Vector3(0, 0, 0));
            LevelWorldComponent component;
            component.streaming = LevelStreaming::Neighbours;
            scene->addComponent<LevelWorldComponent>(world, component);
            // a row of five 100 x 100 Levels from x = 0
            for (int i = 0; i < 5; i++) row.push_back(level(100.0f * i, 0.0f));
            player = object(Vector3(50, 50, 0));
        }

        void TearDown() override {
            scene.reset();
        }

        Entity object(const Vector3& position, Entity parent = NULL_ENTITY) {
            const Entity entity = scene->createEntity();
            scene->addComponent<Transform>(entity);
            if (parent != NULL_ENTITY) scene->addEntityChild(parent, entity, false);
            Transform& transform = scene->getComponent<Transform>(entity);
            transform.position = position;
            transform.needUpdate = true;
            return entity;
        }

        Entity level(float x, float y) {
            const Entity entity = object(Vector3(x, y, 0), world);
            LevelComponent component;
            component.size = Vector2(100, 100);
            scene->addComponent<LevelComponent>(entity, component);
            return entity;
        }

        LevelWorldComponent& worldComponent() {
            return scene->getComponent<LevelWorldComponent>(world);
        }

        void moveTo(Entity entity, float x, float y) {
            Transform& transform = scene->getComponent<Transform>(entity);
            transform.position = Vector3(x, y, 0);
            transform.needUpdate = true;
        }

        void step() {
            updateWorldTransforms(*scene);
            system->update(DT);
        }

        // "AB..." : which Levels of the row are active
        std::string active() {
            std::string out;
            for (size_t i = 0; i < row.size(); i++) out += scene->isEntityActive(row[i]) ? static_cast<char>('A' + i) : '.';
            return out;
        }

        std::string nameOf(const WorldLevel& level) {
            for (size_t i = 0; i < row.size(); i++) {
                if (level.getEntity() == row[i]) return std::string(1, static_cast<char>('A' + i));
            }
            return level.getEntity() == NULL_ENTITY ? "nil" : "?";
        }

        void listen() {
            LevelWorldComponent& component = worldComponent();
            component.onLevelEntered.add("test", std::function<void(WorldLevel, WorldLevel)>([this](WorldLevel level, WorldLevel previous) {
                events.push_back("entered " + nameOf(level) + " from " + nameOf(previous));
            }));
            component.onLevelActivated.add("test", std::function<void(WorldLevel)>([this](WorldLevel level) {
                events.push_back("activated " + nameOf(level));
            }));
            component.onLevelDeactivated.add("test", std::function<void(WorldLevel)>([this](WorldLevel level) {
                events.push_back("deactivated " + nameOf(level));
            }));
        }

        std::vector<std::string> takeEvents() {
            std::vector<std::string> out;
            out.swap(events);
            return out;
        }
    };

}

TEST_F(LevelWorldSystemTest, TheActiveSetFollowsTheFocusAcrossThreeLevels) {
    worldComponent().focus = {player};
    listen();

    step();
    EXPECT_EQ(active(), "AB...") << "in A: A and its neighbour";
    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"deactivated C", "deactivated D", "deactivated E", "entered A from nil"}));

    moveTo(player, 150, 50);
    step();
    EXPECT_EQ(active(), "ABC..");
    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"activated C", "entered B from A"}));

    moveTo(player, 250, 50);
    step();
    EXPECT_EQ(active(), ".BCD.");
    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"activated D", "deactivated A", "entered C from B"}));

    // standing still: no evaluation, no event
    const uint64_t evaluations = system->getEvaluations();
    for (int i = 0; i < 5; i++) step();
    EXPECT_EQ(system->getEvaluations(), evaluations);
    EXPECT_TRUE(takeEvents().empty());
    EXPECT_EQ(LevelWorld(scene.get(), world).getCurrentLevel().getEntity(), row[2]);

    // two steps
    worldComponent().neighbourSteps = 2;
    worldComponent().dirty = true;
    step();
    EXPECT_EQ(active(), "ABCDE");
    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"activated A", "activated E"})) << "no Level entered: the focus did not move";
}

TEST_F(LevelWorldSystemTest, ALevelSavedInactiveStaysInactive) {
    worldComponent().focus = {player};
    scene->setEntityActive(row[1], false);
    step();
    EXPECT_EQ(active(), "A....") << "B was saved inactive: the world does not activate it";
    moveTo(player, 150, 50);
    step();
    EXPECT_EQ(active(), "A.C..") << "even with the focus in it";
    moveTo(player, 450, 50);
    step();
    EXPECT_EQ(active(), "...DE");
    moveTo(player, 50, 50);
    step();
    EXPECT_EQ(active(), "A....") << "never activated, whatever the steps";
}

TEST_F(LevelWorldSystemTest, ALevelHoldingTheFocusStaysActive) {
    // the player is A's child, standing over E: its Level is A, the one it belongs to
    const Entity child = object(Vector3(450, 50, 0), row[0]);
    worldComponent().focus = {child};
    step();
    EXPECT_EQ(active(), "AB...");
    EXPECT_EQ(worldComponent().currentLevel, row[0]);

    // a second focus elsewhere does not take A away either
    worldComponent().focus = {player, child};
    moveTo(player, 450, 50);
    worldComponent().dirty = true;
    step();
    EXPECT_EQ(active(), "AB.DE");
    EXPECT_EQ(worldComponent().currentLevel, row[4]) << "the current Level is the first focus's";
}

TEST_F(LevelWorldSystemTest, TheMainCameraIsTheDefaultFocusAndItsCameraFollowTakesTheBounds) {
    const Entity camera = object(Vector3(150, 50, 10));
    scene->addComponent<CameraComponent>(camera, CameraComponent());
    scene->setCamera(camera);
    CameraFollowComponent follow;
    follow.useBounds = false;
    scene->addComponent<CameraFollowComponent>(camera, follow);
    worldComponent().confineCamera = true;
    step();
    EXPECT_EQ(active(), "ABC..") << "no focus listed: the main camera";
    const CameraFollowComponent& bounds = scene->getComponent<CameraFollowComponent>(camera);
    EXPECT_TRUE(bounds.useBounds);
    EXPECT_EQ(bounds.boundsMin.x, 100.0f);
    EXPECT_EQ(bounds.boundsMin.y, 0.0f);
    EXPECT_EQ(bounds.boundsMax.x, 200.0f);
    EXPECT_EQ(bounds.boundsMax.y, 100.0f);
    EXPECT_LT(bounds.boundsMin.z, -1.0e6f) << "no limit along the view where it had no bounds";
    EXPECT_GT(bounds.boundsMax.z, 1.0e6f);

    moveTo(camera, 350, 50);
    step();
    EXPECT_EQ(scene->getComponent<CameraFollowComponent>(camera).boundsMin.x, 300.0f);
    EXPECT_EQ(scene->getComponent<CameraFollowComponent>(camera).boundsMax.x, 400.0f);
}

TEST_F(LevelWorldSystemTest, ACameraFollowingTheFocusTakesTheBoundsWithoutAMainCameraFollow) {
    const Entity follower = object(Vector3(0, 0, 10));
    CameraFollowComponent follow;
    follow.target = player;
    follow.useBounds = true;
    follow.boundsMin = Vector3(-1, -1, -5);
    follow.boundsMax = Vector3(1, 1, 5);
    scene->addComponent<CameraFollowComponent>(follower, follow);
    worldComponent().focus = {player};
    worldComponent().streaming = LevelStreaming::Off;
    worldComponent().confineCamera = true;
    moveTo(player, 250, 50);
    step();
    EXPECT_EQ(active(), "ABCDE") << "streaming Off deactivates nothing";
    const CameraFollowComponent& bounds = scene->getComponent<CameraFollowComponent>(follower);
    EXPECT_EQ(bounds.boundsMin, Vector3(200, 0, -5)) << "its own depth bounds kept";
    EXPECT_EQ(bounds.boundsMax, Vector3(300, 100, 5));
}

TEST_F(LevelWorldSystemTest, StreamingOffDoesNoPerFrameWork) {
    worldComponent().streaming = LevelStreaming::Off;
    worldComponent().focus = {player};
    for (int i = 0; i < 10; i++) {
        moveTo(player, 100.0f * (i % 5) + 50.0f, 50);
        step();
    }
    EXPECT_EQ(system->getFollowedUpdates(), 0u) << "R91: no follow, no work";
    EXPECT_EQ(system->getEvaluations(), 0u);
    EXPECT_EQ(worldComponent().lastWork, 0);
    EXPECT_EQ(active(), "ABCDE");

    // a subscriber makes it follow, for the events only
    listen();
    step();
    EXPECT_GT(system->getFollowedUpdates(), 0u);
    EXPECT_EQ(takeEvents(), (std::vector<std::string>{"entered E from nil"}));
    EXPECT_EQ(active(), "ABCDE");
}

TEST_F(LevelWorldSystemTest, TurningStreamingOffOrStoppingGivesTheLevelsBack) {
    worldComponent().focus = {player};
    step();
    ASSERT_EQ(active(), "AB...");
    LevelWorld(scene.get(), world).setStreaming(LevelStreaming::Off);
    step();
    EXPECT_EQ(active(), "ABCDE") << "streaming turned off: the Levels it deactivated are back";

    LevelWorld(scene.get(), world).setStreaming(LevelStreaming::Neighbours);
    LevelWorld(scene.get(), world).addFocus(player);
    listen();
    step();
    ASSERT_EQ(active(), "AB...");
    system->clearSubscriptions();
    EXPECT_EQ(active(), "ABCDE") << "Stop: the session's activations go";
    EXPECT_FALSE(worldComponent().onLevelEntered.hasSubscribers());
    EXPECT_TRUE(worldComponent().addedFocus.empty());
    EXPECT_TRUE(worldComponent().deactivated.empty());
}

TEST_F(LevelWorldSystemTest, ScriptFocusesAddAndRemove) {
    LevelWorld handle(scene.get(), world);
    handle.addFocus(player);
    moveTo(player, 450, 50);
    step();
    EXPECT_EQ(active(), "...DE");
    EXPECT_EQ(handle.getFocuses(), (std::vector<Entity>{player}));
    handle.removeFocus(player);
    step();
    EXPECT_EQ(active(), ".....") << "no focus left (and none listed): nothing to keep";
    EXPECT_TRUE(handle.getFocuses().empty());
}

TEST_F(LevelWorldSystemTest, BudgetsForThreeHundredLevels) {
    // R93: 300 Levels (20 x 15, the fixture's row of five the start of the first), a focus
    // standing still, then one crossing into the next Level
    for (int y = 0; y < 15; y++) {
        for (int x = (y == 0 ? 5 : 0); x < 20; x++) level(100.0f * x, 100.0f * y);
    }
    ASSERT_EQ(scene->getComponentArray<LevelComponent>()->size(), 300u);
    worldComponent().focus = {player};
    step();
    const int frames = 2000;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < frames; i++) system->update(DT);
    const double perFrameUs = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / frames;
    EXPECT_EQ(system->getEvaluations(), 1u) << "standing still evaluates nothing";

    moveTo(player, 150, 50);
    updateWorldTransforms(*scene);
    const auto change = std::chrono::steady_clock::now();
    system->update(DT);
    const double changeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - change).count();
    EXPECT_EQ(system->getEvaluations(), 2u);
    std::printf("[bench] LevelWorldSystem 300 Levels: %.2f us a frame standing still (budget 20), %.3f ms for a change of Level (budget 2)\n",
                perFrameUs, changeMs);
    if (const double slack = editor::test::perfSlack(); slack > 0.0) {
        EXPECT_LE(perFrameUs, 20.0 * slack);
        EXPECT_LE(changeMs, 2.0 * slack);
    }
}

namespace {

    class LevelWorldEditModeTest : public ::testing::Test {
    protected:
        jasperengine::test::TestTempDir dir{"level-world-edit"};
        std::unique_ptr<Project> project;
        SceneProject* sceneProject = nullptr;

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
        }

        void TearDown() override {
            if (project) editor::test::closeProject(*project);
        }
    };

}

TEST_F(LevelWorldEditModeTest, EditModeChangesNothing) {
    Scene* scene = sceneProject->scene;
    std::shared_ptr<LevelWorldSystem> system = scene->getSystem<LevelWorldSystem>();
    ASSERT_TRUE(system->isPaused()) << "the editor pauses Level Worlds in Edit mode";
    const Entity world = scene->createEntity();
    scene->addComponent<Transform>(world);
    LevelWorldComponent component;
    component.streaming = LevelStreaming::Neighbours;
    component.confineCamera = true;
    scene->addComponent<LevelWorldComponent>(world, component);
    std::vector<Entity> levels;
    for (int i = 0; i < 4; i++) {
        const Entity level = scene->createEntity();
        Transform transform;
        transform.position = Vector3(100.0f * i, 5000.0f, 0);
        scene->addComponent<Transform>(level, transform);
        scene->addEntityChild(world, level, false);
        scene->addComponent<LevelComponent>(level, LevelComponent());
        levels.push_back(level);
    }
    updateWorldTransforms(*scene);
    for (int i = 0; i < 5; i++) system->update(DT);
    for (Entity level : levels) EXPECT_TRUE(scene->isEntityActive(level)) << "every Level stays as authored";
    EXPECT_EQ(system->getFollowedUpdates(), 0u);
}

}  // namespace LevelWorldSystemTest_cpp
