// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// scene-rendering-controls R34: a runtime decal on a Terrain World takes the resident tile's
// heights at the World's lattice samples (the samples' x and z in the World's own space); R41: a
// decal whose tile leaves memory is dropped

#include "TerrainWorldSceneSupport.h"

#include "buffer/Attribute.h"
#include "component/MeshComponent.h"
#include "render/RuntimeDecals.h"

#include <cmath>
#include <vector>

namespace RuntimeDecalsTerrainWorldTest_cpp {

using namespace jasperengine;
using namespace terrainworldtest;

TEST(RuntimeDecalsTerrainWorld, ClipsOnTheResidentTileAtItsSamples){
    WorldScene world;
    TerrainWorldRuntime* runtime = world.runtime();
    ASSERT_TRUE(runtime);
    runtime->addFocus(10.0f, 10.0f);
    ASSERT_TRUE(world.pumpUntil([&]{ return runtime->isReady() && runtime->resident(TileCoord(0, 0)) != nullptr; }));

    const float x = 3.0f, z = 9.0f;
    const float surface = runtime->query(x, z, true).height;
    DecalSpawn spawn;
    spawn.material = "decals/hole.png";
    spawn.point = Vector3(x, surface, z);
    spawn.normal = Vector3(0.0f, 1.0f, 0.0f);
    spawn.size = Vector3(2.0f, 2.0f, 40.0f);
    const uint32_t handle = RuntimeDecals::spawn(&world.scene, spawn);
    ASSERT_NE(handle, 0u);
    RuntimeDecals::finishPending(&world.scene);
    RuntimeDecals::update(&world.scene);
    ASSERT_TRUE(RuntimeDecals::isAlive(handle));

    uint32_t vertices = 0;
    for (const RuntimeDecalInfo& decal : RuntimeDecals::list(&world.scene))
        vertices += decal.vertices;
    ASSERT_GT(vertices, 0u);
    const Entity meshEntity = RuntimeDecals::getMeshEntity(&world.scene, spawn.material);
    ASSERT_NE(meshEntity, NULL_ENTITY);
    MeshComponent* mesh = world.scene.findComponent<MeshComponent>(meshEntity);
    ASSERT_NE(mesh, nullptr);

    // every vertex inside the box's footprint; those on a lattice sample sit on its height (lifted
    // along their face's normal: a hair off the sample on a slope)
    int onSamples = 0;
    for (uint32_t v = 0; v < vertices; v++){
        const Vector3 p = mesh->buffer.getVector3(AttributeType::POSITION, v);
        EXPECT_LE(std::fabs(p.x - x), 1.0f + 1e-3f) << v;
        EXPECT_LE(std::fabs(p.z - z), 1.0f + 1e-3f) << v;
        if (std::fabs(p.x - std::round(p.x)) < 3e-3f && std::fabs(p.z - std::round(p.z)) < 3e-3f){
            onSamples++;
            const float height = runtime->query(std::round(p.x), std::round(p.z), true).height;
            EXPECT_NEAR(p.y, height + RuntimeDecals::SURFACE_OFFSET, 5e-3f) << "at " << p.x << ", " << p.z;
        }
    }
    EXPECT_GT(onSamples, 0) << "the World's samples (a metre apart) inside the decal";
    RuntimeDecals::clear(&world.scene);
}

// R41: a decal on a tile that leaves memory (its focus gone, a CPU cap of nothing) is dropped on the
// next update, and the pool's count, list and stats agree; a decal on a tile still in memory stays
TEST(RuntimeDecalsTerrainWorld, ATileLeavingMemoryDropsItsDecals){
    WorldScene world;
    TerrainWorldRuntime* runtime = world.runtime();
    ASSERT_TRUE(runtime);
    const int near = runtime->addFocus(10.0f, 10.0f);
    // (a small radius: it wants its own tile, 141 m from tile (0, 0)'s nearest corner)
    const int far = runtime->addFocus(-100.0f, -100.0f, 0.25f);
    ASSERT_TRUE(world.pumpUntil([&]{
        return runtime->isReady() && runtime->resident(TileCoord(0, 0)) != nullptr && runtime->resident(TileCoord(-2, -2)) != nullptr;
    }));

    auto spawnAt = [&](float x, float z){
        DecalSpawn spawn;
        spawn.material = "decals/hole.png";
        spawn.point = Vector3(x, runtime->query(x, z, true).height, z);
        spawn.normal = Vector3(0.0f, 1.0f, 0.0f);
        spawn.size = Vector3(2.0f, 2.0f, 40.0f);
        const uint32_t handle = RuntimeDecals::spawn(&world.scene, spawn);
        RuntimeDecals::finishPending(&world.scene);
        return handle;
    };
    const uint32_t leaving = spawnAt(10.0f, 10.0f);     // tile (0, 0)
    const uint32_t staying = spawnAt(-100.0f, -100.0f); // tile (-2, -2)
    ASSERT_NE(leaving, 0u);
    ASSERT_NE(staying, 0u);
    RuntimeDecals::update(&world.scene);
    ASSERT_TRUE(RuntimeDecals::isAlive(leaving));
    ASSERT_TRUE(RuntimeDecals::isAlive(staying));

    runtime->tiles().budgets().cpuCapBytes = 1;
    ASSERT_TRUE(runtime->removeFocus(near));
    ASSERT_TRUE(world.pumpUntil([&]{ return runtime->resident(TileCoord(0, 0)) == nullptr; }));
    ASSERT_NE(runtime->resident(TileCoord(-2, -2)), nullptr) << "the far focus keeps its tile";
    RuntimeDecals::update(&world.scene);

    EXPECT_FALSE(RuntimeDecals::isAlive(leaving)) << "its tile left memory";
    EXPECT_TRUE(RuntimeDecals::isAlive(staying));
    EXPECT_EQ(RuntimeDecals::count(&world.scene), 1u);
    const std::vector<RuntimeDecalInfo> listed = RuntimeDecals::list(&world.scene);
    ASSERT_EQ(listed.size(), 1u);
    EXPECT_EQ(listed[0].handle, staying);
    RuntimeDecalStats stats;
    ASSERT_TRUE(RuntimeDecals::getStats(&world.scene, stats));
    EXPECT_EQ(stats.used, 1u);
    ASSERT_EQ(stats.byMaterial.size(), 1u);
    EXPECT_EQ(stats.byMaterial[0].count, 1u);
    EXPECT_EQ(stats.byMaterial[0].vertices, listed[0].vertices);
    EXPECT_EQ(stats.recycled, 0u) << "dropped, not recycled";
    RuntimeDecals::clear(&world.scene);
    runtime->removeFocus(far);
}

}  // namespace RuntimeDecalsTerrainWorldTest_cpp
