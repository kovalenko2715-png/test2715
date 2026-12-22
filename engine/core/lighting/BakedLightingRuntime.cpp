// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BakedLightingRuntime.h"

#include "Scene.h"
#include "component/LightComponent.h"
#include "component/MeshComponent.h"
#include "component/Transform.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;

namespace {

    // a world transform equal to the baked one but for float noise
    bool sameBakedTransform(const Matrix4& current, const float baked[16]){
        for (int c = 0; c < 4; c++){
            for (int r = 0; r < 4; r++){
                const float value = baked[c * 4 + r];
                if (std::fabs(current.get(c, r) - value) > 1e-4f * (1.0f + std::fabs(value)))
                    return false;
            }
        }
        return true;
    }

    bool takesBakedLighting(const LightComponent& light){
        return light.bakeMode == LightBakeMode::MIXED && (light.type == LightType::POINT || light.type == LightType::SPOT);
    }

}

BakedLightingRuntime::BakedLightingRuntime(Scene* scene): scene(scene){
}

void BakedLightingRuntime::setData(std::shared_ptr<const BakedLightingData> newData){
    if (newData && newData->empty() && newData->layers.empty())
        newData.reset();
    {
        std::lock_guard<std::mutex> lock(structureMutex);
        data = std::move(newData);
    }
    dataGeneration++;
    if (data)
        probeIndex.build(data->probes, data->probeSpacing);
    else
        probeIndex.clear();
    // a new bake decides again what is stale
    staleLights.clear();
    dataRevision++;
    resolve();
    stateRevision++;
}

void BakedLightingRuntime::clear(){
    setData(nullptr);
}

void BakedLightingRuntime::setLightStale(Entity light, bool stale){
    const bool changed = stale ? staleLights.insert(light).second : staleLights.erase(light) > 0;
    if (changed)
        stateRevision++;
}

void BakedLightingRuntime::clearStale(){
    if (!staleLights.empty()){
        staleLights.clear();
        stateRevision++;
    }
}

const BakedLightingRuntime::LightEntry* BakedLightingRuntime::findLight(Entity light) const{
    auto found = lights.find(light);
    return found != lights.end() ? &found->second : nullptr;
}

LightBakeState BakedLightingRuntime::getLightState(Entity light) const{
    const LightComponent* component = scene->findComponent<LightComponent>(light);
    if (!component || !takesBakedLighting(*component))
        return LightBakeState::NONE;
    const LightEntry* entry = findLight(light);
    if (!entry)
        return LightBakeState::NOT_BAKED;
    if (data->lights[entry->index].state == LightBakeState::OVERFLOWED)
        return LightBakeState::OVERFLOWED;
    if (staleLights.count(light))
        return LightBakeState::STALE;
    return LightBakeState::BAKED;
}

bool BakedLightingRuntime::isLightDemoted(Entity light) const{
    const LightEntry* entry = findLight(light);
    return entry && entry->demoted;
}

bool BakedLightingRuntime::getLightSampling(Entity light, LightSampling& sampling) const{
    sampling = LightSampling();
    const LightEntry* entry = findLight(light);
    if (!entry || entry->demoted)
        return false;
    // the Mode is read live: Realtime from a script stops the sampling at once (R35)
    if (getLightState(light) != LightBakeState::BAKED)
        return false;
    const BakedLight& baked = data->lights[entry->index];
    const bool mask = baked.maskChannel >= 0 && baked.maskChannel < data->maskLayersPerPage * 4;
    const int tiles = data->depthTilesPerRow() * data->depthTilesPerRow();
    const bool tile = baked.depthTile >= 0 && baked.depthTile < tiles && !data->depth.empty();
    if (!mask && !tile)
        return false;
    sampling.maskChannel = mask ? baked.maskChannel : -1;
    sampling.depthTile = tile ? baked.depthTile : -1;
    sampling.bakedRange = baked.range;
    if (baked.bounceChannel >= 0 && baked.bounceChannel < data->bounceLayersPerPage * 4){
        sampling.bounceChannel = baked.bounceChannel;
        sampling.bounceScale = baked.bounceScale;
    }
    return true;
}

bool BakedLightingRuntime::getReceiver(Entity mesh, uint32_t submesh, ReceiverPlacement& placement) const{
    auto found = meshes.find(mesh);
    if (found == meshes.end() || found->second.moved)
        return false;
    for (uint32_t index : found->second.receivers){
        const BakedReceiver& receiver = data->receivers[index];
        if (receiver.submesh != submesh)
            continue;
        const float pageSize = (float)std::max(data->pageSize, 1);
        placement.firstMaskLayer = receiver.page * data->maskLayersPerPage;
        placement.maskLayers = data->maskLayersPerPage;
        placement.bounceLayers = data->bounceLayersPerPage;
        placement.firstBounceLayer = data->bounceLayersPerPage > 0 ? data->bounceLayer(receiver.page, 0) : -1;
        placement.indirectLayer = data->hasIndirect() ? data->indirectLayer(receiver.page) : -1;
        placement.indirectScale = data->indirectScale;
        placement.bounceColourLayer = data->bounceColourLayersPerPage > 0 ? data->bounceColourLayer(receiver.page) : -1;
        // the UV's continuous texel position (BakedLightingData.h), in the page's [0,1]
        placement.scaleOffset = Vector4((float)receiver.size / pageSize, (float)receiver.size / pageSize,
                                        (float)(receiver.x + bakedlighting::RECEIVER_PADDING) / pageSize,
                                        (float)(receiver.y + bakedlighting::RECEIVER_PADDING) / pageSize);
        return true;
    }
    return false;
}

bool BakedLightingRuntime::isReceiver(Entity mesh, uint32_t submesh) const{
    auto found = meshes.find(mesh);
    // a receiver reads masks or, with Baked Indirect alone, its indirect layer
    if (found == meshes.end() || (data->maskLayersPerPage <= 0 && !data->hasIndirect()))
        return false;
    for (uint32_t index : found->second.receivers){
        if (data->receivers[index].submesh == submesh)
            return true;
    }
    return false;
}

uint8_t BakedLightingRuntime::receiverField(Entity mesh, uint32_t submesh) const{
    std::lock_guard<std::mutex> lock(structureMutex);
    if (!data || !isReceiver(mesh, submesh))
        return 0;
    return data->bounceLayersPerPage > 0 ? 3 : 2;
}

bool BakedLightingRuntime::sampleProbes(const Vector3& at, lightprobes::Blend& out) const{
    if (!data || data->probes.empty()){
        out = lightprobes::Blend();
        return false;
    }
    probeBlends++;
    return probeIndex.blend(data->probes, at, out);
}

bool BakedLightingRuntime::hasDepthTiles() const{
    return data && data->depthAtlasSize > 0 && data->depthTileSize > 0 && !data->depth.empty();
}

bool BakedLightingRuntime::isSamplingReceiver(Entity mesh) const{
    auto found = meshes.find(mesh);
    return found != meshes.end() && !found->second.moved;
}

float BakedLightingRuntime::getReceiverCoverage(Entity mesh, Entity light) const{
    auto found = meshes.find(mesh);
    if (found == meshes.end() || found->second.moved)
        return NO_RESTRICTION;
    const LightEntry* entry = findLight(light);
    if (!entry)
        return NOT_LISTED;
    const std::vector<std::pair<uint32_t, float>>& coverage = found->second.coverage;
    auto it = std::lower_bound(coverage.begin(), coverage.end(), std::make_pair(entry->index, -1.0f));
    return (it != coverage.end() && it->first == entry->index) ? it->second : NOT_LISTED;
}

void BakedLightingRuntime::lightChanged(Entity light){
    if (lights.count(light))
        dirtyLights.push_back(light);
}

void BakedLightingRuntime::transformChanged(Entity entity){
    if (meshes.count(entity))
        dirtyMeshes.push_back(entity);
}

void BakedLightingRuntime::structureChanged(){
    if (data)
        structureDirty = true;
}

bool BakedLightingRuntime::update(){
    bool changed = false;
    if (structureDirty){
        structureDirty = false;
        resolve();
        changed = true;
    }
    for (Entity entity : dirtyLights){
        auto found = lights.find(entity);
        if (found != lights.end())
            changed = checkLight(entity, found->second) || changed;
    }
    dirtyLights.clear();
    for (Entity entity : dirtyMeshes){
        auto found = meshes.find(entity);
        if (found != meshes.end())
            changed = checkMesh(entity, found->second) || changed;
    }
    dirtyMeshes.clear();
    if (changed)
        stateRevision++;
    return changed;
}

bool BakedLightingRuntime::checkLight(Entity entity, LightEntry& entry){
    guardChecks++;
    const BakedLight& baked = data->lights[entry.index];
    const LightComponent* light = scene->findComponent<LightComponent>(entity);
    const Transform* transform = scene->findComponent<Transform>(entity);
    bool demoted = true;
    if (light && transform){
        // R11: within 1 cm of its baked place and at or under its baked range
        const float distance = (transform->worldPosition - baked.position).length();
        demoted = distance > bakedlighting::POSITION_TOLERANCE || light->range > baked.range + 1e-5f;
    }
    if (demoted == entry.demoted)
        return false;
    entry.demoted = demoted;
    return true;
}

bool BakedLightingRuntime::checkMesh(Entity entity, MeshEntry& entry){
    guardChecks++;
    const Transform* transform = scene->findComponent<Transform>(entity);
    bool moved = true;
    if (transform && !entry.receivers.empty())
        moved = !sameBakedTransform(transform->modelMatrix, data->receivers[entry.receivers[0]].worldTransform);
    if (moved == entry.moved)
        return false;
    entry.moved = moved;
    return true;
}

void BakedLightingRuntime::resolve(){
    std::lock_guard<std::mutex> lock(structureMutex);
    lights.clear();
    meshes.clear();
    dirtyLights.clear();
    dirtyMeshes.clear();
    if (!data)
        return;

    // R85: an entry whose entity is missing, or no longer a light or a mesh, is ignored
    for (uint32_t i = 0; i < (uint32_t)data->lights.size(); i++){
        const Entity entity = data->lights[i].entity;
        if (entity == NULL_ENTITY || !scene->isEntityCreated(entity) || !scene->findComponent<LightComponent>(entity))
            continue;
        LightEntry& entry = lights[entity];
        entry.index = i;
        checkLight(entity, entry);
    }

    std::unordered_map<Entity, std::unordered_map<uint32_t, float>> weighted;
    std::unordered_map<Entity, float> texels;
    for (uint32_t i = 0; i < (uint32_t)data->receivers.size(); i++){
        const BakedReceiver& receiver = data->receivers[i];
        const Entity entity = receiver.entity;
        if (entity == NULL_ENTITY || !scene->isEntityCreated(entity) || !scene->findComponent<MeshComponent>(entity))
            continue;
        if (receiver.page < 0 || receiver.page >= data->pageCount || receiver.size <= 0)
            continue;
        meshes[entity].receivers.push_back(i);
        const float area = (float)receiver.size * (float)receiver.size;
        texels[entity] += area;
        for (const BakedReceiverLight& reach : receiver.lights){
            if (reach.light < data->lights.size())
                weighted[entity][reach.light] += area * ((float)reach.meanCoverage / 255.0f);
        }
    }
    for (auto& [entity, entry] : meshes){
        const float total = std::max(texels[entity], 1.0f);
        for (const auto& [light, sum] : weighted[entity])
            entry.coverage.emplace_back(light, sum / total);
        std::sort(entry.coverage.begin(), entry.coverage.end());
        checkMesh(entity, entry);
    }
}
