// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// T6 R16-R20, R58: chunks, budgets and what a scene with no volume pays

#include "VoxelTestSupport.h"

#include "Engine.h"
#include "Scene.h"
#include "component/MeshComponent.h"
#include "component/Transform.h"
#include "component/VoxelVolumeComponent.h"
#include "object/voxel/GroundQuery.h"
#include "subsystem/VoxelSystem.h"
#include "io/AssetIOService.h"
#include "jobs/JobSystem.h"
#include "support/AllocationCounter.h"
#include "support/JobsTestUtil.h"
#include "../ecs/EcsTestUtil.h"

#include <gtest/gtest.h>

#include <functional>

namespace VoxelSystemTest_cpp {

using namespace jasperengine;
using namespace voxeltest;

namespace {

    class VoxelSystemFixture : public ::testing::Test {
    protected:
        std::unique_ptr<Scene> scene;
        std::shared_ptr<VoxelSystem> system;
        std::shared_ptr<VoxelAsset> asset;

        void SetUp() override {
            scene = std::make_unique<Scene>();
            test::disableSubSystems(*scene);
            scene->getScheduler().setEnabled("VoxelSystem", true);
            system = scene->getSystem<VoxelSystem>();
        }
        void TearDown() override {
            system.reset();
            scene.reset();
            asset.reset();
        }

        Entity volume(const VolumeDesc& desc, const std::string& name, VoxelQuality quality = VoxelQuality::High) {
            GeneratorDesc generator;
            generator.kind = "empty";
            asset = VoxelAssets::create(name, desc, generator, 1);
            asset->store->setBase(wavyBase(desc.dimensions.y * 0.5));
            const Entity entity = scene->createEntity();
            scene->addComponent<Transform>(entity, {});
            VoxelVolumeComponent component;
            component.volumeData.path = name;
            component.quality = quality;
            component.collision = false;
            scene->addComponent<VoxelVolumeComponent>(entity, component);
            return entity;
        }
    };

    // The process job system with `workers` workers and no reserve, restored at the end (with the
    // asset readers, which take it at start()). `before` runs first, while the pool its jobs ran
    // on is still up
    class UploadTestPool {
    public:
        UploadTestPool(int workers, std::function<void()> before): before(std::move(before)) {
            jobs::Config config;
            config.workers = workers;
            config.reserveForFrame = 0;
            restart(config);
        }
        ~UploadTestPool() {
            before();
            restart(jobs::Config{});
        }

    private:
        static void restart(const jobs::Config& config) {
            AssetIOService::instance().stop();
            jobs::shutdown();
            jobs::initialize(config);
            AssetIOService::instance().start();
        }
        std::function<void()> before;
    };

}

TEST_F(VoxelSystemFixture, UploadBudgetPerFrame) {
    // A frame meshes at most a job per worker but one, so the cap of 6 meshes is only reached
    // with enough workers: a 4-core runner (3 workers) never reaches it. Eight, whatever the host;
    // the scene is made again on them
    constexpr int WORKERS = 8;
    system.reset();
    scene.reset();
    const UploadTestPool pool(WORKERS, [this]() {
        system.reset();
        scene.reset();
    });
    testsupport::SingleBackgroundSlot background;
    SetUp();
    const Entity owner = volume(desc(256, 128, 256, 3), "mem://upload", VoxelQuality::Low);
    const VoxelTierSettings low = voxelTierSettings(VoxelTier::Low);
    bool hitMeshCap = false;
    for (int frame = 0; frame < 2000 && !system->isVolumeReady(owner); frame++) {
        scene->update(1.0 / 60.0);
        const VoxelStats stats = system->getStats(owner);
        EXPECT_LE(stats.uploadMeshesThisFrame, low.uploadMeshesPerFrame);
        // One mesh always goes, however big; beyond it the bytes hold
        if (stats.uploadMeshesThisFrame > 1) {
            EXPECT_LE(stats.uploadBytesThisFrame, low.uploadBytesPerFrame);
        }
        hitMeshCap = hitMeshCap || stats.uploadMeshesThisFrame == low.uploadMeshesPerFrame;
        background.drain();
    }
    EXPECT_TRUE(system->isVolumeReady(owner));
    EXPECT_TRUE(hitMeshCap);
}

TEST_F(VoxelSystemFixture, FirstSetBlocksIsAllLoaded) {
    const Entity owner = volume(desc(128, 64, 128, 3), "mem://first");
    int reported = 0;
    system->forEachLoading([&](Entity) { reported++; });
    EXPECT_EQ(reported, 1);
    EXPECT_FALSE(system->isVolumeReady(owner));
    system->finishPendingWork();
    scene->update(1.0 / 60.0);
    system->finishPendingWork();
    EXPECT_TRUE(system->isVolumeReady(owner));
    reported = 0;
    system->forEachLoading([&](Entity) { reported++; });
    EXPECT_EQ(reported, 0);
}

TEST_F(VoxelSystemFixture, ChunksAreOwnedAndNotInHierarchy) {
    const Entity owner = volume(desc(128, 64, 128, 3), "mem://owned");
    scene->update(1.0 / 60.0);
    system->finishPendingWork();
    const std::vector<Entity> chunks = system->getGeneratedEntities(owner);
    ASSERT_FALSE(chunks.empty());
    int visible = 0;
    for (Entity chunk : chunks) {
        EXPECT_EQ(system->getGeneratedOwner(chunk), owner);
        const MeshComponent& mesh = scene->getComponent<MeshComponent>(chunk);
        EXPECT_EQ(mesh.voxelOwner, owner);
        EXPECT_EQ(mesh.voxelTier, static_cast<uint8_t>(VoxelTier::High));
        EXPECT_EQ(mesh.buffer.getStride(), 32u);
        const Transform& transform = scene->getComponent<Transform>(chunk);
        EXPECT_EQ(transform.parent, NULL_ENTITY);
        if (transform.visible) visible++;
    }
    EXPECT_GT(visible, 0);
    // The on-screen meshes hold together
    const auto meshes = system->getVisibleMeshes(owner);
    std::vector<const MeshOut*> raw;
    for (const auto& mesh : meshes) raw.push_back(mesh.get());
    EXPECT_TRUE(auditWatertight(raw).watertight);
}

TEST_F(VoxelSystemFixture, DisablingRemovesChunksAndReenablingRebuilds) {
    const Entity owner = volume(desc(64, 64, 64, 2), "mem://disable");
    scene->update(1.0 / 60.0);
    system->finishPendingWork();
    ASSERT_FALSE(system->getGeneratedEntities(owner).empty());
    scene->getComponent<VoxelVolumeComponent>(owner).enabled = false;
    scene->update(1.0 / 60.0);
    EXPECT_TRUE(system->getGeneratedEntities(owner).empty());
    scene->getComponent<VoxelVolumeComponent>(owner).enabled = true;
    scene->update(1.0 / 60.0);
    system->finishPendingWork();
    EXPECT_FALSE(system->getGeneratedEntities(owner).empty());
}

TEST_F(VoxelSystemFixture, EditReachesTheScreenAndTheEventFires) {
    const Entity owner = volume(desc(64, 64, 64, 2), "mem://edit");
    scene->update(1.0 / 60.0);
    system->finishPendingWork();
    const auto before = system->getStats(owner);
    int events = 0;
    VoxelEditEvent seen;
    scene->getComponent<VoxelVolumeComponent>(owner).onEdited.add("test", [&events, &seen](VoxelEditEvent event) {
        events++;
        seen = std::move(event);
    });
    const EditOp op = digOp(sphereShape(32.0, 32.0, 32.0, 6.0));
    const EditResult result = system->edit(owner, std::span<const EditOp>(&op, 1), EditOptions{});
    ASSERT_TRUE(result.ok);
    scene->update(1.0 / 60.0);
    EXPECT_EQ(events, 1);
    EXPECT_GT(seen.removedVolume, 0.0f);
    system->finishPendingWork();
    const auto after = system->getStats(owner);
    EXPECT_NE(before.triangles, after.triangles);
    std::vector<const MeshOut*> raw;
    const auto meshes = system->getVisibleMeshes(owner);
    for (const auto& mesh : meshes) raw.push_back(mesh.get());
    EXPECT_TRUE(auditWatertight(raw).watertight);
}

TEST_F(VoxelSystemFixture, LodSetThatWaitedBuildsAfterTheOneBeforeIt) {
    // A radius (or quality) change while the first set is in flight waits for it; its activation
    // starts the waiting set, whose builds must go out with no focus move to flush them
    const Entity owner = volume(desc(128, 64, 128, 3), "mem://waiting");
    scene->update(1.0 / 60.0);
    ASSERT_FALSE(system->isVolumeReady(owner));
    const size_t firstBlocks = system->getVisibleBlocks(owner).size();
    scene->getComponent<VoxelVolumeComponent>(owner).lodRadius = 6;
    scene->update(1.0 / 60.0);
    system->finishPendingWork();
    EXPECT_TRUE(system->isVolumeReady(owner));
    EXPECT_TRUE(system->isVolumeSettled(owner));
    EXPECT_FALSE(system->hasPendingWork());
    EXPECT_GT(system->getVisibleBlocks(owner).size(), firstBlocks);
}

TEST_F(VoxelSystemFixture, PendingWorkEndsWhenNothingCanMove) {
    // An editor draws a scene while this is true: it must end on its own, whatever the volume
    scene->update(1.0 / 60.0);
    EXPECT_FALSE(system->hasPendingWork());
    // (no camera and no focus here: the focus is the origin)
    const Entity owner = volume(desc(64, 64, 64, 2), "mem://pending");
    scene->update(1.0 / 60.0);
    EXPECT_TRUE(system->hasPendingWork());
    system->finishPendingWork();
    EXPECT_FALSE(system->hasPendingWork());
    // an edit queues builds; disabling the volume cancels them
    const EditOp dig = digOp(sphereShape(32.0, 32.0, 32.0, 6.0));
    ASSERT_TRUE(system->edit(owner, std::span<const EditOp>(&dig, 1), EditOptions{}).ok);
    EXPECT_TRUE(system->hasPendingWork());
    scene->getComponent<VoxelVolumeComponent>(owner).enabled = false;
    scene->update(1.0 / 60.0);
    EXPECT_FALSE(system->hasPendingWork());
    // an edit that pre-empts an LOD set in flight: the cancelled builds do not keep it true
    scene->getComponent<VoxelVolumeComponent>(owner).enabled = true;
    scene->update(1.0 / 60.0);
    EXPECT_TRUE(system->hasPendingWork());
    const EditOp fill = addOp(sphereShape(16.0, 40.0, 16.0, 4.0));
    ASSERT_TRUE(system->edit(owner, std::span<const EditOp>(&fill, 1), EditOptions{}).ok);
    system->finishPendingWork();
    // the edit set had nothing on screen to replace: the LOD set comes back at the next update, and
    // until it does there is work an idle editor must draw for
    EXPECT_TRUE(system->hasPendingWork());
    scene->update(1.0 / 60.0);
    system->finishPendingWork();
    EXPECT_FALSE(system->hasPendingWork());
    EXPECT_FALSE(system->getVisibleBlocks(owner).empty());
    // hidden mid-build (shown again, its first set builds anew)
    scene->getComponent<Transform>(owner).visible = false;
    scene->update(1.0 / 60.0);
    EXPECT_FALSE(system->hasPendingWork());
    scene->getComponent<Transform>(owner).visible = true;
    scene->update(1.0 / 60.0);
    EXPECT_TRUE(system->hasPendingWork());
    scene->getComponent<Transform>(owner).visible = false;
    scene->update(1.0 / 60.0);
    EXPECT_FALSE(system->hasPendingWork());
    // and the scene's systems going away mid-build
    scene->getComponent<Transform>(owner).visible = true;
    scene->update(1.0 / 60.0);
    EXPECT_TRUE(system->hasPendingWork());
    system->destroy();
    EXPECT_FALSE(system->hasPendingWork());
}

TEST_F(VoxelSystemFixture, PlayCopiesTheStore) {
    // Unpaused here is Play: the system's store is a clone
    const Entity owner = volume(desc(64, 64, 64, 2), "mem://play");
    scene->update(1.0 / 60.0);
    ASSERT_NE(system->getStore(owner), nullptr);
    EXPECT_NE(system->getStore(owner), asset->store.get());
    const uint64_t original = contentHash(*asset->store);
    const EditOp op = digOp(sphereShape(32.0, 32.0, 32.0, 6.0));
    ASSERT_TRUE(system->edit(owner, std::span<const EditOp>(&op, 1), EditOptions{}).ok);
    EXPECT_NE(contentHash(*system->getStore(owner)), original);
    EXPECT_EQ(contentHash(*asset->store), original);
    // R30: revert goes back to the loaded state
    system->revertChanges(owner);
    EXPECT_EQ(contentHash(*system->getStore(owner)), original);
    // Edit mode shares it
    system->setPaused(true);
    scene->update(1.0 / 60.0);
    EXPECT_EQ(system->getStore(owner), asset->store.get());
}

TEST_F(VoxelSystemFixture, NoComponentNoCost) {
    EXPECT_EQ(system->getGeneratedEntities(NULL_ENTITY).size(), 0u);
    scene->update(1.0 / 60.0);
    bool pending = false;
    testsupport::AllocationCountScope scope;
    for (int i = 0; i < 100; i++) {
        system->update(1.0 / 60.0);
        system->fixedUpdate(1.0 / 60.0);
        pending = pending || system->hasPendingWork();
    }
    EXPECT_EQ(scope.count(), 0u);
    // what an editor asks each frame of a scene with no volume
    EXPECT_FALSE(pending);
}

TEST_F(VoxelSystemFixture, FailedLoadSurfacesTheErrorAndGoesOn) {
    const Entity entity = scene->createEntity();
    scene->addComponent<Transform>(entity, {});
    VoxelVolumeComponent component;
    component.volumeData.path = "does/not/exist.voxelvolume";
    component.collision = false;
    scene->addComponent<VoxelVolumeComponent>(entity, component);
    scene->update(1.0 / 60.0);
    EXPECT_FALSE(system->getError(entity).empty());
    EXPECT_EQ(system->getStore(entity), nullptr);
    // nothing to build: an editor drawing on demand does not draw for it
    EXPECT_FALSE(system->hasPendingWork());
    int reported = 0;
    system->forEachLoading([&](Entity) { reported++; });
    EXPECT_EQ(reported, 0);
}

TEST_F(VoxelSystemFixture, GroundQueryTakesTheHighestVolume) {
    // R45: three volumes over one column, the highest between two lower ones, so neither end of the
    // scene's order is it; the ray from above meets the highest surface
    // (the system holds a mem:// asset only while something else does)
    std::vector<std::shared_ptr<VoxelAsset>> held;
    volume(desc(32, 64, 32), "mem://ground-low");
    asset->store->setBase(makeSolidGroundBase(10.0, 1.0, 0));
    held.push_back(asset);
    volume(desc(32, 64, 32), "mem://ground-high");
    asset->store->setBase(makeSolidGroundBase(20.0, 1.0, 0));
    held.push_back(asset);
    volume(desc(32, 64, 32), "mem://ground-lower");
    asset->store->setBase(makeSolidGroundBase(5.0, 1.0, 0));
    held.push_back(asset);
    scene->update(1.0 / 60.0);
    system->finishPendingWork();
    const voxel::GroundSample ground = voxel::sampleGround(scene.get(), 16.0f, 16.0f, 60.0f);
    EXPECT_EQ(ground.source, voxel::GroundSource::Voxel);
    EXPECT_NEAR(ground.height, 20.0f, 0.05f);
    EXPECT_NEAR(ground.normal.y, 1.0f, 1e-3f);
}

TEST_F(VoxelSystemFixture, DestroyedChunksAreNotReused) {
    // Something else destroys the chunks (the editor's Stop, a script's destroy on a raycast hit):
    // the next edit builds new ones instead of writing to entities that are gone
    const Entity owner = volume(desc(64, 64, 64, 2), "mem://destroyed");
    const auto settle = [this]() {
        for (int i = 0; i < 4; i++) {
            system->finishPendingWork();
            scene->update(1.0 / 60.0);
        }
    };
    settle();
    // an edit replaces chunks, so the pool holds hidden ones
    const EditOp first = digOp(sphereShape(16.0, 32.0, 16.0, 5.0));
    ASSERT_TRUE(system->edit(owner, std::span<const EditOp>(&first, 1), EditOptions{}).ok);
    settle();
    const std::vector<Entity> before = system->getGeneratedEntities(owner);
    ASSERT_FALSE(before.empty());
    for (Entity chunk : before) scene->destroyEntity(chunk);
    const EditOp op = digOp(sphereShape(32.0, 32.0, 32.0, 6.0));
    ASSERT_TRUE(system->edit(owner, std::span<const EditOp>(&op, 1), EditOptions{}).ok);
    EXPECT_NO_THROW(settle());
    int alive = 0;
    for (Entity chunk : system->getGeneratedEntities(owner)) alive += scene->isEntityCreated(chunk) ? 1 : 0;
    EXPECT_GT(alive, 0);
}

}  // namespace VoxelSystemTest_cpp
