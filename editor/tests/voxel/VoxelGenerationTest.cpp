// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// T6 R33, R37: a generated volume opened again holds what it held. A preset's base is rebuilt from the
// file's description; a base no description rebuilds goes in the file whole.

#include "VoxelTestScene.h"

#include "support/QueuedEditorHost.h"
#include "component/TerrainComponent.h"
#include "pool/TextureDataPool.h"
#include "voxel/VoxelGeneration.h"
#include "voxel/VoxelGenerationTask.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace VoxelGenerationTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::voxeltest;

namespace {

    // An editor's host that counts the main-thread tasks asked of it: each wakes a sleeping editor
    class CountingHost : public EditorHost {
    public:
        std::atomic<int> tasks{0};
        void enqueueMainThreadTask(std::function<void()> task) override {
            {
                std::lock_guard<std::mutex> lock(mutex);
                tasks++;
            }
            asked.notify_all();
            EditorHost::enqueueMainThreadTask(std::move(task));
        }
        // the task's worker asks for its wake only once it has ended: then the next poll finishes it
        bool waitForTask() {
            std::unique_lock<std::mutex> lock(mutex);
            return asked.wait_for(lock, std::chrono::seconds(60), [this]() { return tasks.load() > 0; });
        }

    private:
        std::mutex mutex;
        std::condition_variable asked;
    };

    class VoxelGenerate : public VoxelSceneTest {
    protected:
        // Generates on the fixture's volume, saves it, and reads the file back as a new asset
        std::shared_ptr<VoxelAsset> generateAndReopen(const VoxelGenerateRequest& request, uint64_t& generated) {
            VoxelGenerateResult result;
            const std::shared_ptr<VoxelGeneration> generation = VoxelGeneration::prepare(sceneProject->scene, owner, request, result);
            EXPECT_TRUE(generation && result.ok) << result.error << ": " << result.message;
            if (!generation) return nullptr;
            generation->run(nullptr, nullptr);
            EXPECT_TRUE(generation->finish(sceneProject->scene, nullptr).ok);
            generated = hash();
            std::string error;
            EXPECT_TRUE(saveVoxelAsset(*asset, &error)) << error;
            VoxelAssets::forget(assetPath);
            return VoxelAssets::acquire(assetPath);
        }
    };

}

TEST_F(VoxelGenerate, ReopenedPresetIsTheSame) {
    addVolume();
    for (const char* preset : {"caves", "overhangs"}) {
        VoxelGenerateRequest request;
        request.source = "preset";
        request.preset = preset;
        request.seed = 7;
        request.sizeScale = 0.75;
        request.keepEdits = false;
        uint64_t generated = 0;
        const std::shared_ptr<VoxelAsset> reopened = generateAndReopen(request, generated);
        ASSERT_NE(reopened, nullptr) << preset;
        ASSERT_NE(reopened->store, nullptr) << preset;
        EXPECT_TRUE(reopened->baseResolved) << preset;
        EXPECT_EQ(voxel::contentHash(*reopened->store), generated) << preset;
        // the next round works on the asset the system holds
        system->update(0.0);
        asset = system->getAsset(owner);
    }
}

TEST_F(VoxelGenerate, BaseNoDescriptionRebuildsIsStoredWhole) {
    addVolume();
    // a blend with a Terrain the volume is not attached to: nothing but the blocks can say what it was
    Scene* scene = sceneProject->scene;
    const Entity terrainEntity = scene->createEntity();
    scene->addComponent<Transform>(terrainEntity, {});
    Transform& transform = scene->getComponent<Transform>(terrainEntity);
    transform.position = Vector3(32.0f, 0.0f, 32.0f);
    transform.worldPosition = transform.position;
    transform.modelMatrix = Matrix4::translateMatrix(transform.position);
    std::vector<unsigned char> heights(64 * 64);
    for (size_t i = 0; i < heights.size(); i++) heights[i] = static_cast<unsigned char>(100 + (i * 7) % 40);
    TerrainComponent terrain;
    terrain.terrainSize = 64.0f;
    terrain.maxHeight = 60.0f;
    terrain.heightMap.setData("voxel-generate-height", TextureData(64, 64, static_cast<unsigned int>(heights.size()), ColorFormat::RED, 1, heights.data()));
    terrain.heightMap.setReleaseDataAfterLoad(false);
    scene->addComponent<TerrainComponent>(terrainEntity, terrain);

    VoxelGenerateRequest request;
    request.source = "terrain";
    request.terrain = terrainEntity;
    request.keepEdits = false;
    const uint64_t before = hash();
    uint64_t generated = 0;
    const std::shared_ptr<VoxelAsset> reopened = generateAndReopen(request, generated);
    EXPECT_NE(generated, before) << "the terrain's shape, not the solid ground it replaced";
    ASSERT_NE(reopened, nullptr);
    ASSERT_NE(reopened->store, nullptr);
    EXPECT_EQ(reopened->generator.kind, "baked");
    EXPECT_EQ(reopened->generator.otherKind, "terrain");
    EXPECT_TRUE(reopened->baseResolved);
    EXPECT_EQ(voxel::contentHash(*reopened->store), generated);
    TextureDataPool::remove("voxel-generate-height");
}

// The panel polls the task in its frames, which an idle editor does not draw: the finished worker asks
// for one
TEST_F(VoxelGenerate, FinishedTaskWakesAnIdleEditor) {
    addVolume();
    system->finishPendingWork();
    editor::test::QueuedEditorHost host;
    editor::test::HostScope scope(host);
    VoxelGenerationTask task;
    VoxelGenerateRequest request;
    request.source = "preset";
    request.preset = "caves";
    request.seed = 3;
    std::string error;
    ASSERT_TRUE(task.start(project.get(), sceneProject->id, owner, request, false, error)) << error;
    ASSERT_TRUE(host.waitForTask());
    host.processMainThreadTasks();
    VoxelGenerateResult result;
    ASSERT_TRUE(task.poll(result));
    EXPECT_TRUE(result.ok) << result.error;
}

// A Cancel after the worker ended but before the poll that finishes it wins: the volume, its version,
// its saved state and the undo history stay as they were, and the result says cancelled
TEST_F(VoxelGenerate, CancelBeforeThePollAppliesNothing) {
    addVolume();
    system->finishPendingWork();
    CommandHistory* history = CommandHandle::get(sceneProject->id);
    ASSERT_NE(history, nullptr);
    CountingHost host;
    EditorHost& previous = getEditorHost();
    setEditorHost(&host);
    const uint64_t hashBefore = hash();
    const uint64_t versionBefore = asset->store->version();
    const bool dirtyBefore = asset->dirty;
    const size_t stepsBefore = history->position();

    VoxelGenerationTask task;
    VoxelGenerateRequest request;
    request.source = "preset";
    request.preset = "caves";
    request.seed = 3;
    std::string error;
    ASSERT_TRUE(task.start(project.get(), sceneProject->id, owner, request, true, error)) << error;
    const bool ended = host.waitForTask();
    task.cancel();
    VoxelGenerateResult result;
    const bool finished = task.poll(result);
    setEditorHost(&previous);

    ASSERT_TRUE(ended) << "the worker never asked for the poll that finishes it";
    ASSERT_TRUE(finished);
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.error, "cancelled");
    EXPECT_EQ(hash(), hashBefore) << "a cancelled generation changed the volume";
    EXPECT_EQ(asset->store->version(), versionBefore) << "a cancelled generation bumped the store's version";
    EXPECT_EQ(asset->dirty, dirtyBefore) << "a cancelled generation marked the volume unsaved";
    EXPECT_EQ(history->position(), stepsBefore) << "a cancelled generation added an undo step";
}

// A Cancel after the poll applied it is too late: the result stays ok, and its one undo step puts the
// volume back
TEST_F(VoxelGenerate, CancelAfterThePollKeepsItsUndoStep) {
    addVolume();
    system->finishPendingWork();
    CommandHistory* history = CommandHandle::get(sceneProject->id);
    ASSERT_NE(history, nullptr);
    CountingHost host;
    EditorHost& previous = getEditorHost();
    setEditorHost(&host);
    const uint64_t hashBefore = hash();
    const size_t stepsBefore = history->position();

    VoxelGenerationTask task;
    VoxelGenerateRequest request;
    request.source = "preset";
    request.preset = "caves";
    request.seed = 3;
    std::string error;
    ASSERT_TRUE(task.start(project.get(), sceneProject->id, owner, request, true, error)) << error;
    const bool ended = host.waitForTask();
    VoxelGenerateResult result;
    const bool finished = task.poll(result);
    task.cancel();
    setEditorHost(&previous);

    ASSERT_TRUE(ended) << "the worker never asked for the poll that finishes it";
    ASSERT_TRUE(finished);
    EXPECT_TRUE(result.ok) << result.error << ": " << result.message;
    EXPECT_NE(hash(), hashBefore) << "the caves are not the solid ground they replaced";
    ASSERT_EQ(history->position(), stepsBefore + 1) << "the applied generation has no undo step";
    EXPECT_TRUE(history->undo());
    EXPECT_EQ(hash(), hashBefore);
}

}  // namespace VoxelGenerationTest_cpp
