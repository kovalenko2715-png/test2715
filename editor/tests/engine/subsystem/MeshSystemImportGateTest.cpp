// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A model whose FBX import is queued or running waits (spec S98 REQ-33): MeshSystem asks the
// editor's import gate before it loads an FBX model, logs nothing while the import is pending, and
// loads (here: fails as before, the file being absent) once retryFailedModelLoads runs it after the
// import ends. Without a gate (a game) nothing is asked.
//
// And a model whose cook changes its geometry (an import Scale Factor) waits for that cook (#1138):
// its source loaded meanwhile drew it at another size and gave its meshes the bounds a save wrote.

#include <gtest/gtest.h>

#include "LogCapture.h"
#include "support/EditorTestSupport.h"
#include "support/ModelFixtures.h"
#include "support/TestTempDir.h"

#include "Project.h"
#include "model/ModelCookQueue.h"
#include "util/FbxImporter.h"

#include "Engine.h"
#include "Scene.h"
#include "System.h"
#include "component/ModelComponent.h"
#include "object/Model.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/RenderSystem.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace MeshSystemImportGateTest_cpp {

using namespace jasperengine;

namespace {

    class MeshSystemImportGate : public ::testing::Test {
    protected:
        static void SetUpTestSuite() {
            editor::test::ensureEngine();
        }
        // a synchronous load fails at once (an asynchronous one later): the failure is seen in the test
        void SetUp() override {
            wasAsync = Engine::isAsyncLoading();
            Engine::setAsyncLoading(false);
        }
        void TearDown() override {
            MeshSystem::setModelImportGate(nullptr);
            Engine::setAsyncLoading(wasAsync);
        }
        bool wasAsync = false;
    };

    namespace fs = std::filesystem;

    // a triangle 1 wide and 2 high, as a .glb
    std::vector<uint8_t> triangleGlb() {
        editor::test::GltfBuild build;
        const size_t positions = build.addFloats({0, 0, 0, 1, 0, 0, 0, 2, 0}, 3, 34962 /* ARRAY_BUFFER */, true);
        const size_t indices = build.addIndices({0, 1, 2}, 5123 /* UNSIGNED_SHORT */);
        nlohmann::ordered_json primitive = {{"attributes", {{"POSITION", positions}}}, {"indices", indices}};
        build.json["meshes"] = nlohmann::ordered_json::array({{{"name", "Tri"}, {"primitives", nlohmann::ordered_json::array({primitive})}}});
        build.json["nodes"] = nlohmann::ordered_json::array({{{"name", "Tri"}, {"mesh", 0}}});
        build.json["scenes"] = nlohmann::ordered_json::array({{{"nodes", {0}}}});
        build.json["scene"] = 0;
        return build.glb();
    }

    void writeModel(const fs::path& assets, const std::string& name, const std::vector<uint8_t>& bytes, const std::string& scaleFactor,
                    const std::string& guid) {
        std::ofstream(assets / "models" / name, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), (std::streamsize)bytes.size());
        std::ofstream meta(assets / "models" / (name + ".meta"));
        meta << "metaVersion: 1\nguid: " << guid << "\n";
        if (!scaleFactor.empty()) meta << "import:\n  modelImporter:\n    version: 1\n    scaleFactor: " << scaleFactor << "\n";
    }

}

TEST_F(MeshSystemImportGate, APendingImportWaitsWithoutAnError) {
    std::atomic<bool> pending{true};
    std::atomic<int> asked{0};
    MeshSystem::setModelImportGate([&](const std::string& filename) {
        asked++;
        return pending.load() && filename == "models/importing.fbx";
    });

    Scene scene;
    Model model(&scene);
    ModelComponent& component = model.getComponent<ModelComponent>();
    component.filename = "models/importing.fbx";
    component.needUpdateModel = true;

    jasperengine::test::LogCapture log;
    scene.getSystem<MeshSystem>()->update(0);
    EXPECT_EQ(log.count(D_LOG_ERROR, "Model file not found"), 0u) << log.describeErrors();
    EXPECT_EQ(log.count(D_LOG_ERROR, "not retrying"), 0u) << log.describeErrors();
    EXPECT_FALSE(model.getComponent<ModelComponent>().needUpdateModel) << "it waits for the retry, not every frame";
    EXPECT_GE(asked.load(), 1);

    // the import ended (it failed: no file): the retry loads it, and the failure is reported as before
    pending = false;
    scene.getSystem<MeshSystem>()->retryFailedModelLoads("models/importing.fbx");
    EXPECT_TRUE(model.getComponent<ModelComponent>().needUpdateModel);
    scene.getSystem<MeshSystem>()->update(0);
    EXPECT_EQ(log.count(D_LOG_ERROR, "not retrying"), 1u) << log.describeErrors();
}

TEST_F(MeshSystemImportGate, OnlyFbxModelsAreAsked) {
    std::atomic<int> asked{0};
    MeshSystem::setModelImportGate([&](const std::string&) {
        asked++;
        return true;
    });
    EXPECT_FALSE(MeshSystem::isModelImportPending("models/box.gltf"));
    EXPECT_EQ(asked.load(), 0);
    EXPECT_TRUE(MeshSystem::isModelImportPending("models/Rock.FBX"));
    EXPECT_EQ(asked.load(), 1);

    MeshSystem::setModelImportGate(nullptr);
    EXPECT_FALSE(MeshSystem::isModelImportPending("models/Rock.fbx")) << "no gate: a game asks nothing";
}

// #1138: in the editor a model loads its cooked file once its cook lands, its source until then. A
// Scale Factor is the cook's, so the source drew the model 1/Scale Factor its size, picked and
// measured it so, and gave its meshes the bounds a save wrote (the room's furniture x0.01 ... x200).
// It waits for its cook instead, counted as loading; one whose cook keeps its geometry loads its
// source at once, and a cook that fails or is cancelled lets the source load as before.
TEST_F(MeshSystemImportGate, AModelWaitsForTheCookThatGivesItItsSize) {
    jasperengine::test::TestTempDir dir{"mesh-cook-gate"};
    const fs::path assets = dir.path() / "assets";
    fs::create_directories(assets / "models");
    fs::create_directories(dir.path() / ".jasperengine");
    std::ofstream(dir.path() / "project.yaml") << "name: cookgate\nassetsDir: assets\n";
    const std::vector<uint8_t> triangle = triangleGlb();
    writeModel(assets, "scaled.glb", triangle, "100", "6c1f0e2a9b8d4c3e8f7a6b5c4d3e2f10");
    writeModel(assets, "plain.glb", triangle, "", "6c1f0e2a9b8d4c3e8f7a6b5c4d3e2f11");
    writeModel(assets, "broken.glb", {'n', 'o', 't', ' ', 'a', ' ', 'g', 'l', 'b'}, "100", "6c1f0e2a9b8d4c3e8f7a6b5c4d3e2f12");
    writeModel(assets, "cancelled.glb", triangle, "2", "6c1f0e2a9b8d4c3e8f7a6b5c4d3e2f13");
    writeModel(assets, "detached.glb", triangle, "100", "6c1f0e2a9b8d4c3e8f7a6b5c4d3e2f14");

    auto project = std::make_unique<editor::Project>();
    project->setSkipProjectLock(true);
    editor::test::useProjectPaths(project.get());
    ASSERT_TRUE(project->loadProject(dir.path(), false));
    project->getAssetIndex().waitUntilReady();
    // loads finish within the frame (loading the project turns asynchronous loading on)
    Engine::setAsyncLoading(false);
    editor::ModelCookQueue& queue = editor::ModelCookQueue::get();
    queue.attach(project.get());

    jasperengine::test::LogCapture log;
    Scene scene;
    auto modelOf = [&scene](const char* filename) {
        auto model = std::make_unique<Model>(&scene);
        model->getComponent<ModelComponent>().filename = filename;
        model->getComponent<ModelComponent>().needUpdateModel = true;
        return model;
    };
    std::shared_ptr<MeshSystem> meshes = scene.getSystem<MeshSystem>();
    auto waits = [](const std::unique_ptr<Model>& model) { return model->getComponent<ModelComponent>().needUpdateModel; };

    // a cook the status bar cancels lets the source load at its own size, as before
    std::unique_ptr<Model> cancelled = modelOf("models/cancelled.glb");
    meshes->update(0);
    EXPECT_TRUE(waits(cancelled)) << "it waits for its cook (Scale Factor 2)";
    queue.cancelAll();
    meshes->update(0);
    EXPECT_FALSE(waits(cancelled)) << "a cancelled cook opens the gate";
    EXPECT_EQ(cancelled->getVerticesAABB().getMaximum(), Vector3(1, 2, 0));

    // no cook has run yet (nothing pumped the queue)
    std::unique_ptr<Model> scaled = modelOf("models/scaled.glb");
    std::unique_ptr<Model> plain = modelOf("models/plain.glb");
    std::unique_ptr<Model> broken = modelOf("models/broken.glb");
    meshes->update(0);
    EXPECT_TRUE(waits(scaled)) << "it waits for its cook, still to load";
    EXPECT_EQ(scaled->getVerticesAABB().getMaximum(), Vector3::ZERO) << "not its source, 1/100 of its size";
    EXPECT_FALSE(waits(plain)) << "a cook that keeps the geometry is not waited for";
    EXPECT_EQ(plain->getVerticesAABB().getMaximum(), Vector3(1, 2, 0));
    EXPECT_TRUE(waits(broken)) << "its cook has not failed yet";
    meshes->update(0);
    EXPECT_TRUE(waits(scaled)) << "asked again each frame until it lands";
    scene.setEntityName(scaled->getEntity(), "Scaled");
    const std::vector<std::string> notLoaded = scene.getSystem<RenderSystem>()->describeNotLoaded();
    EXPECT_NE(std::find(notLoaded.begin(), notLoaded.end(), "Scaled (mesh)"), notLoaded.end())
        << "it counts as loading, so a capture or a ready check waits for it";

    // a hot reload's parse of the source lands in the pool before the cook (the order a reload of the
    // file in that window gives): the model is still never built from it
    MeshSystem::adoptModelReload(MeshSystem::parseModelForReload("models/scaled.glb"));

    // the cooks end (the broken one fails), a frame at a time: in no frame does the model have its
    // source's size; then the cooked model at its size, the broken one's source as before (its load fails)
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
    int frames = 0;
    while ((waits(scaled) || queue.isPending("models/broken.glb", editor::ModelFamily::Desktop)) &&
           std::chrono::steady_clock::now() < deadline) {
        queue.waitFor({"models/scaled.glb", "models/broken.glb"}, {editor::ModelFamily::Desktop}, 0.01);
        meshes->update(0);
        frames++;
        const Vector3 shown = scaled->getVerticesAABB().getMaximum();
        if (!(shown == Vector3::ZERO || std::abs(shown.x - 100.0f) < 1e-3f)) {
            ADD_FAILURE() << "frame " << frames << ": the model has its source's size (" << shown.x << ", " << shown.y << ")";
            break;
        }
    }
    EXPECT_FALSE(waits(scaled));
    const Vector3 cooked = scaled->getVerticesAABB().getMaximum();
    EXPECT_NEAR(cooked.x, 100.0f, 1e-3f);
    EXPECT_NEAR(cooked.y, 200.0f, 1e-3f);
    EXPECT_FALSE(waits(broken)) << "a failed cook opens the gate: its source loaded (and failed)";

    // no cook queue (a tool without one): nothing waits
    queue.attach(nullptr);
    std::unique_ptr<Model> detached = modelOf("models/detached.glb");
    meshes->update(0);
    EXPECT_FALSE(waits(detached));
    EXPECT_EQ(detached->getVerticesAABB().getMaximum(), Vector3(1, 2, 0));

    detached.reset();
    scaled.reset();
    plain.reset();
    broken.reset();
    cancelled.reset();
    editor::test::closeProject(*project);
    // useProjectPaths registered it: the tests' end releases it (deleted now, that would read freed memory)
    (void)project.release();
}

// #1138's follow-up: every second the editor checks the open scenes' FBX files for a change
// (Project::refreshFbxImports). A check of a current import is no import: the model's reload is not
// pending meanwhile, so get_model_info.loading (Project::isModelReloadPending) does not say true
// for a frame each second; a request is pending at once.
TEST_F(MeshSystemImportGate, ACheckOfACurrentImportIsNoPendingReload) {
    jasperengine::test::TestTempDir dir{"model-import-check"};
    const fs::path assets = dir.path() / "assets";
    fs::create_directories(assets / "models");
    fs::create_directories(dir.path() / ".jasperengine");
    std::ofstream(dir.path() / "project.yaml") << "name: importcheck\nassetsDir: assets\n";
    const fs::path fbx = assets / "models" / "rig.fbx";
    fs::copy_file(editor::test::fixture("rigged_cube.fbx"), fbx);

    // useProjectPaths keeps a pointer until global teardown, including on an assertion failure.
    static std::vector<std::unique_ptr<editor::Project>> projects;
    auto& project = projects.emplace_back(std::make_unique<editor::Project>());
    project->setSkipProjectLock(true);
    editor::test::useProjectPaths(project.get());
    ASSERT_TRUE(project->loadProject(dir.path(), false));
    project->getAssetIndex().waitUntilReady();
    // The test host treats every thread as the main one, so importFbxModel would only queue the
    // file. Drain the initial import, including any request made when the project opened.
    std::thread([&]() { project->importFbxModels(); }).join();
    ASSERT_EQ(editor::FbxImporter::getState(fbx, project->getImportedModelPath(fbx), assets), editor::FbxImporter::State::UpToDate);
    ASSERT_FALSE(project->getModelImportProgress().active);

    editor::SceneProject* sceneProject = project->getScene(project->getSelectedSceneId());
    ASSERT_NE(sceneProject, nullptr);
    ASSERT_NE(sceneProject->scene, nullptr);
    const Entity entity = sceneProject->scene->createUserEntity();
    sceneProject->scene->addComponent<ModelComponent>(entity);
    sceneProject->scene->getComponent<ModelComponent>(entity).filename = "models/rig.fbx";
    sceneProject->entities.push_back(entity);

    // the import's reload applied (no copy loaded it) and the scenes' FBX files checked: the check is queued
    project->refreshFbxImports();
    ASSERT_TRUE(project->getModelImportProgress().active) << "the periodic check must be queued";
    EXPECT_FALSE(project->isModelReloadPending("models/rig.fbx")) << "a check of a current import is no pending reload";
    EXPECT_FALSE(project->isModelImportPending(fbx));
    // A thumbnail requested after the reload can draw the current file while the check runs.
    EXPECT_EQ(project->requestModelImport(fbx, editor::Project::ModelImportRequest::Preview), editor::Project::ModelImport::Ready);
    EXPECT_FALSE(project->isModelImportPending(fbx));
    EXPECT_FALSE(project->isModelReloadPending("models/rig.fbx"));
    // a request is pending at once, though a check holds the file
    project->requestModelImport(fbx);
    EXPECT_TRUE(project->isModelImportPending(fbx));
    EXPECT_TRUE(project->isModelReloadPending("models/rig.fbx"));

    const fs::path first = assets / "models" / "new.fbx";
    fs::copy_file(fbx, first);
    EXPECT_EQ(project->requestModelImport(first, editor::Project::ModelImportRequest::Preview), editor::Project::ModelImport::Pending);
    EXPECT_TRUE(project->isModelImportPending(first));

    sceneProject->entities.erase(std::remove(sceneProject->entities.begin(), sceneProject->entities.end(), entity), sceneProject->entities.end());
    sceneProject->scene->destroyEntity(entity);
    editor::test::closeProject(*project);
}

}  // namespace MeshSystemImportGateTest_cpp
