// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// T5 AC23, AC34: the tree delta's undo: small in memory, one stroke one step, Esc cancels, and a convert
// is one step with its host.

#include "Project.h"
#include "Scene.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/TreeEditCmd.h"
#include "support/QueuedEditorHost.h"
#include "foliage/FoliageOpRunner.h"
#include "component/TerrainComponent.h"
#include "object/Terrain.h"
#include "subsystem/FoliageSystem.h"
#include "AppSettings.h"
#include "Engine.h"
#include "support/EditorTestSupport.h"
#include "jobs/JobSystem.h"
#include "jobs/Primitives.h"
#include "terrain/FoliageOps.h"
#include "terrain/FoliageTypes.h"
#include "terrain/TreeStore.h"

#include <gtest/gtest.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include "support/PosixCompat.h"
#include <memory>
#include <vector>

namespace TreeEditCmdTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::terraincore;
namespace fs = std::filesystem;

namespace {

    // one headless project for this file (a second Engine::systemInit would crash the tree)
    struct TreeEditCmdHeadless {
        bool ready = false;
        fs::path dir;
        std::unique_ptr<Project> project;
    };

    TreeEditCmdHeadless& treeEditCmdHeadless() {
        static TreeEditCmdHeadless h = []() {
            TreeEditCmdHeadless out;
            const fs::path root = fs::temp_directory_path() / ("jasper-tree-edit-test-" + std::to_string(::getpid()));
            fs::remove_all(root);
            fs::create_directories(root / "config");
            setenv("XDG_CONFIG_HOME", (root / "config").c_str(), 1);
            out.dir = root / "project";
            fs::create_directories(out.dir / ".jasperengine");
            fs::create_directories(out.dir / "assets");
            std::ofstream(out.dir / "project.yaml") << "name: trees\nassetsDir: assets\n";
            AppSettings::initialize();
            out.project.reset(new Project());
            editor::test::useProjectPaths(out.project.get());
            Engine::pauseGameEvents(true);
            Engine::setAsyncLoading(false);
            out.ready = out.project->loadProject(out.dir, false);
            return out;
        }();
        if (h.project) editor::test::useProjectPaths(h.project.get());
        return h;
    }

    struct TreeScene {
        Project& project;
        uint32_t sceneId = NULL_PROJECT_SCENE;
        std::unique_ptr<Terrain> terrainObject;
        Entity entity = NULL_ENTITY;
        FoliageSystem* foliage = nullptr;
        std::shared_ptr<TreeStore> store;

        TreeScene(): project(*treeEditCmdHeadless().project) {
            EXPECT_TRUE(treeEditCmdHeadless().ready) << "the test project did not load";
            if (SceneProject* current = project.getSelectedScene()) current->isModified = false;
            std::string error;
            sceneId = project.createSceneNow("Trees", SceneType::SCENE_3D, {}, false, UnsavedChoice::Discard, &error);
            EXPECT_NE(sceneId, NULL_PROJECT_SCENE) << error;
            Scene* scene = project.getScene(sceneId)->scene;
            terrainObject = std::make_unique<Terrain>(scene);
            entity = terrainObject->getEntity();
            TerrainComponent& terrain = scene->getComponent<TerrainComponent>(entity);
            terrain.terrainSize = 128.0f;
            TerrainTreePrototype prototype;
            prototype.id = 1;
            prototype.meshPath = AssetRef("tree.obj");
            terrain.treePrototypes.push_back(prototype);
            foliage = scene->getSystem<FoliageSystem>().get();
            foliage->update(0.0);
            store = foliage->getOrCreateTreeStore(entity);
            EXPECT_NE(store, nullptr) << "the Terrain has no foliage region";
        }

        // what a brush stamp makes
        TreeDelta stamp(int count, float at) {
            if (!store) return TreeDelta();
            std::vector<TreeRecord> records;
            for (int i = 0; i < count; i++) {
                TreeRecord record{};
                record.u = at + static_cast<float>(i) * 0.001f;
                record.v = 0.5f;
                record.scale = 1.0f;
                record.rotation[3] = 32767;
                record.prototypeId = 1;
                record.heightRatio = 128;
                records.push_back(record);
            }
            TreeDelta delta;
            store->apply({}, records, {}, &delta);
            return delta;
        }
    };

}

TEST(TreeEditCmdTests, DeltaMemoryIsSmall) {
    TreeScene scene;
    // a few thousand records in the store; a stamp of 8 keeps 8
    scene.stamp(5000, 0.2f);
    TreeEditCmd command(&scene.project, scene.sceneId, scene.entity, "Paint Trees", scene.stamp(8, 0.7f));
    EXPECT_LE(command.memoryBytes(), sizeof(TreeEditCmd) + 64 + 8 * (sizeof(TreeRecord) + 16)) << "only the delta, not the store";
}

// The records come back byte for byte; the file's next id does not go back (R22: ids are never reused),
// so an undone stamp's ids stay spent and its redo brings the same ids back
TEST(TreeEditCmdTests, UndoAndRedoRestoreTheRecords) {
    TreeScene scene;
    scene.stamp(3, 0.2f);
    const auto bytesOf = [&scene]() {
        std::vector<uint8_t> bytes;
        for (const TreeRecord& record : scene.store->records()) {
            const uint8_t* raw = reinterpret_cast<const uint8_t*>(&record);
            bytes.insert(bytes.end(), raw, raw + sizeof(TreeRecord));
        }
        return bytes;
    };
    const std::vector<uint8_t> before = bytesOf();
    TreeEditCmd command(&scene.project, scene.sceneId, scene.entity, "Paint Trees", scene.stamp(8, 0.7f));
    const std::vector<uint8_t> after = bytesOf();
    ASSERT_NE(before, after);
    command.undo();
    EXPECT_EQ(bytesOf(), before);
    ASSERT_TRUE(command.execute());
    EXPECT_EQ(bytesOf(), after);
}

TEST(TreeEditCmdTests, StrokeMergesAndEscCancels) {
    TreeScene scene;
    const size_t start = scene.store->size();
    TreeEditCmd first(&scene.project, scene.sceneId, scene.entity, "Paint Trees", scene.stamp(4, 0.2f), 11);
    TreeEditCmd second(&scene.project, scene.sceneId, scene.entity, "Paint Trees", scene.stamp(4, 0.3f), 11);
    TreeEditCmd otherStroke(&scene.project, scene.sceneId, scene.entity, "Paint Trees", scene.stamp(4, 0.4f), 12);

    EXPECT_TRUE(second.mergeWith(&first)) << "one stroke is one step";
    EXPECT_FALSE(otherStroke.mergeWith(&second));

    // Esc takes the whole stroke back
    otherStroke.undo();
    second.undo();
    EXPECT_EQ(scene.store->size(), start);
}

TEST(TreeEditCmdTests, ConvertHostIsOneUndoStep) {
    TreeScene scene;
    int hostRuns = 0;
    int hostUndos = 0;
    TreeEditCmd command(&scene.project, scene.sceneId, scene.entity, "Convert to Trees", scene.stamp(6, 0.5f));
    command.alongside = [&](bool undone) {
        (undone ? hostUndos : hostRuns)++;
    };
    const size_t after = scene.store->size();
    command.undo();
    EXPECT_EQ(hostUndos, 1);
    EXPECT_EQ(scene.store->size(), after - 6);
    ASSERT_TRUE(command.execute());
    EXPECT_EQ(hostRuns, 1);
    EXPECT_EQ(scene.store->size(), after);
}

namespace {

    Op treeEditPlaceOneTree() {
        Op op;
        op.type = OpType::Registered;
        op.registeredName = "place_trees";
        op.params.kind = OpParam::Kind::Object;
        OpParam prototype;
        prototype.kind = OpParam::Kind::Number;
        OpParam point;
        point.kind = OpParam::Kind::List;
        point.items.resize(2);
        for (OpParam& coordinate : point.items) coordinate.kind = OpParam::Kind::Number;
        OpParam points;
        points.kind = OpParam::Kind::List;
        points.items.push_back(point);
        op.params.fields.emplace_back("prototype", prototype);
        op.params.fields.emplace_back("points", points);
        return op;
    }

    FoliageOpRunner::Request treeEditRequest(const TreeScene& scene, std::vector<Op> ops) {
        FoliageOpRunner::Request request;
        request.sceneId = scene.sceneId;
        request.terrain = scene.entity;
        request.ops = std::move(ops);
        request.undoName = "Paint Trees";
        return request;
    }

    // An op that holds the work until the test has cancelled, then ends without failing, as a
    // detail-layer scatter that sees the stop does: the list goes on and its result stays ok
    bool treeEditGateEntered = false;
    jobs::Event treeEditGateReleased;

    void treeEditGateApply(OpContext&, const Op&, OpEntry&) {
        getEditorHost().enqueueMainThreadTask([]() { treeEditGateEntered = true; });
        treeEditGateReleased.wait();
    }

}

// An edit_terrain or Mass Place job lands through the editor's main-thread queue, which runs every loop
// and wakes an idle editor; nothing here draws a frame or calls FoliageOpRunner::updateAll itself
TEST(TreeEditCmdTests, OpRunnerLandsThroughTheMainThreadQueue) {
    TreeScene scene;
    registerFoliageOps();
    editor::test::QueuedEditorHost host;
    editor::test::HostScope scope(host);

    bool landed = false;
    FoliageOpRunner::Outcome outcome;
    std::shared_ptr<FoliageOpRunner> runner = FoliageOpRunner::start(&scene.project, treeEditRequest(scene, {treeEditPlaceOneTree()}), [&](const FoliageOpRunner::Outcome& done) {
        landed = true;
        outcome = done;
    });

    ASSERT_TRUE(host.waitForTask()) << "the job posted nothing to the editor's main-thread queue";
    host.processMainThreadTasks();
    EXPECT_TRUE(landed) << "the posted task did not land the result";
    EXPECT_TRUE(outcome.error.empty()) << outcome.error;
    EXPECT_EQ(outcome.treesAfter, 1);
}

// A Cancel after the work is done but before it lands wins: no tree, no undo step, and the outcome
// says cancelled (Mass Place's "Cancelled.", edit_terrain's "nothing changed")
TEST(TreeEditCmdTests, OpRunnerCancelBeforeLandingAppliesNothing) {
    TreeScene scene;
    registerFoliageOps();
    CommandHistory* history = CommandHandle::get(scene.sceneId);
    ASSERT_NE(history, nullptr);
    editor::test::QueuedEditorHost host;
    editor::test::HostScope scope(host);
    const size_t treesBefore = scene.store->size();
    const size_t stepsBefore = history->position();

    bool landed = false;
    FoliageOpRunner::Outcome outcome;
    std::shared_ptr<FoliageOpRunner> runner = FoliageOpRunner::start(&scene.project, treeEditRequest(scene, {treeEditPlaceOneTree()}), [&](const FoliageOpRunner::Outcome& done) {
        landed = true;
        outcome = done;
    });
    ASSERT_TRUE(host.waitForTask()) << "the job posted nothing to the editor's main-thread queue";
    runner->cancel();
    host.processMainThreadTasks();
    ASSERT_TRUE(landed);
    EXPECT_TRUE(outcome.cancelled);
    EXPECT_TRUE(outcome.error.empty()) << outcome.error;
    EXPECT_EQ(scene.store->size(), treesBefore) << "a cancelled run placed its trees";
    EXPECT_EQ(history->position(), stepsBefore) << "a cancelled run added an undo step";
}

// A Cancel after the run landed cannot take it back: it stays applied and is not reported cancelled
TEST(TreeEditCmdTests, OpRunnerCancelAfterLandingKeepsTheRun) {
    TreeScene scene;
    registerFoliageOps();
    CommandHistory* history = CommandHandle::get(scene.sceneId);
    ASSERT_NE(history, nullptr);
    editor::test::QueuedEditorHost host;
    editor::test::HostScope scope(host);
    const size_t treesBefore = scene.store->size();
    const size_t stepsBefore = history->position();

    int landings = 0;
    FoliageOpRunner::Outcome outcome;
    std::shared_ptr<FoliageOpRunner> runner = FoliageOpRunner::start(&scene.project, treeEditRequest(scene, {treeEditPlaceOneTree()}), [&](const FoliageOpRunner::Outcome& done) {
        landings++;
        outcome = done;
    });
    ASSERT_TRUE(host.waitForTask()) << "the job posted nothing to the editor's main-thread queue";
    host.processMainThreadTasks();
    runner->cancel();
    FoliageOpRunner::updateAll();
    EXPECT_EQ(landings, 1);
    EXPECT_FALSE(outcome.cancelled);
    EXPECT_TRUE(outcome.error.empty()) << outcome.error;
    EXPECT_EQ(scene.store->size(), treesBefore + 1);
    EXPECT_EQ(history->position(), stepsBefore + 1);
}

// A Cancel while the list runs, taken by an op that ends without failing, leaves an ok result of the
// ops around it: none of it lands
TEST(TreeEditCmdTests, OpRunnerCancelMidListAppliesNothing) {
    TreeScene scene;
    registerFoliageOps();
    // the hold needs the work on a worker: inline, start() would wait on the gate itself
    ASSERT_FALSE(jobs::system().isSingleThreaded()) << "needs job workers (JE_JOB_WORKERS is 0?)";
    CommandHistory* history = CommandHandle::get(scene.sceneId);
    ASSERT_NE(history, nullptr);
    ASSERT_TRUE(registerOp("test_tree_edit_gate", nullptr, treeEditGateApply));
    treeEditGateEntered = false;
    treeEditGateReleased.reset();
    editor::test::QueuedEditorHost host;
    editor::test::HostScope scope(host);
    const size_t treesBefore = scene.store->size();
    const size_t stepsBefore = history->position();

    Op gate;
    gate.type = OpType::Registered;
    gate.registeredName = "test_tree_edit_gate";
    gate.params.kind = OpParam::Kind::Object;
    bool landed = false;
    FoliageOpRunner::Outcome outcome;
    std::shared_ptr<FoliageOpRunner> runner = FoliageOpRunner::start(&scene.project, treeEditRequest(scene, {gate, treeEditPlaceOneTree()}), [&](const FoliageOpRunner::Outcome& done) {
        landed = true;
        outcome = done;
    });
    const bool entered = host.runUntil(treeEditGateEntered);
    runner->cancel();
    treeEditGateReleased.set();
    const bool posted = host.waitForTask();
    host.processMainThreadTasks();
    unregisterOp("test_tree_edit_gate");

    ASSERT_TRUE(entered) << "the list never reached the gate";
    ASSERT_TRUE(posted) << "the job posted nothing to the editor's main-thread queue";
    ASSERT_TRUE(landed);
    EXPECT_TRUE(outcome.result.ok) << "the list ran on past the stop: " << outcome.result.error;
    EXPECT_EQ(outcome.treesAfter, static_cast<int64_t>(treesBefore) + 1) << "place_trees ran after the stop";
    EXPECT_TRUE(outcome.cancelled);
    EXPECT_TRUE(outcome.error.empty()) << outcome.error;
    EXPECT_EQ(scene.store->size(), treesBefore) << "a cancelled run placed its trees";
    EXPECT_EQ(history->position(), stepsBefore) << "a cancelled run added an undo step";
}

}  // namespace TreeEditCmdTest_cpp
