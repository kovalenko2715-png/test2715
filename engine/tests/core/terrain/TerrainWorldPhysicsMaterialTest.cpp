// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// A Terrain World's paged collision takes its surface layers' physics materials
// (docs/specs/physics-gameplay-volumes.md R20, R21 on streamed tiles): each square of a fine
// chunk is baked with its dominant layer's material when the chunk is built from the tile, a ray
// and a contact on a streamed tile report it, and a paint of the tile's blend map bakes again.

#include "TerrainWorldTestSupport.h"
#include "TerrainWorldSceneSupport.h"

#include "Engine.h"
#include "component/RigidbodyComponent.h"
#include "object/physics/Contact3D.h"
#include "object/physics/Rigidbody.h"
#include "physics/PhysicsMaterial.h"
#include "physics/PhysicsSurfaces.h"
#include "physics/TerrainWorldCollision.h"
#include "pool/PhysicsMaterialPool.h"
#include "registry/PhysicsLayers.h"
#include "subsystem/PhysicsSystem.h"
#include "subsystem/RenderSystem.h"

#include <gtest/gtest.h>

#include <cmath>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

namespace TerrainWorldPhysicsMaterialTest_cpp {

using namespace terrainworldtest;
using namespace jasperengine;

#if JASPERENGINE_TERRAIN_WORLD && defined(JASPERENGINE_PHYSICS_3D)
namespace {

    constexpr float kMaterialDt = 1.0f / 60.0f;
    constexpr float kFlatMaxHeight = 40.0f;

    std::string writeMaterial(const std::filesystem::path& folder, const std::string& name, float friction) {
        PhysicsMaterialData data;
        data.friction = friction;
        const std::string path = (folder / name).generic_string();
        std::ofstream(path) << physicsmaterial::write(data);
        return path;
    }

    // tiles -1..0 a side, flat at 10 m; one blend map: layer 0 (red) on each tile's x < half,
    // layer 1 (green) on the rest
    bool writeLayeredWorld(const std::filesystem::path& folder) {
        const WorldLattice lattice = smallLattice(64, 1.0f);
        const uint16_t flat = static_cast<uint16_t>(std::lround(10.0 / kFlatMaxHeight * 65535.0));
        return writePlayerWorld(folder, lattice, kFlatMaxHeight, -1, 0, [flat](int, int) { return flat; }, [lattice](WorldTile& tile) {
            const int side = lattice.blendSide();
            tile.blend.resize(1);
            tile.blend[0].allocate(side, 4, 8, 0);
            for (int z = 0; z < side; z++) {
                for (int x = 0; x < side; x++) {
                    uint8_t* texel = tile.blend[0].texel(x, z);
                    texel[x < side / 2 ? 0 : 1] = 255;
                }
            }
        });
    }

    struct MaterialWorld {
        jasperengine::test::TempDir files;
        Scene scene;
        Entity world = NULL_ENTITY;
        TerrainWorldRuntime* runtime = nullptr;
        std::string ice, rubber;
        float updateTime = 0.0f;
        double now = 0.0;

        MaterialWorld() {
            updateTime = Engine::getUpdateTime();
            Engine::setUpdateTime(kMaterialDt);
            EXPECT_TRUE(writeLayeredWorld(files.path() / "Layers.terrainworld"));
            ice = writeMaterial(files.path(), "ice.physicsmaterial", 0.02f);
            rubber = writeMaterial(files.path(), "rubber.physicsmaterial", 1.0f);
            scene.getSystem<PhysicsSystem>()->setGravity3D(0.0f, -9.81f, 0.0f);
            world = scene.createEntity();
            scene.addComponent<Transform>(world, {});
            scene.addComponent<jasperengine::MeshComponent>(world, {});
            TerrainComponent terrain;
            terrain.surfaceLayers.resize(2);
            terrain.surfaceLayers[0].physicsMaterial = ice;
            terrain.surfaceLayers[1].physicsMaterial = rubber;
            scene.addComponent<TerrainComponent>(world, terrain);
            TerrainWorldComponent component;
            component.worldData.path = (files.path() / "Layers.terrainworld").generic_string();
            component.useCameraFocus = false;
            component.collisionChunkQuads = 32;
            scene.addComponent<TerrainWorldComponent>(world, component);
            RigidbodyComponent body;
            body.type = BodyType::STATIC;
            scene.addComponent<RigidbodyComponent>(world, body);
            std::string error;
            runtime = scene.getSystem<TerrainWorldSystem>()->ensureRuntime(world, &error);
            EXPECT_NE(runtime, nullptr) << error;
            scene.getSystem<PhysicsSystem>()->load();
        }

        ~MaterialWorld() {
            PhysicsMaterialPool::invalidate(ice);
            PhysicsMaterialPool::invalidate(rubber);
            Engine::setUpdateTime(updateTime);
        }

        void resolveTransforms() {
            auto transforms = scene.getComponentArray<Transform>();
            for (size_t i = 0; i < transforms->size(); i++) {
                Transform& transform = transforms->getComponentFromIndex(i);
                if (transform.needUpdate) scene.getSystem<RenderSystem>()->updateTransform(transform, transforms->getEntity(i));
            }
        }

        // a fixed step, then the jobs and the world's pump (its collision swap)
        void frame() {
            resolveTransforms();
            scene.fixedUpdate(kMaterialDt);
            drainTerrainJobs();
            now += kMaterialDt;
            scene.getSystem<TerrainWorldSystem>()->pump(now);
            resolveTransforms();
        }

        bool frameUntil(const std::function<bool()>& condition, int frames = 1200) {
            for (int i = 0; i < frames; i++) {
                frame();
                if (condition()) return true;
            }
            return false;
        }

        // what is under (x, z): the material a ray down reports, and its part (the layer)
        std::string materialUnder(float x, float z, int* part = nullptr) {
            const RayReturn hit = Physics::raycast(&scene, Vector3(x, 30.0f, z), Vector3(0, -1, 0), 40.0f);
            EXPECT_TRUE(hit.hit) << "at " << x << ", " << z;
            EXPECT_EQ(hit.body, world);
            if (part) *part = hit.part;
            return PhysicsSurfaces::materialOf3D(&scene, hit.body, static_cast<int>(hit.colliderIndex), hit.part).getPath();
        }

        bool fineUnder(float x, float z) {
            const RayReturn hit = Physics::raycast(&scene, Vector3(x, 30.0f, z), Vector3(0, -1, 0), 40.0f);
            return hit.hit && hit.part >= 0;
        }
    };

}

TEST(TerrainWorldPhysicsMaterial, RaysAndContactsOnAStreamedTileReportTheLayer) {
    MaterialWorld w;
    ASSERT_TRUE(w.runtime);
    ASSERT_TRUE(w.frameUntil([&] { return w.runtime->isReady(); }));
    w.runtime->addFocus(32.0f, 32.0f, 0.5f);
    ASSERT_TRUE(w.frameUntil([&] { return w.runtime->collision && w.runtime->collision->fineBodies() > 0 && w.fineUnder(10.0f, 20.0f) && w.fineUnder(50.0f, 20.0f); }))
        << "the fine chunks round the focus were built";

    int part = 7;
    EXPECT_EQ(w.materialUnder(10.0f, 20.0f, &part), w.ice) << "layer 0's squares";
    EXPECT_EQ(part, 0);
    EXPECT_EQ(w.materialUnder(50.0f, 20.0f, &part), w.rubber) << "layer 1's squares";
    EXPECT_EQ(part, 1);

    // a crate dropped on layer 1: its contact with the World carries the layer's material
    std::vector<std::string> seen;
    w.scene.getSystem<PhysicsSystem>()->onContactAdded3D.add("test", std::function<void(Rigidbody, Rigidbody, Contact3D)>(
        [&](Rigidbody, Rigidbody, Contact3D contact) {
            seen.push_back(contact.getMaterial1().getPath() + "|" + contact.getMaterial2().getPath());
        }));
    const Entity crate = w.scene.createEntity();
    Transform transform;
    transform.position = Vector3(50.0f, 11.0f, 20.0f);
    w.scene.addComponent<Transform>(crate, transform);
    RigidbodyComponent body;
    body.type = BodyType::DYNAMIC;
    body.colliders.resize(1);
    body.colliders[0].type = Collider3DType::BOX;
    w.scene.addComponent<RigidbodyComponent>(crate, body);
    ASSERT_TRUE(w.frameUntil([&] { return !seen.empty(); }, 300)) << "the crate lands";
    EXPECT_NE(seen.front().find(w.rubber), std::string::npos) << seen.front();
    w.scene.getSystem<PhysicsSystem>()->onContactAdded3D.remove("test");
}

TEST(TerrainWorldPhysicsMaterial, APaintOnTheTileBakesItsSquaresAgain) {
    MaterialWorld w;
    ASSERT_TRUE(w.runtime);
    ASSERT_TRUE(w.frameUntil([&] { return w.runtime->isReady(); }));
    w.runtime->addFocus(32.0f, 32.0f, 0.5f);
    ASSERT_TRUE(w.frameUntil([&] { return w.runtime->collision && w.fineUnder(50.0f, 20.0f); }));
    ASSERT_EQ(w.materialUnder(50.0f, 20.0f), w.rubber);

    // layer 0 painted over tile (0, 0)'s blend texels 20..32 (x 40..64 m), every row
    const WorldLattice& lattice = w.runtime->lattice();
    const int origin = lattice.blendOrigin();
    const int side = lattice.blendSide();
    const TexelRect rect{origin + 20, origin, 13, side};
    std::vector<float> values(static_cast<size_t>(rect.area()) * 4, 0.0f);
    for (size_t texel = 0; texel < static_cast<size_t>(rect.area()); texel++) values[texel * 4] = 1.0f;
    const WriteResult written = w.runtime->store().write(MapId{MapKind::Blend, 0}, rect, values);
    ASSERT_TRUE(written.ok) << written.error;
    ASSERT_TRUE(w.frameUntil([&] { return w.fineUnder(50.0f, 20.0f) && w.materialUnder(50.0f, 20.0f) == w.ice; }, 600))
        << "the chunk was built again with the painted layer";
    EXPECT_EQ(w.materialUnder(10.0f, 20.0f), w.ice);
}

TEST(TerrainWorldPhysicsMaterial, ALayerMaterialChangeBakesAgain) {
    MaterialWorld w;
    ASSERT_TRUE(w.runtime);
    ASSERT_TRUE(w.frameUntil([&] { return w.runtime->isReady(); }));
    w.runtime->addFocus(32.0f, 32.0f, 0.5f);
    ASSERT_TRUE(w.frameUntil([&] { return w.runtime->collision && w.fineUnder(50.0f, 20.0f); }));
    const std::string mud = writeMaterial(w.files.path(), "mud.physicsmaterial", 0.7f);
    w.scene.getComponent<TerrainComponent>(w.world).surfaceLayers[1].physicsMaterial = mud;
    EXPECT_TRUE(w.frameUntil([&] { return w.fineUnder(50.0f, 20.0f) && w.materialUnder(50.0f, 20.0f) == mud; }, 600));
    // no layer material left: one surface, the World's (none), no part
    w.scene.getComponent<TerrainComponent>(w.world).surfaceLayers[0].physicsMaterial.clear();
    w.scene.getComponent<TerrainComponent>(w.world).surfaceLayers[1].physicsMaterial.clear();
    EXPECT_TRUE(w.frameUntil([&] {
        const RayReturn hit = Physics::raycast(&w.scene, Vector3(50.0f, 30.0f, 20.0f), Vector3(0, -1, 0), 40.0f);
        return hit.hit && hit.part < 0;
    }, 600));
    PhysicsMaterialPool::invalidate(mud);
}

#endif

}  // namespace TerrainWorldPhysicsMaterialTest_cpp
