// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "JoltTerrainRefresh.h"
#include "physics/PhysicsSurfaces.h"

#include "Log.h"
#include "Scene.h"
#include "component/RigidbodyComponent.h"
#include "component/TerrainComponent.h"
#include "component/Transform.h"
#include "math/Vector3.h"
#include "object/TerrainEdit.h"
#include "physics/JoltShapeBuilder.h"
#include "physics/JoltSurfaceMaterial.h"
#include "subsystem/PhysicsSystem.h"

#ifdef JASPERENGINE_PHYSICS_3D
#include "Jolt/Physics/Body/BodyInterface.h"
#include "Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h"
#include "Jolt/Physics/Collision/ObjectLayer.h"
#include "Jolt/Geometry/AABox.h"
#endif

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace jasperengine;

HeightFieldBlock JoltTerrainRefresh::blockOver(float terrainSize, unsigned int samples, unsigned int paddedSamples, unsigned int blockSize,
                                               float minX, float minZ, float maxX, float maxZ, float mirrorX, float mirrorZ) {
    HeightFieldBlock block;
    if (samples < 2 || terrainSize <= 0.0f || blockSize == 0 || paddedSamples < samples) return block;
    const float half = terrainSize * 0.5f;
    const float spacing = terrainSize / static_cast<float>(samples - 1);

    // sample i sits at mirror * (-half + spacing * i)
    auto range = [&](float low, float high, float mirror, unsigned int& first, unsigned int& count) {
        const float a = mirror * low;
        const float b = mirror * high;
        const double lowSample = std::floor((std::min(a, b) + half) / spacing) - 1.0;
        const double highSample = std::ceil((std::max(a, b) + half) / spacing) + 1.0;
        const double clippedLow = std::max(0.0, lowSample);
        const double clippedHigh = std::min(static_cast<double>(samples - 1), highSample);
        if (clippedHigh < clippedLow) {
            count = 0;
            return;
        }
        const unsigned int start = static_cast<unsigned int>(clippedLow) / blockSize * blockSize;
        const unsigned int end = std::min(paddedSamples, (static_cast<unsigned int>(clippedHigh) / blockSize + 1) * blockSize);
        first = start;
        count = end - start;
    };
    range(minX, maxX, mirrorX, block.x, block.w);
    range(minZ, maxZ, mirrorZ, block.y, block.h);
    if (block.w == 0 || block.h == 0) block = HeightFieldBlock{};
    return block;
}

#ifdef JASPERENGINE_PHYSICS_3D

bool JoltTerrainRefresh::refreshShape(Scene* scene, TerrainComponent& terrain, const Vector3& scale, unsigned int samplesSize,
                                      JPH::HeightFieldShape& shape, const HeightFieldBlock& block, JPH::TempAllocator& allocator) {
    if (block.empty()) return true;
    const unsigned int padded = shape.GetSampleCount();
    if (static_cast<float>(block.w) * static_cast<float>(block.h) > REBUILD_SHARE * static_cast<float>(padded) * static_cast<float>(padded)) {
        return false;
    }

    // inside the samples the build had; the padding Jolt added past them stays without collision
    const unsigned int realW = block.x < samplesSize ? std::min(block.w, samplesSize - block.x) : 0;
    const unsigned int realH = block.y < samplesSize ? std::min(block.h, samplesSize - block.y) : 0;
    std::vector<float> local(static_cast<size_t>(realW) * realH);
    if (realW > 0 && realH > 0) {
        JoltShapeBuilder::sampleHeightField(scene, terrain, scale, samplesSize, block.x, block.y, realW, realH, local.data());
    }

    // the shape holds heights scaled by the entity, as the build gave it them
    const float scaleY = std::fabs(scale.y);
    const float lowest = shape.GetMinHeightValue();
    const float highest = shape.GetMaxHeightValue();
    std::vector<float> heights(static_cast<size_t>(block.w) * block.h, JPH::HeightFieldShapeConstants::cNoCollisionValue);
    for (unsigned int y = 0; y < realH; y++) {
        for (unsigned int x = 0; x < realW; x++) {
            const float value = local[static_cast<size_t>(y) * realW + x];
            if (value == JPH::HeightFieldShapeConstants::cNoCollisionValue) continue;
            const float scaled = value * scaleY;
            // SetHeights would clamp it: a terrain built without its range reserved is built again
            if (scaled < lowest || scaled > highest) return false;
            heights[static_cast<size_t>(y) * block.w + x] = scaled;
        }
    }
    shape.SetHeights(block.x, block.y, block.w, block.h, heights.data(), static_cast<intptr_t>(block.w), allocator);
    return true;
}

namespace {

    // The body-local box a refreshed block covers, in world space, for the bodies to wake
    JPH::AABox worldBoxOf(const Transform& transform, const TerrainComponent& terrain, const TerrainEditState& state) {
        const float low = std::min(0.0f, terrain.maxHeight);
        const float high = std::max(0.0f, terrain.maxHeight);
        JPH::AABox box;
        for (int corner = 0; corner < 8; corner++) {
            const Vector3 local((corner & 1) ? state.collisionMaxX : state.collisionMinX, (corner & 2) ? high : low,
                                (corner & 4) ? state.collisionMaxZ : state.collisionMinZ);
            const Vector3 world = transform.modelMatrix * local;
            box.Encapsulate(JPH::Vec3(world.x, world.y, world.z));
        }
        // a body resting on the old surface sits a little above it
        box.ExpandBy(JPH::Vec3::sReplicate(0.1f));
        return box;
    }

}

#endif

void JoltTerrainRefresh::refreshMaterials(Scene* scene, PhysicsSystem& physics) {
#ifdef JASPERENGINE_PHYSICS_3D
    auto terrains = scene->getComponentArray<TerrainComponent>();
    auto rigidbodies = scene->getComponentArray<RigidbodyComponent>();
    for (size_t t = 0; t < terrains->size(); t++) {
        TerrainComponent& terrain = terrains->getComponentFromIndex(t);
        if (!terrain.editState || !terrain.editState->materialsDirty) continue;
        TerrainEditState& state = *terrain.editState;
        const Entity terrainEntity = terrains->getEntity(t);
        bool waiting = false;
        for (size_t b = 0; b < rigidbodies->size(); b++) {
            RigidbodyComponent& body = rigidbodies->getComponentFromIndex(b);
            const Entity bodyEntity = rigidbodies->getEntity(b);
            for (Collider3D& collider : body.colliders) {
                if (collider.type != Collider3DType::HEIGHTFIELD) continue;
                if ((collider.sourceEntity == NULL_ENTITY ? bodyEntity : collider.sourceEntity) != terrainEntity) continue;
                if (!collider.shape || body.body.IsInvalid() || collider.dirty) continue;
                if (collider.partSurfaces.empty() && PhysicsSurfaces::partCount(scene, bodyEntity, collider) == 0) continue;
                // a layer that had no material when the shape was built: built again with it
                if (PhysicsSurfaces::partCount(scene, bodyEntity, collider) != collider.partSurfaces.size()) {
                    collider.dirty = true;
                    body.needUpdateColliders = true;
                    continue;
                }
                bool missing = false;
                for (size_t layer = 0; layer < collider.partSurfaces.size(); layer++) {
                    // gained, lost or changed: the shape's list is built again
                    const std::string path = PhysicsSurfaces::partPath(scene, bodyEntity, collider, (int)layer);
                    const JoltSurfaceMaterial* surface = collider.partSurfaces[layer].GetPtr();
                    missing = missing || (!surface) != path.empty() || (surface && surface->partPath != path);
                }
                if (missing) {
                    collider.dirty = true;
                    body.needUpdateColliders = true;
                    continue;
                }
                const Vector3 scale = JoltShapeBuilder::entityWorldScale(scene, bodyEntity);
                const unsigned int samples = std::max(collider.samplesSize == 0 ? JoltShapeBuilder::defaultHeightFieldSamples(terrain) : collider.samplesSize, 4u);
                JPH::HeightFieldShape& shape = const_cast<JPH::HeightFieldShape&>(static_cast<const JPH::HeightFieldShape&>(*collider.shape));
                const HeightFieldBlock block = blockOver(terrain.terrainSize, samples, shape.GetSampleCount(), 1, state.materialMinX, state.materialMinZ,
                                                         state.materialMaxX, state.materialMaxZ, scale.x < 0.0f ? -1.0f : 1.0f, scale.z < 0.0f ? -1.0f : 1.0f);
                // squares, one fewer than samples a side
                const unsigned int cells = samples - 1;
                if (block.empty() || block.x >= cells || block.y >= cells) continue;
                const unsigned int w = std::min(block.w, cells - block.x);
                const unsigned int h = std::min(block.h, cells - block.y);
                std::vector<int> layers;
                if (!PhysicsSurfaces::cellLayers(terrain, scale, samples, block.x, block.y, w, h, layers)){
                    // no pixels yet: asked again next step, for a while
                    waiting = true;
                    continue;
                }
                // the shape's list: the base, then the layers with a material, in order (JoltShapeBuilder::partMaterialList)
                std::vector<uint8_t> layerIndex(collider.partSurfaces.size(), 0);
                uint8_t next = 1;
                for (size_t layer = 0; layer < collider.partSurfaces.size(); layer++) {
                    if (collider.partSurfaces[layer] && next < 255) layerIndex[layer] = next++;
                }
                std::vector<uint8_t> indices(layers.size(), 0);
                for (size_t cell = 0; cell < layers.size(); cell++) {
                    const int layer = layers[cell];
                    indices[cell] = (layer >= 0 && (size_t)layer < layerIndex.size()) ? layerIndex[(size_t)layer] : 0;
                }
                if (!shape.SetMaterials(block.x, block.y, w, h, indices.data(), (intptr_t)w, nullptr, JoltShapeBuilder::sharedPhysicsTempAllocator())) {
                    collider.dirty = true;
                    body.needUpdateColliders = true;
                }
            }
        }
        // blend maps that never get pixels on the CPU (released after load) stop the retries
        constexpr int MAX_WAIT_STEPS = 600;
        if (waiting && ++state.materialsWaitSteps < MAX_WAIT_STEPS) continue;
        if (waiting) {
            Log::warn("Terrain '%s': its blend maps have no pixels on the CPU, so its layers' physics materials do not apply", scene->getEntityName(terrainEntity).c_str());
        }
        state.materialsWaitSteps = 0;
        state.materialsDirty = false;
    }
    (void)physics;
#else
    (void)scene;
    (void)physics;
#endif
}

void JoltTerrainRefresh::apply(Scene* scene, PhysicsSystem& physics) {
#ifdef JASPERENGINE_PHYSICS_3D
    auto terrains = scene->getComponentArray<TerrainComponent>();
    bool pending = false;
    for (size_t t = 0; t < terrains->size() && !pending; t++) {
        const TerrainComponent& terrain = terrains->getComponentFromIndex(t);
        pending = terrain.editState && (terrain.editState->collisionDirty || terrain.editState->materialsDirty);
    }
    if (!pending) return;
    refreshMaterials(scene, physics);

    JPH::BodyInterface& bodies = physics.getBodyInterface3D();
    auto rigidbodies = scene->getComponentArray<RigidbodyComponent>();
    for (size_t t = 0; t < terrains->size(); t++) {
        TerrainComponent& terrain = terrains->getComponentFromIndex(t);
        if (!terrain.editState || !terrain.editState->collisionDirty) continue;
        TerrainEditState& state = *terrain.editState;
        const Entity terrainEntity = terrains->getEntity(t);

        for (size_t b = 0; b < rigidbodies->size(); b++) {
            RigidbodyComponent& body = rigidbodies->getComponentFromIndex(b);
            const Entity bodyEntity = rigidbodies->getEntity(b);
            for (Collider3D& collider : body.colliders) {
                if (collider.type != Collider3DType::HEIGHTFIELD) continue;
                if ((collider.sourceEntity == NULL_ENTITY ? bodyEntity : collider.sourceEntity) != terrainEntity) continue;
                // a collider not built yet will read the map as it is
                if (!collider.shape || body.body.IsInvalid() || collider.dirty) continue;

                const Vector3 scale = JoltShapeBuilder::entityWorldScale(scene, bodyEntity);
                const unsigned int samples = std::max(collider.samplesSize == 0 ? JoltShapeBuilder::defaultHeightFieldSamples(terrain) : collider.samplesSize, 4u);
                JPH::HeightFieldShape& shape = const_cast<JPH::HeightFieldShape&>(static_cast<const JPH::HeightFieldShape&>(*collider.shape));
                const unsigned int blockSize = shape.GetBlockSize();
                // the map's size moved under it (an import): the shape counts other samples now
                const bool sameLattice = shape.GetSampleCount() == (samples + blockSize - 1) / blockSize * blockSize;
                // in place only where the body's shape is the collider's own: a compound keeps its
                // children's bounds and a centre-of-mass offset wraps it
                const bool inPlace = sameLattice && bodies.GetShape(body.body).GetPtr() == collider.shape.GetPtr();

                const HeightFieldBlock block = blockOver(terrain.terrainSize, samples, shape.GetSampleCount(), blockSize,
                                                         state.collisionMinX, state.collisionMinZ, state.collisionMaxX, state.collisionMaxZ,
                                                         scale.x < 0.0f ? -1.0f : 1.0f, scale.z < 0.0f ? -1.0f : 1.0f);
                if (block.empty()) continue;

                const JPH::Vec3 centre = shape.GetCenterOfMass();
                if (inPlace && refreshShape(scene, terrain, scale, samples, shape, block, JoltShapeBuilder::sharedPhysicsTempAllocator())) {
                    bodies.NotifyShapeChanged(body.body, centre, false, JPH::EActivation::DontActivate);
                } else {
                    collider.dirty = true;
                    body.needUpdateColliders = true;
                }
            }
        }
        // what rests on the old surface wakes to the new one, sleeping or not
        if (Transform* transform = scene->findComponent<Transform>(terrainEntity)) {
            bodies.ActivateBodiesInAABox(worldBoxOf(*transform, terrain, state), {}, {});
        }
        state.collisionDirty = false;
    }
#else
    (void)scene;
    (void)physics;
#endif
}
