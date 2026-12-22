// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Runtime decals (docs/specs/scene-rendering-controls.md AC15-AC17, AC21): the receivers (meshes,
// Terrain at its own resolution without its holes, never skinned meshes), the 1,024-vertex cap, the
// shared world-space mesh of a material on a system entity, the pool (recycling, all-permanent
// refusal, the Device Tier cap), overlap replacement, lifetime and fade, receivers that move or go
// and terrain edits, the receivers never taken (R43), the clip job's result a frame later and a
// decal or scene gone while it runs, and the R49 bench. CPU only: transforms are resolved and
// MeshSystem updated by hand, scene time stepped with setSceneTime.

#include "Scene.h"
#include "System.h"
#include "buffer/Attribute.h"
#include "buffer/ExternalBuffer.h"
#include "component/InstancedMeshComponent.h"
#include "component/MeshComponent.h"
#include "component/SpriteComponent.h"
#include "component/TerrainComponent.h"
#include "component/Transform.h"
#include "device/DeviceSettings.h"
#include "device/QualityResolver.h"
#include "jobs/JobSystem.h"
#include "math/AABB.h"
#include "math/Vector2.h"
#include "math/Vector4.h"
#include "object/TerrainEdit.h"
#include "render/Render.h"
#include "render/RuntimeDecals.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/RenderSystem.h"
#include "terrain/TerrainHoles.h"
#include "texture/Material.h"
#include "texture/TextureData.h"
#include "support/AllocationCounter.h"
#include "support/JobsTestUtil.h"

#include "LogCapture.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace RuntimeDecalsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::test;

namespace {

    const char* const kDecalTexture = "decals/hole.png";
    const char* const kOtherTexture = "decals/scorch.png";

    constexpr int kTerrainSamples = 33;
    constexpr float kTerrainSize = 32.0f;
    constexpr float kTerrainMaxHeight = 8.0f;
    const float kTerrainSurface = kTerrainMaxHeight * 128.0f / 255.0f;

    // a scene of hand-placed receivers; the pool and the Device Tier go back to their defaults after
    struct DecalWorld{
        // the immutable bytes sharedGrid's meshes show (outliving the scene)
        std::vector<std::shared_ptr<const void>> owners;
        Scene scene;
        std::vector<uint8_t> heights;
        std::vector<uint8_t> holes;

        DecalWorld(){
            scene.setSceneTime(0.0);
        }
        ~DecalWorld(){
            RuntimeDecals::setProjectMaxDecals(RuntimeDecals::DEFAULT_MAX_DECALS);
            QualityResolver::reset();
        }

        Entity place(const Vector3& position){
            const Entity entity = scene.createEntity();
            scene.addComponent<Transform>(entity);
            Transform& transform = scene.getComponent<Transform>(entity);
            transform.position = position;
            transform.needUpdate = true;
            return entity;
        }

        Entity box(const Vector3& center, const Vector3& size){
            const Entity entity = place(center);
            scene.addComponent<MeshComponent>(entity);
            MeshSystem* meshes = scene.getSystem<MeshSystem>().get();
            MeshComponent& mesh = scene.getComponent<MeshComponent>(entity);
            meshes->createBox(mesh, size.x, size.y, size.z);
            meshes->calculateMeshAABB(mesh);
            return entity;
        }

        // the wall the mesh tests decal: its front face at z = -4.9, facing +Z
        Entity wall(){
            return box(Vector3(0.0f, 0.0f, -5.0f), Vector3(10.0f, 10.0f, 0.2f));
        }

        // a 32 m terrain, a texel a metre, flat at kTerrainSurface; holeTexels: a square of holes
        // over texels [10, 20) on both axes (local -5.8 .. 2.9 at their centres)
        Entity terrain(bool holeTexels){
            heights.assign((size_t)kTerrainSamples * kTerrainSamples, 128);
            holes.assign((size_t)kTerrainSamples * kTerrainSamples, terraincore::SOLID_VALUE);
            for (int y = 10; y < 20 && holeTexels; y++){
                for (int x = 10; x < 20; x++)
                    holes[(size_t)y * kTerrainSamples + x] = terraincore::HOLE_VALUE;
            }
            const Entity entity = place(Vector3(0.0f, 0.0f, 0.0f));
            TerrainComponent component;
            component.terrainSize = kTerrainSize;
            component.maxHeight = kTerrainMaxHeight;
            // (a name of its own each time: the texture pool keeps an id's pixels across worlds, and
            // entity ids repeat from one test's scene to the next)
            static int terrains = 0;
            const std::string id = "runtime-decals-" + std::to_string(entity) + "-" + std::to_string(++terrains);
            component.heightMap.setData(id + "-height", TextureData(kTerrainSamples, kTerrainSamples, (unsigned int)heights.size(),
                                                                    ColorFormat::RED, 1, heights.data()));
            component.heightMap.setReleaseDataAfterLoad(false);
            if (holeTexels)
                component.holeMap.setData(id + "-holes", TextureData(kTerrainSamples, kTerrainSamples, (unsigned int)holes.size(),
                                                                     ColorFormat::RED, 1, holes.data()));
            scene.addComponent<TerrainComponent>(entity, component);
            return entity;
        }

        void resolve(){
            auto transforms = scene.getComponentArray<Transform>();
            RenderSystem* render = scene.getSystem<RenderSystem>().get();
            for (size_t i = 0; i < transforms->size(); i++){
                Transform& transform = transforms->getComponentFromIndex(i);
                transform.needUpdate = true;
                render->updateTransform(transform, transforms->getEntity(i));
            }
        }

        // a frame: transforms, then MeshSystem (RuntimeDecals::update)
        void frame(){
            resolve();
            scene.getSystem<MeshSystem>()->update(0.0);
        }

        uint32_t spawn(const Vector3& point, const Vector3& normal, float size, DecalSpawn options = DecalSpawn()){
            if (options.material.empty())
                options.material = kDecalTexture;
            options.point = point;
            options.normal = normal;
            options.size = Vector3(size, size, size);
            resolve();
            const uint32_t handle = RuntimeDecals::spawn(&scene, options);
            RuntimeDecals::finishPending(&scene);
            return handle;
        }

        uint32_t onWall(float x, float size, DecalSpawn options = DecalSpawn()){
            return spawn(Vector3(x, 0.0f, -4.9f), Vector3(0.0f, 0.0f, 1.0f), size, options);
        }

        RuntimeDecalInfo info(uint32_t handle){
            for (const RuntimeDecalInfo& decal : RuntimeDecals::list(&scene)){
                if (decal.handle == handle)
                    return decal;
            }
            return RuntimeDecalInfo();
        }

        MeshComponent* decalMesh(const std::string& material = kDecalTexture){
            const Entity entity = RuntimeDecals::getMeshEntity(&scene, material);
            return entity != NULL_ENTITY ? scene.findComponent<MeshComponent>(entity) : nullptr;
        }

        // the live vertices of a material's mesh (the rest is the capacity's tail)
        std::vector<Vector3> positions(const std::string& material = kDecalTexture){
            std::vector<Vector3> out;
            uint32_t vertices = 0;
            for (const RuntimeDecalInfo& decal : RuntimeDecals::list(&scene))
                vertices += decal.material == material ? decal.vertices : 0u;
            MeshComponent* mesh = decalMesh(material);
            if (!mesh)
                return out;
            for (uint32_t v = 0; v < vertices; v++)
                out.push_back(mesh->buffer.getVector3(AttributeType::POSITION, v));
            return out;
        }

        // a flat grid of quads x quads squares over size x size metres at y 0, two triangles each
        Entity grid(int quads, float size){
            const Entity floor = place(Vector3(0.0f, 0.0f, 0.0f));
            scene.addComponent<MeshComponent>(floor);
            std::vector<Vector3> positions;
            std::vector<uint32_t> indices;
            for (int j = 0; j <= quads; j++){
                for (int i = 0; i <= quads; i++)
                    positions.push_back(Vector3(size * ((float)i / quads - 0.5f), 0.0f, size * ((float)j / quads - 0.5f)));
            }
            for (int j = 0; j < quads; j++){
                for (int i = 0; i < quads; i++){
                    const uint32_t a = (uint32_t)(j * (quads + 1) + i);
                    const uint32_t b = a + 1, c = a + (uint32_t)(quads + 1), d = c + 1;
                    indices.insert(indices.end(), {a, c, b, b, c, d});
                }
            }
            std::string error;
            MeshSystem* meshes = scene.getSystem<MeshSystem>().get();
            EXPECT_TRUE(meshes->createMesh(scene.getComponent<MeshComponent>(floor), positions, {}, {}, {}, indices, false, error)) << error;
            return floor;
        }

        // the same grid as a model's mesh shows it: external buffers over the bytes of an immutable
        // owner (as a model parse's), positions then 32-bit indices
        Entity sharedGrid(int quads, float size){
            const Entity floor = place(Vector3(0.0f, 0.0f, 0.0f));
            scene.addComponent<MeshComponent>(floor);
            const uint32_t side = (uint32_t)quads + 1;
            const uint32_t vertexCount = side * side;
            const uint32_t indexCount = (uint32_t)quads * (uint32_t)quads * 6u;
            const size_t positionBytes = (size_t)vertexCount * 3 * sizeof(float);
            auto bytes = std::make_shared<std::vector<uint8_t>>(positionBytes + (size_t)indexCount * sizeof(uint32_t));
            AABB bounds;
            bounds.setNull();
            std::vector<float> xyz;
            xyz.reserve((size_t)vertexCount * 3);
            for (int j = 0; j <= quads; j++){
                for (int i = 0; i <= quads; i++){
                    const Vector3 p(size * ((float)i / quads - 0.5f), 0.0f, size * ((float)j / quads - 0.5f));
                    xyz.insert(xyz.end(), {p.x, p.y, p.z});
                    bounds.merge(p);
                }
            }
            std::memcpy(bytes->data(), xyz.data(), positionBytes);
            std::vector<uint32_t> indices;
            indices.reserve(indexCount);
            for (int j = 0; j < quads; j++){
                for (int i = 0; i < quads; i++){
                    const uint32_t a = (uint32_t)j * side + (uint32_t)i;
                    const uint32_t b = a + 1, c = a + side, d = c + 1;
                    indices.insert(indices.end(), {a, c, b, b, c, d});
                }
            }
            std::memcpy(bytes->data() + positionBytes, indices.data(), (size_t)indexCount * sizeof(uint32_t));
            const std::shared_ptr<const void> owner = bytes;
            owners.push_back(owner);

            MeshComponent& mesh = scene.getComponent<MeshComponent>(floor);
            mesh.eBuffers[0].setType(BufferType::VERTEX_BUFFER);
            mesh.eBuffers[0].setData(bytes->data(), positionBytes, owner);
            mesh.eBuffers[0].setStride(3 * sizeof(float));
            mesh.eBuffers[0].setName("decal-bench-positions");
            mesh.eBuffers[1].setType(BufferType::INDEX_BUFFER);
            mesh.eBuffers[1].setData(bytes->data() + positionBytes, (size_t)indexCount * sizeof(uint32_t), owner);
            mesh.eBuffers[1].setStride(sizeof(uint32_t));
            mesh.eBuffers[1].setName("decal-bench-indices");
            mesh.numExternalBuffers = 2;
            mesh.numSubmeshes = 1;
            mesh.submeshes[0].primitiveType = PrimitiveType::TRIANGLES;
            Attribute position;
            position.setBufferName("decal-bench-positions");
            position.setDataType(AttributeDataType::FLOAT);
            position.setElements(3);
            position.setCount(vertexCount);
            position.setOffset(0);
            position.setNormalized(false);
            mesh.submeshes[0].attributes[AttributeType::POSITION] = position;
            Attribute index;
            index.setBufferName("decal-bench-indices");
            index.setDataType(AttributeDataType::UNSIGNED_INT);
            index.setElements(1);
            index.setCount(indexCount);
            index.setOffset(0);
            index.setNormalized(false);
            mesh.submeshes[0].attributes[AttributeType::INDEX] = index;
            mesh.verticesAABB = bounds;
            mesh.aabb = bounds;
            return floor;
        }
    };

    // every worker of the process job system held, so a clip submitted meanwhile waits for release
    // (in single-thread mode it waits for a pump anyway)
    struct HeldWorkers{
        std::vector<std::unique_ptr<testsupport::WorkerBlocker>> blockers;

        HeldWorkers(){
            jobs::JobSystem& system = jobs::system();
            for (int w = 0; w < system.getWorkerCount(); w++)
                blockers.push_back(std::make_unique<testsupport::WorkerBlocker>(system));
        }
        void drainClips(){
            // All the jobs were submitted on this thread. Release one worker to reach
            // the Normal queue marker after the clip results, including their task status.
            if (blockers.empty()){
                jobs::pump(0.0);
            }else{
                jobs::Event drained;
                jobs::enqueueDetached([&drained](){ drained.set(); });
                blockers.pop_back();
                drained.wait();
                blockers.clear();
            }
        }
    };

}

// R34, R35: a decal on a wall is that wall's face in the box, in world space a hair in front of
// it, in a dynamic 32-bit-indexed mesh on a system entity casting no shadow, pulled forward by the
// projector's polygon offset; nothing exists before the first decal
TEST(RuntimeDecals, MeshReceiverTakesTheDecal){
    DecalWorld world;
    world.wall();
    world.frame();
    EXPECT_EQ(RuntimeDecals::count(&world.scene), 0u);
    EXPECT_EQ(RuntimeDecals::getMeshEntity(&world.scene, kDecalTexture), NULL_ENTITY) << "no decal: no entity";

    const uint32_t handle = world.onWall(0.0f, 1.0f);
    ASSERT_NE(handle, 0u);
    EXPECT_TRUE(RuntimeDecals::isAlive(handle));
    EXPECT_EQ(RuntimeDecals::count(&world.scene), 1u);
    const RuntimeDecalInfo decal = world.info(handle);
    EXPECT_FALSE(decal.pending);
    EXPECT_GT(decal.vertices, 0u);
    EXPECT_LE(decal.vertices, RuntimeDecals::MAX_VERTICES);

    const Entity entity = RuntimeDecals::getMeshEntity(&world.scene, kDecalTexture);
    ASSERT_NE(entity, NULL_ENTITY);
    EXPECT_TRUE(world.scene.isPooledSystemEntity(entity)) << "never saved";
    MeshComponent* mesh = world.decalMesh();
    ASSERT_NE(mesh, nullptr);
    EXPECT_FALSE(mesh->castShadows);
    EXPECT_FLOAT_EQ(mesh->submeshes[0].material.depthOffsetFactor, -RuntimeDecals::DEPTH_BIAS);
    EXPECT_FLOAT_EQ(mesh->submeshes[0].material.depthOffsetUnits, -RuntimeDecals::DEPTH_BIAS);
    EXPECT_EQ(mesh->submeshes[0].material.alphaMode, MaterialAlphaMode::BLEND) << "a texture path takes the projector's look";
    EXPECT_EQ(mesh->buffer.getUsage(), BufferUsage::DYNAMIC);
    EXPECT_EQ(mesh->indices.getUsage(), BufferUsage::DYNAMIC);
    ASSERT_TRUE(mesh->submeshes[0].attributes.count(AttributeType::INDEX));
    EXPECT_EQ(mesh->submeshes[0].attributes[AttributeType::INDEX].getDataType(), AttributeDataType::UNSIGNED_INT);

    const std::vector<Vector3> points = world.positions();
    ASSERT_EQ(points.size(), (size_t)decal.vertices);
    for (const Vector3& p : points){
        EXPECT_NEAR(p.z, -4.9f + RuntimeDecals::SURFACE_OFFSET, 1e-4f) << "on the wall's face, lifted off it";
        EXPECT_LE(std::fabs(p.x), 0.5f + 1e-4f);
        EXPECT_LE(std::fabs(p.y), 0.5f + 1e-4f);
    }
    EXPECT_FLOAT_EQ(mesh->buffer.getVector4(AttributeType::COLOR, 0).w, 1.0f);

    EXPECT_TRUE(RuntimeDecals::remove(handle));
    EXPECT_FALSE(RuntimeDecals::remove(handle));
    EXPECT_FALSE(RuntimeDecals::isAlive(handle));
    world.frame();
    EXPECT_EQ(RuntimeDecals::getMeshEntity(&world.scene, kDecalTexture), NULL_ENTITY) << "the last decal gone: its entity too";
    EXPECT_NO_ENGINE_ERRORS();
}

// R34: Terrain at its own resolution (a lattice node a texel), the cells touching a hole left out
TEST(RuntimeDecals, TerrainLatticeLeavesHolesOut){
    DecalWorld world;
    world.terrain(true);
    world.frame();
    const Vector3 up(0.0f, 1.0f, 0.0f);

    const uint32_t solid = world.spawn(Vector3(8.0f, kTerrainSurface, 8.0f), up, 2.0f);
    ASSERT_NE(solid, 0u);
    const RuntimeDecalInfo whole = world.info(solid);
    EXPECT_GT(whole.vertices, 0u);
    for (const Vector3& p : world.positions())
        EXPECT_NEAR(p.y, kTerrainSurface + RuntimeDecals::SURFACE_OFFSET, 1e-3f) << "on the heightfield";

    // wholly over the holes: nothing receives it
    LogCapture log;
    EXPECT_EQ(world.spawn(Vector3(-1.5f, kTerrainSurface, -1.5f), up, 2.0f), 0u);
    EXPECT_GE(log.count(D_LOG_WARN, "nothing in its box"), 1u);

    // over the holes' edge (the last hole texel's centre at x 2.91, the first solid one's at 3.88):
    // only the solid side's cells take it
    RuntimeDecals::clear(&world.scene);
    const uint32_t edge = world.spawn(Vector3(3.4f, kTerrainSurface, -1.5f), up, 2.0f);
    ASSERT_NE(edge, 0u);
    const RuntimeDecalInfo half = world.info(edge);
    EXPECT_GT(half.vertices, 0u);
    EXPECT_LT(half.vertices, whole.vertices) << "the hole's side took nothing";
    const float firstSolidNode = (20.5f / (float)kTerrainSamples) * kTerrainSize - 0.5f * kTerrainSize;
    for (const Vector3& p : world.positions())
        EXPECT_GE(p.x, firstSolidNode - 1e-3f) << "no triangle over a hole";
}

// R42: over skinned meshes only, the spawn returns nothing and says why
TEST(RuntimeDecals, SkinnedOnlyIsRefused){
    DecalWorld world;
    const Entity body = world.box(Vector3(0.0f, 0.0f, -5.0f), Vector3(2.0f, 2.0f, 0.2f));
    world.scene.getComponent<MeshComponent>(body).bonesMatrix.resize(1);
    world.frame();
    LogCapture log;
    EXPECT_EQ(world.onWall(0.0f, 0.5f), 0u);
    EXPECT_GE(log.count(D_LOG_WARN, "skinned"), 1u);
    EXPECT_EQ(RuntimeDecals::count(&world.scene), 0u);
}

// R33: a clip past 1,024 vertices is refused with a warning (a 64 x 64 quad grid under a 2 m decal)
TEST(RuntimeDecals, VertexCapRefusesADenseSurface){
    DecalWorld world;
    const Entity floor = world.place(Vector3(0.0f, 0.0f, 0.0f));
    world.scene.addComponent<MeshComponent>(floor);
    std::vector<Vector3> positions;
    std::vector<uint32_t> indices;
    const int quads = 64;
    for (int j = 0; j <= quads; j++){
        for (int i = 0; i <= quads; i++)
            positions.push_back(Vector3(-1.0f + 2.0f * (float)i / quads, 0.0f, -1.0f + 2.0f * (float)j / quads));
    }
    for (int j = 0; j < quads; j++){
        for (int i = 0; i < quads; i++){
            const uint32_t a = (uint32_t)(j * (quads + 1) + i);
            const uint32_t b = a + 1, c = a + (uint32_t)(quads + 1), d = c + 1;
            indices.insert(indices.end(), {a, c, b, b, c, d});
        }
    }
    std::string error;
    MeshSystem* meshes = world.scene.getSystem<MeshSystem>().get();
    ASSERT_TRUE(meshes->createMesh(world.scene.getComponent<MeshComponent>(floor), positions, {}, {}, {}, indices, false, error)) << error;
    world.frame();
    LogCapture log;
    const uint32_t handle = world.spawn(Vector3(0.0f, 0.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f), 2.0f);
    // refused at once without a job system, else dropped when its clip comes back
    EXPECT_FALSE(handle != 0 && RuntimeDecals::isAlive(handle));
    EXPECT_GE(log.count(D_LOG_WARN, "1024"), 1u);
    EXPECT_EQ(RuntimeDecals::count(&world.scene), 0u);
    // a small one on the same grid stands
    EXPECT_NE(world.spawn(Vector3(0.0f, 0.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f), 0.2f), 0u);
}

// R36: a full pool recycles its oldest non-permanent decal, counted for get_render_stats
TEST(RuntimeDecals, FullPoolRecyclesTheOldest){
    DecalWorld world;
    world.wall();
    world.frame();
    RuntimeDecals::setProjectMaxDecals(3);
    EXPECT_EQ(RuntimeDecals::maxDecals(), 3u);
    DecalSpawn permanent;
    permanent.permanent = true;
    const uint32_t kept = world.onWall(-4.0f, 0.5f, permanent);
    std::vector<uint32_t> handles;
    for (float x : {-2.0f, 0.0f, 2.0f})
        handles.push_back(world.onWall(x, 0.5f));
    ASSERT_EQ(handles.size(), 3u);
    EXPECT_TRUE(RuntimeDecals::isAlive(kept)) << "the oldest, but permanent";
    EXPECT_FALSE(RuntimeDecals::isAlive(handles[0])) << "the oldest non-permanent one went";
    EXPECT_TRUE(RuntimeDecals::isAlive(handles[1]));
    EXPECT_TRUE(RuntimeDecals::isAlive(handles[2]));
    EXPECT_EQ(RuntimeDecals::count(&world.scene), 3u);
    world.frame();
    RuntimeDecalStats stats;
    ASSERT_TRUE(RuntimeDecals::getStats(&world.scene, stats));
    EXPECT_EQ(stats.max, 3u);
    EXPECT_EQ(stats.used, 3u);
    EXPECT_EQ(stats.recycled, 1u);
    EXPECT_EQ(stats.recycledLastFrame, 1u);
    EXPECT_EQ(stats.recyclingFrames, 1u);
    ASSERT_EQ(stats.byMaterial.size(), 1u);
    EXPECT_EQ(stats.byMaterial[0].count, 3u);
    world.frame();
    ASSERT_TRUE(RuntimeDecals::getStats(&world.scene, stats));
    EXPECT_EQ(stats.recycledLastFrame, 0u);
    EXPECT_EQ(stats.recyclingFrames, 0u);
}

// R36: when every decal is permanent the spawn is refused and nothing goes
TEST(RuntimeDecals, AllPermanentPoolRefuses){
    DecalWorld world;
    world.wall();
    world.frame();
    RuntimeDecals::setProjectMaxDecals(2);
    DecalSpawn permanent;
    permanent.permanent = true;
    const uint32_t a = world.onWall(-2.0f, 0.5f, permanent);
    const uint32_t b = world.onWall(2.0f, 0.5f, permanent);
    LogCapture log;
    EXPECT_EQ(world.onWall(0.0f, 0.5f), 0u);
    EXPECT_GE(log.count(D_LOG_WARN, "permanent"), 1u);
    EXPECT_TRUE(RuntimeDecals::isAlive(a));
    EXPECT_TRUE(RuntimeDecals::isAlive(b));
    EXPECT_EQ(RuntimeDecals::count(&world.scene), 2u);
}

// R37: a decal replaces each older non-permanent one of its material inside its box and smaller
TEST(RuntimeDecals, LargerDecalReplacesTheSmallerInside){
    DecalWorld world;
    world.wall();
    world.frame();
    DecalSpawn other;
    other.material = kOtherTexture;
    DecalSpawn permanent;
    permanent.permanent = true;
    const uint32_t small = world.onWall(0.0f, 0.5f);
    const uint32_t otherMaterial = world.onWall(0.0f, 0.5f, other);
    const uint32_t kept = world.onWall(0.1f, 0.4f, permanent);
    const uint32_t outside = world.onWall(2.0f, 0.5f);
    const uint32_t big = world.onWall(0.0f, 1.0f);
    ASSERT_NE(big, 0u);
    EXPECT_FALSE(RuntimeDecals::isAlive(small)) << "inside and smaller: replaced";
    EXPECT_TRUE(RuntimeDecals::isAlive(otherMaterial)) << "another material stays";
    EXPECT_TRUE(RuntimeDecals::isAlive(kept)) << "a permanent one stays";
    EXPECT_TRUE(RuntimeDecals::isAlive(outside)) << "outside the new box";
    // a smaller decal inside a larger older one replaces nothing
    const uint32_t inner = world.onWall(0.0f, 0.3f);
    EXPECT_TRUE(RuntimeDecals::isAlive(big));
    EXPECT_TRUE(RuntimeDecals::isAlive(inner));
    EXPECT_NE(RuntimeDecals::getMeshEntity(&world.scene, kOtherTexture), RuntimeDecals::getMeshEntity(&world.scene, kDecalTexture))
        << "a mesh per material";
}

// R38: in its last fade seconds a decal's vertex alpha falls linearly; past its lifetime it goes
TEST(RuntimeDecals, LifetimeFadesThenRemoves){
    DecalWorld world;
    world.wall();
    world.frame();
    DecalSpawn timed;
    timed.lifetime = 2.0f;
    timed.fade = 1.0f;
    const uint32_t handle = world.onWall(0.0f, 0.5f, timed);
    ASSERT_NE(handle, 0u);
    const uint32_t lasting = world.onWall(2.0f, 0.5f);
    const uint32_t timedVertices = world.info(handle).vertices;
    const uint32_t lastingVertices = world.info(lasting).vertices;
    ASSERT_GT(timedVertices, 0u);
    ASSERT_GT(lastingVertices, 0u);
    // every vertex of the fading decal at the alpha, the lasting one's (after it) still opaque
    auto alphaAt = [&](double seconds){
        world.scene.setSceneTime(seconds);
        world.frame();
        MeshComponent* mesh = world.decalMesh();
        if (!mesh)
            return -1.0f;
        const float alpha = mesh->buffer.getVector4(AttributeType::COLOR, 0).w;
        for (uint32_t v = 1; v < timedVertices; v++)
            EXPECT_FLOAT_EQ(mesh->buffer.getVector4(AttributeType::COLOR, v).w, alpha) << "vertex " << v << " at " << seconds << " s";
        for (uint32_t v = 0; v < lastingVertices; v++)
            EXPECT_FLOAT_EQ(mesh->buffer.getVector4(AttributeType::COLOR, timedVertices + v).w, 1.0f) << "the lasting decal at " << seconds << " s";
        return alpha;
    };
    EXPECT_FLOAT_EQ(alphaAt(0.5), 1.0f) << "before the fade";
    EXPECT_NEAR(alphaAt(1.5), 0.5f, 1e-4f) << "half way through the fade";
    EXPECT_NEAR(alphaAt(1.9), 0.1f, 1e-4f);
    // a decal coming while one fades: the mesh is built again with both alphas as they are
    const uint32_t late = world.onWall(-2.0f, 0.5f);
    ASSERT_NE(late, 0u);
    EXPECT_NEAR(alphaAt(1.95), 0.05f, 1e-4f);
    world.scene.setSceneTime(2.0);
    world.frame();
    EXPECT_FALSE(RuntimeDecals::isAlive(handle)) << "past its lifetime";
    EXPECT_TRUE(RuntimeDecals::isAlive(lasting)) << "lifetime 0 stays";
    EXPECT_FLOAT_EQ(world.decalMesh()->buffer.getVector4(AttributeType::COLOR, 0).w, 1.0f);
}

// R36: the Device Tier's max_decals caps Max Decals (64 on Low by default)
TEST(RuntimeDecals, TierCapsMaxDecals){
    DecalWorld world;
    world.wall();
    world.frame();
    const DeviceSettings defaults;
    ASSERT_TRUE(defaults.tier(DevicePlatformGroup::Desktop, DeviceTier::Low).get(DeviceOverride::MaxDecals).has_value());
    EXPECT_FLOAT_EQ(*defaults.tier(DevicePlatformGroup::Desktop, DeviceTier::Low).get(DeviceOverride::MaxDecals), 64.0f);
    EXPECT_FALSE(defaults.tier(DevicePlatformGroup::Desktop, DeviceTier::High).get(DeviceOverride::MaxDecals).has_value());
    EXPECT_STREQ(DeviceOverrides::info(DeviceOverride::MaxDecals).key, "max_decals");

    EXPECT_EQ(RuntimeDecals::maxDecals(), RuntimeDecals::DEFAULT_MAX_DECALS) << "no tier: the project's";
    DeviceSettings settings;
    settings.tier(DevicePlatformGroup::Desktop, DeviceTier::Low).set(DeviceOverride::MaxDecals, 2.0f);
    QualityResolver::setSettings(settings);
    QualityResolver::setPlatformGroup(DevicePlatformGroup::Desktop);
    QualityResolver::setTier(DeviceTier::Low);
    EXPECT_EQ(RuntimeDecals::maxDecals(), 2u);
    RuntimeDecals::setProjectMaxDecals(1);
    EXPECT_EQ(RuntimeDecals::maxDecals(), 1u) << "a cap never raises the project's value";
    RuntimeDecals::setProjectMaxDecals(RuntimeDecals::DEFAULT_MAX_DECALS);
    for (float x : {-2.0f, 0.0f, 2.0f})
        world.onWall(x, 0.5f);
    EXPECT_EQ(RuntimeDecals::count(&world.scene), 2u);
}

// R41: a receiver that moves, turns off or goes takes its decals with it on the next frame
TEST(RuntimeDecals, MovingReceiverDropsItsDecals){
    DecalWorld world;
    const Entity moving = world.box(Vector3(-3.0f, 0.0f, -5.0f), Vector3(2.0f, 2.0f, 0.2f));
    const Entity hidden = world.box(Vector3(0.0f, 0.0f, -5.0f), Vector3(2.0f, 2.0f, 0.2f));
    const Entity destroyed = world.box(Vector3(3.0f, 0.0f, -5.0f), Vector3(2.0f, 2.0f, 0.2f));
    const Entity still = world.box(Vector3(6.0f, 0.0f, -5.0f), Vector3(2.0f, 2.0f, 0.2f));
    (void)still;
    world.frame();
    const uint32_t onMoving = world.onWall(-3.0f, 0.5f);
    const uint32_t onHidden = world.onWall(0.0f, 0.5f);
    const uint32_t onDestroyed = world.onWall(3.0f, 0.5f);
    const uint32_t onStill = world.onWall(6.0f, 0.5f);
    world.frame();
    world.frame();
    for (uint32_t handle : {onMoving, onHidden, onDestroyed, onStill})
        ASSERT_TRUE(RuntimeDecals::isAlive(handle)) << "nothing moved yet";

    Transform& transform = world.scene.getComponent<Transform>(moving);
    transform.position = Vector3(-3.0f, 0.5f, -5.0f);
    transform.needUpdate = true;
    world.scene.setEntityActive(hidden, false);
    world.scene.destroyEntity(destroyed);
    world.frame();
    EXPECT_FALSE(RuntimeDecals::isAlive(onMoving)) << "its wall moved";
    EXPECT_FALSE(RuntimeDecals::isAlive(onHidden)) << "its wall was deactivated";
    EXPECT_FALSE(RuntimeDecals::isAlive(onDestroyed)) << "its wall was destroyed";
    EXPECT_TRUE(RuntimeDecals::isAlive(onStill));
    EXPECT_EQ(RuntimeDecals::count(&world.scene), 1u);
}

// R41: an edit of a terrain's heights removes the decals on the edited area, not the others
TEST(RuntimeDecals, TerrainEditDropsDecals){
    DecalWorld world;
    const Entity ground = world.terrain(false);
    world.frame();
    const Vector3 up(0.0f, 1.0f, 0.0f);
    const uint32_t edited = world.spawn(Vector3(8.0f, kTerrainSurface, 8.0f), up, 1.0f);
    const uint32_t untouched = world.spawn(Vector3(-8.0f, kTerrainSurface, -8.0f), up, 1.0f);
    ASSERT_NE(edited, 0u);
    ASSERT_NE(untouched, 0u);
    world.frame();
    // texels 23..25 a side: local 7.8 .. 9.7 around (8, 8)
    TerrainEditEvents::publish(&world.scene, ground, terraincore::MapId{terraincore::MapKind::Height, 0}, terraincore::TexelRect{23, 23, 3, 3});
    world.frame();
    world.frame();
    EXPECT_FALSE(RuntimeDecals::isAlive(edited)) << "on the edited heights";
    EXPECT_TRUE(RuntimeDecals::isAlive(untouched)) << "elsewhere on the terrain";
    // a blend (paint) edit moves no surface
    TerrainEditEvents::publish(&world.scene, ground, terraincore::MapId{terraincore::MapKind::Blend, 0}, terraincore::TexelRect{0, 0, 33, 33});
    world.frame();
    world.frame();
    EXPECT_TRUE(RuntimeDecals::isAlive(untouched));
}

// R39: clear drops every decal of the scene; another scene keeps its own
TEST(RuntimeDecals, ClearDropsTheScenesDecals){
    DecalWorld world;
    DecalWorld other;
    world.wall();
    other.wall();
    world.frame();
    other.frame();
    const uint32_t mine = world.onWall(0.0f, 0.5f);
    const uint32_t theirs = other.onWall(0.0f, 0.5f);
    RuntimeDecals::clear(&world.scene);
    EXPECT_EQ(RuntimeDecals::count(&world.scene), 0u);
    EXPECT_FALSE(RuntimeDecals::isAlive(mine));
    EXPECT_TRUE(RuntimeDecals::isAlive(theirs));
    EXPECT_EQ(RuntimeDecals::count(&other.scene), 1u);
}

// R43: an InstancedMesh, a transparent mesh, a sprite and a voxel volume's mesh never take a decal;
// a plain wall beside them does
TEST(RuntimeDecals, ExcludedReceiversTakeNoDecal){
    DecalWorld world;
    const Vector3 wallSize(2.0f, 2.0f, 0.2f);
    const Entity instanced = world.box(Vector3(-6.0f, 0.0f, -5.0f), wallSize);
    world.scene.addComponent<InstancedMeshComponent>(instanced);
    const Entity transparent = world.box(Vector3(-3.0f, 0.0f, -5.0f), wallSize);
    MeshComponent& glass = world.scene.getComponent<MeshComponent>(transparent);
    glass.autoTransparency = false;
    glass.transparent = true;
    const Entity sprite = world.box(Vector3(0.0f, 0.0f, -5.0f), wallSize);
    world.scene.addComponent<SpriteComponent>(sprite);
    const Entity voxels = world.box(Vector3(3.0f, 0.0f, -5.0f), wallSize);
    world.scene.getComponent<MeshComponent>(voxels).voxelOwner = voxels;
    world.box(Vector3(6.0f, 0.0f, -5.0f), wallSize);

    LogCapture log;
    for (float x : {-6.0f, -3.0f, 0.0f, 3.0f})
        EXPECT_EQ(world.onWall(x, 0.5f), 0u) << "the receiver at x " << x;
    EXPECT_EQ(log.count(D_LOG_WARN, "nothing in its box"), 4u);
    EXPECT_EQ(RuntimeDecals::count(&world.scene), 0u);
    EXPECT_NE(world.onWall(6.0f, 0.5f), 0u) << "the plain wall";
}

// R36, R37: a decal dropped when its clip comes back (here past 1,024 vertices) replaced and
// recycled nothing: the smaller decal inside its box stays, and the full pool counts no recycle
TEST(RuntimeDecals, ADroppedDecalTakesNothing){
    DecalWorld world;
    world.grid(64, 2.0f);
    world.frame();
    RuntimeDecals::setProjectMaxDecals(1);
    const Vector3 up(0.0f, 1.0f, 0.0f);
    const uint32_t small = world.spawn(Vector3(0.0f, 0.0f, 0.0f), up, 0.2f);
    ASSERT_NE(small, 0u);
    LogCapture log;
    const uint32_t large = world.spawn(Vector3(0.0f, 0.0f, 0.0f), up, 2.0f);
    EXPECT_FALSE(large != 0 && RuntimeDecals::isAlive(large)) << "past the vertex cap";
    EXPECT_GE(log.count(D_LOG_WARN, "1024"), 1u);
    EXPECT_TRUE(RuntimeDecals::isAlive(small)) << "inside the dropped decal's box and smaller, but nothing replaced it";
    world.frame();
    RuntimeDecalStats stats;
    ASSERT_TRUE(RuntimeDecals::getStats(&world.scene, stats));
    EXPECT_EQ(stats.used, 1u);
    EXPECT_EQ(stats.recycled, 0u) << "the full pool recycled nothing for it";
}

// R33: the clip comes back from a worker and is taken by the update after the spawn's, never the
// spawn's own frame; until then the decal counts as pending and draws nothing
TEST(RuntimeDecals, ClipIsTakenTheFrameAfter){
    DecalWorld world;
    world.wall();
    world.frame();
    jobs::system();
    ASSERT_TRUE(jobs::hasSystem());
    DecalSpawn options;
    options.material = kDecalTexture;
    options.point = Vector3(0.0f, 0.0f, -4.9f);
    options.normal = Vector3(0.0f, 0.0f, 1.0f);
    options.size = Vector3(0.5f, 0.5f, 0.5f);
    world.resolve();
    HeldWorkers held;
    const uint32_t handle = RuntimeDecals::spawn(&world.scene, options);
    ASSERT_NE(handle, 0u);
    EXPECT_TRUE(world.info(handle).pending);
    EXPECT_EQ(RuntimeDecals::count(&world.scene), 1u) << "counted while it clips";
    held.drainClips();
    ASSERT_EQ(RuntimeDecals::clipsInFlight(), 0u);

    world.frame();
    EXPECT_TRUE(world.info(handle).pending) << "the spawn's own frame does not take it, done or not";
    EXPECT_EQ(world.decalMesh(), nullptr) << "nothing drawn before its clip is taken";
    world.frame();
    EXPECT_FALSE(world.info(handle).pending);
    EXPECT_GT(world.info(handle).vertices, 0u);
    EXPECT_NE(world.decalMesh(), nullptr);
    EXPECT_NO_ENGINE_ERRORS();
}

// R39: a decal removed, and a scene deleted, while their clip job waits: nothing of them comes back
// once the job runs
TEST(RuntimeDecals, RemovedOrSceneGoneWhileTheClipRuns){
    DecalWorld world;
    world.wall();
    world.frame();
    auto doomed = std::make_unique<DecalWorld>();
    doomed->wall();
    doomed->frame();
    jobs::system();
    ASSERT_TRUE(jobs::hasSystem());
    DecalSpawn options;
    options.material = kDecalTexture;
    options.point = Vector3(0.0f, 0.0f, -4.9f);
    options.normal = Vector3(0.0f, 0.0f, 1.0f);
    options.size = Vector3(0.5f, 0.5f, 0.5f);
    world.resolve();
    doomed->resolve();

    HeldWorkers held;
    const uint32_t removed = RuntimeDecals::spawn(&world.scene, options);
    const uint32_t orphan = RuntimeDecals::spawn(&doomed->scene, options);
    ASSERT_NE(removed, 0u);
    ASSERT_NE(orphan, 0u);
    ASSERT_TRUE(world.info(removed).pending);
    EXPECT_TRUE(RuntimeDecals::remove(removed));
    doomed.reset();
    EXPECT_FALSE(RuntimeDecals::isAlive(removed));
    EXPECT_FALSE(RuntimeDecals::isAlive(orphan)) << "its scene was deleted";
    held.drainClips();
    ASSERT_EQ(RuntimeDecals::clipsInFlight(), 0u);

    world.frame();
    world.frame();
    RuntimeDecals::finishPending(&world.scene);
    EXPECT_EQ(RuntimeDecals::count(&world.scene), 0u);
    EXPECT_TRUE(RuntimeDecals::list(&world.scene).empty());
    EXPECT_EQ(RuntimeDecals::getMeshEntity(&world.scene, kDecalTexture), NULL_ENTITY) << "the removed decal drew nothing";
    EXPECT_FALSE(RuntimeDecals::isAlive(removed));
    // the scene still takes decals
    EXPECT_NE(world.onWall(0.0f, 0.5f), 0u);
    EXPECT_NO_ENGINE_ERRORS();
}

// R49, AC21: the main thread's gather (a 1 m decal over a 10,000-triangle mesh and a terrain), the
// clip of both on a worker and its result taken, the same over a 200,000-triangle mesh, and a frame
// of 256 decals of one material while they fade. Budgets (0.5 ms gather, 2 ms clip for the first)
// enforced where perfSlack() asks; the rest is measured
TEST(RuntimeDecals, Bench){
    DecalWorld world;
    world.terrain(false);
    const Entity floor = world.place(Vector3(0.0f, kTerrainSurface, 0.0f));
    world.scene.addComponent<MeshComponent>(floor);
    std::vector<Vector3> positions;
    std::vector<uint32_t> indices;
    const int columns = 100, rows = 50;   // 10,000 triangles over 20 x 10 m
    for (int j = 0; j <= rows; j++){
        for (int i = 0; i <= columns; i++)
            positions.push_back(Vector3(-10.0f + 20.0f * (float)i / columns, 0.0f, -5.0f + 10.0f * (float)j / rows));
    }
    for (int j = 0; j < rows; j++){
        for (int i = 0; i < columns; i++){
            const uint32_t a = (uint32_t)(j * (columns + 1) + i);
            const uint32_t b = a + 1, c = a + (uint32_t)(columns + 1), d = c + 1;
            indices.insert(indices.end(), {a, c, b, b, c, d});
        }
    }
    std::string error;
    MeshSystem* meshes = world.scene.getSystem<MeshSystem>().get();
    MeshComponent& mesh = world.scene.getComponent<MeshComponent>(floor);
    ASSERT_TRUE(meshes->createMesh(mesh, positions, {}, {}, {}, indices, false, error)) << error;
    world.frame();
    // the clip on a job, as a game runs it (without a job system the spawn would clip in place)
    jobs::system();
    ASSERT_TRUE(jobs::hasSystem());

    // runs spawns along x from x0: the gather (the spawn) on the main thread, and from the spawn to
    // its result taken (finishPending) less the gather, the bound of the clip and its take; each
    // decal cleared after, so the mesh built stays one decal's
    struct Timing{
        double gatherMs = 0.0;
        double clipMs = 0.0;
        uint32_t vertices = 0;
    };
    auto measure = [](DecalWorld& in, float x0, float y, int runs){
        Timing timing;
        for (int r = 0; r < runs; r++){
            DecalSpawn spawn;
            spawn.material = kDecalTexture;
            spawn.point = Vector3(x0 + 0.3f * (float)r, y, 0.0f);
            spawn.size = Vector3(1.0f, 1.0f, 1.0f);
            const auto start = std::chrono::steady_clock::now();
            const uint32_t handle = RuntimeDecals::spawn(&in.scene, spawn);
            const auto gathered = std::chrono::steady_clock::now();
            RuntimeDecals::finishPending(&in.scene);
            const auto taken = std::chrono::steady_clock::now();
            EXPECT_NE(handle, 0u);
            EXPECT_TRUE(RuntimeDecals::isAlive(handle));
            timing.vertices = in.info(handle).vertices;
            timing.gatherMs += std::chrono::duration<double, std::milli>(gathered - start).count();
            timing.clipMs += std::chrono::duration<double, std::milli>(taken - gathered).count();
            RuntimeDecals::clear(&in.scene);
        }
        timing.gatherMs /= runs;
        timing.clipMs /= runs;
        return timing;
    };
    const int runs = 50;
    const Timing small = measure(world, -8.0f, kTerrainSurface, runs);
    EXPECT_GT(small.vertices, 0u);
    std::printf("[bench] RuntimeDecals 1 m decal over a 10,000-triangle mesh and a terrain: gather %.3f ms on the main thread "
                "(budget 0.5), clip and take %.3f ms (budget 2 for the clip; %u vertices)\n", small.gatherMs, small.clipMs, small.vertices);

    // R49's cost on a large receiver (200,978 triangles, 0.2 m quads). As a model shows it (a parse's
    // immutable bytes) the gather holds the bytes and the job culls: budget 0.5 ms like the small
    // case. A mesh owning its bytes (made by code) has them copied, one memcpy a buffer: measured
    DecalWorld level;
    level.sharedGrid(317, 63.4f);
    level.resolve();
    const Timing shared = measure(level, -7.0f, 0.0f, runs);
    EXPECT_GT(shared.vertices, 0u);
    std::printf("[bench] RuntimeDecals 1 m decal over a 200,978-triangle model mesh (shared bytes): gather %.3f ms on the main thread "
                "(budget 0.5), clip and take %.3f ms (%u vertices)\n", shared.gatherMs, shared.clipMs, shared.vertices);
    DecalWorld procedural;
    procedural.grid(317, 63.4f);
    procedural.frame();
    const Timing owned = measure(procedural, -7.0f, 0.0f, runs);
    EXPECT_GT(owned.vertices, 0u);
    std::printf("[bench] RuntimeDecals 1 m decal over a 200,978-triangle mesh owning its bytes (copied): gather %.3f ms on the main "
                "thread, clip and take %.3f ms (%u vertices)\n", owned.gatherMs, owned.clipMs, owned.vertices);

    // R38: 256 decals of one material, all fading: a frame writes their colours in place; against
    // it, a frame where one decal goes builds the material's mesh again
    DecalWorld faded;
    faded.wall();
    faded.frame();
    DecalSpawn fading;
    fading.lifetime = 1000.0f;
    fading.fade = 1000.0f;
    for (int i = 0; i < 256; i++){
        const float x = -4.5f + 0.6f * (float)(i % 16);
        const float y = -4.5f + 0.6f * (float)(i / 16);
        ASSERT_NE(faded.spawn(Vector3(x, y, -4.9f), Vector3(0.0f, 0.0f, 1.0f), 0.4f, fading), 0u) << i;
    }
    ASSERT_EQ(RuntimeDecals::count(&faded.scene), 256u);
    faded.frame();
    MeshComponent* fadedMesh = faded.decalMesh();
    ASSERT_NE(fadedMesh, nullptr);
    const int frames = 60;
    double fadeMs = 0.0;
    for (int f = 1; f <= frames; f++){
        faded.scene.setSceneTime(0.5 * f);
        const auto start = std::chrono::steady_clock::now();
        RuntimeDecals::update(&faded.scene);
        fadeMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
    fadeMs /= frames;
    EXPECT_LT(fadedMesh->buffer.getVector4(AttributeType::COLOR, 0).w, 1.0f) << "the decals fade";
    std::vector<uint32_t> handles;
    for (const RuntimeDecalInfo& decal : RuntimeDecals::list(&faded.scene))
        handles.push_back(decal.handle);
    double rebuildMs = 0.0;
    for (int f = 0; f < frames; f++){
        faded.scene.setSceneTime(0.5 * (frames + f + 1));
        RuntimeDecals::remove(handles[(size_t)f]);
        const auto start = std::chrono::steady_clock::now();
        RuntimeDecals::update(&faded.scene);
        rebuildMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
    rebuildMs /= frames;
    fadedMesh = faded.decalMesh();
    ASSERT_NE(fadedMesh, nullptr);
    std::printf("[bench] RuntimeDecals 256 decals of one material fading: %.3f ms a frame on the main thread (colours written in place); "
                "%.3f ms a frame that also removes one (the mesh built again); upload a frame %zu bytes of vertices and %zu of indices\n",
                fadeMs, rebuildMs, fadedMesh->buffer.getSize(), fadedMesh->indices.getSize());
#ifdef NDEBUG
    if (const double slack = testsupport::perfSlack(); slack > 0.0){
        EXPECT_LT(small.gatherMs, 0.5 * slack);
        EXPECT_LT(small.clipMs, 2.0 * slack);
        EXPECT_LT(shared.gatherMs, 0.5 * slack) << "a large model receiver";
    }
#endif
}

}  // namespace RuntimeDecalsTest_cpp
