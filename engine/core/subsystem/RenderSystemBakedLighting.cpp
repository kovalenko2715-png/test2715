// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// S105's baked lighting in the renderer (docs/specs/S105-baked-dynamic-lighting.md R31-R36, R49,
// R53-R58, R69): the scene's array texture, each light's per-light vector, a baked receiver's
// members of its lights' block, and the Scene view's baked Draw Modes. Hooked from RenderSystem.cpp
// and RenderSystemLighting.cpp; a scene that never had baked data (Scene::findBakedLightingRuntime null)
// does none of it.

#include "RenderSystem.h"

#include "Log.h"
#include "Scene.h"
#include "component/LightComponent.h"
#include "component/MeshComponent.h"
#include "component/Transform.h"
#include "lighting/BakedLightingRuntime.h"
#include "lighting/LightPatterns.h"
#include "render/LightingTiers.h"
#include "jobs/JobSystem.h"
#include "pool/ShaderPool.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

using namespace jasperengine;

Vector4 RenderSystem::packBakedLight(const BakedLightingRuntime* baked, Entity entity, const LightComponent& light){
    BakedLightingRuntime::LightSampling sampling;
    const bool samples = baked && baked->getLightSampling(entity, sampling);
    // a pattern on a point or spot light, sampling the bake or not (R43)
    const int pattern = (light.type == LightType::POINT || light.type == LightType::SPOT) ? ((int)light.pattern & 15) : 0;
    if (!samples && pattern == 0)
        return Vector4(0.0f, 0.0f, 0.0f, 0.0f);
    // (includes/baked_lighting.glsl): the ids, an integer of 24 bits, exact in a float. A depth tile
    // past the 11 bits it has draws as one without a tile
    const int mask = (samples && sampling.maskChannel >= 0) ? ((sampling.maskChannel + 1) & 31) : 0;
    const int bounce = (samples && sampling.bounceChannel >= 0) ? ((sampling.bounceChannel + 1) & 15) : 0;
    const int tile = (samples && sampling.depthTile >= 0 && sampling.depthTile + 1 < 2048) ? sampling.depthTile + 1 : 0;
    const float ids = (float)(mask | (bounce << 5) | (pattern << 9) | (tile << 13));
    float bounceScale = 0.0f;
    float tint = 0.0f;
    if (bounce != 0){
        const Vector3 color(std::max(light.bounceTint.x, 0.0f), std::max(light.bounceTint.y, 0.0f), std::max(light.bounceTint.z, 0.0f));
        const float largest = std::max(color.x, std::max(color.y, color.z));
        if (largest > 0.0f){
            bounceScale = std::max(light.indirectMultiplier, 0.0f) * sampling.bounceScale * largest;
            const int r = (int)std::lround(color.x / largest * 255.0f);
            const int g = (int)std::lround(color.y / largest * 255.0f);
            const int b = (int)std::lround(color.z / largest * 255.0f);
            tint = (float)(r | (g << 8) | (b << 16));
        }
    }
    return Vector4(ids, samples ? std::clamp(light.shadowStrength, 0.0f, 1.0f) : 0.0f, bounceScale, tint);
}

Vector4 RenderSystem::packBakedLight2(const BakedLightingRuntime* baked, Entity entity, const LightComponent& light, double seconds){
    Vector4 values(0.0f, 0.0f, 0.0f, 0.0f);
    if (light.pattern != LightPattern::NONE && (light.type == LightType::POINT || light.type == LightType::SPOT))
        values = LightPatterns::shaderParams(light, seconds);
    BakedLightingRuntime::LightSampling sampling;
    if (baked && baked->getLightSampling(entity, sampling) && sampling.depthTile >= 0)
        values.w = sampling.bakedRange;
    return values;
}

// a .lightbake read by the engine (syncBakedLightingFile)
namespace jasperengine {
    struct RenderSystem::BakedLightingLoad {
        std::string path;
        std::shared_ptr<BakedLightingData> data;
        std::string error;
        bool ok = false;
    };
}

void RenderSystem::syncBakedLightingFile(bool wait){
    const std::string& path = scene->getBakedLighting().path;
    BakedLightingRuntime* runtime = scene->findBakedLightingRuntime();
    // what the engine loaded itself goes with the reference (data the editor handed over is the editor's)
    const bool ownsData = bakedLoaded && runtime && runtime->getSharedData() == bakedLoaded;
    if (path.empty()){
        if (ownsData)
            runtime->clear();
        bakedLoaded.reset();
        bakedLoad.reset();
        bakedLoadPath.clear();
        return;
    }
    // the runtime holds data: the editor's (never replaced), or this load's of the same reference
    if (runtime && runtime->hasData() && (!ownsData || bakedLoadPath == path))
        return;

    // a finished load into the runtime
    auto land = [this, &path](const BakedLightingLoad& load){
        BakedLightingRuntime* current = scene->findBakedLightingRuntime();
        const bool owned = bakedLoaded && current && current->getSharedData() == bakedLoaded;
        if (!load.ok){
            // R85: the scene draws as if it had no bake; said once for the reference
            Log::error("Baked lighting '%s': %s", path.c_str(), load.error.c_str());
            if (owned)
                current->clear();
            bakedLoaded.reset();
            return;
        }
        // (the editor may have handed its own over meanwhile: it is never replaced)
        if (current && current->hasData() && !owned)
            return;
        bakedLoaded = load.data;
        scene->getBakedLightingRuntime().setData(bakedLoaded);
    };

    if (bakedLoad && bakedLoad->path == path){
        if (!wait && !bakedLoadJob.isReady())
            return;
        bakedLoadJob.wait();
        const std::shared_ptr<BakedLightingLoad> load = std::move(bakedLoad);
        bakedLoad.reset();
        land(*load);
        return;
    }
    if (bakedLoadPath == path)
        return;
    bakedLoadPath = path;
    auto load = std::make_shared<BakedLightingLoad>();
    load->path = path;
    auto read = [load](){
        auto data = std::make_shared<BakedLightingData>();
        load->ok = bakedlighting::loadFile(load->path, *data, load->error);
        if (load->ok)
            load->data = std::move(data);
    };
    if (wait){
        read();
        land(*load);
        return;
    }
    // R62: decoded off the main thread; the texture is made in the frame it lands
    bakedLoad = load;
    bakedLoadJob = jobs::submit(read, {jobs::Lane::Background, jobs::GateClass::Default, "baked-lighting-load"});
}

void RenderSystem::updateBakedLighting(bool& restructured){
    // R31: the scene's .lightbake (nothing to do without a reference)
    if (!scene->getBakedLighting().path.empty() || bakedLoaded || bakedLoad)
        syncBakedLightingFile(false);
    BakedLightingRuntime* baked = scene->findBakedLightingRuntime();
    bakedLightRows = false;
    patternLightSeen = patternLightSeen || scenePatterns;
    const bool depthTiles = baked && baked->hasDepthTiles();
    // the variants follow patterns appearing and depth tiles coming or going
    if (patternLightSeen != loadedLightPatterns || depthTiles != loadedBakedDepthTiles){
        loadedLightPatterns = patternLightSeen;
        loadedBakedDepthTiles = depthTiles;
        needReloadMeshVariants();
    }
    if (!baked && !scenePatterns)
        return;

    // a new bake (or none now): its textures, and the variants of the receivers it names
    if (baked && baked->getDataRevision() != bakedLightingDataRevision && Engine::isViewLoaded()){
        bakedLightingDataRevision = baked->getDataRevision();
        bakedLightingTexture.destroyTexture();
        bakedDepthTexture.destroyTexture();
        const BakedLightingData* data = baked->getData();
        const int layers = data ? data->layerCount() : 0;
        const size_t layerBytes = data ? (size_t)data->pageSize * (size_t)data->pageSize * 4 : 0;
        if (layers > 0 && layerBytes > 0 && data->layers.size() == layerBytes * (size_t)layers){
            std::vector<void*> pointers((size_t)layers);
            std::vector<size_t> sizes((size_t)layers, layerBytes);
            for (int l = 0; l < layers; l++)
                pointers[(size_t)l] = (void*)(data->layers.data() + layerBytes * (size_t)l);
            // R31: RGBA8, bilinear, clamped, without mips
            if (!bakedLightingTexture.createTexture("baked lighting", data->pageSize, data->pageSize, ColorFormat::RGBA, TextureType::TEXTURE_ARRAY,
                                                    layers, pointers.data(), sizes.data(), TextureFilter::LINEAR, TextureFilter::LINEAR,
                                                    TextureWrap::CLAMP_TO_EDGE, TextureWrap::CLAMP_TO_EDGE)){
                Log::error("Baked lighting: the %d layers of %d x %d texels could not be made into a texture", layers, data->pageSize, data->pageSize);
                bakedLightingTexture.destroyTexture();
            }
        }else if (layers > 0){
            Log::error("Baked lighting: the data holds %zu bytes of layers where %d layers of %d x %d texels need %zu",
                       data->layers.size(), layers, data->pageSize, data->pageSize, layerBytes * (size_t)layers);
        }
        // R37, R53: the depth atlas, half floats read at texel centres (never filtered)
        if (depthTiles){
            const int side = data->depthAtlasSize;
            void* depth[1] = {(void*)data->depth.data()};
            size_t depthBytes[1] = {data->depth.size() * sizeof(uint16_t)};
            if (data->depth.size() != (size_t)side * (size_t)side ||
                    !bakedDepthTexture.createTexture("baked depth tiles", side, side, ColorFormat::R16F, TextureType::TEXTURE_2D, 1, depth, depthBytes,
                                                     TextureFilter::NEAREST, TextureFilter::NEAREST, TextureWrap::CLAMP_TO_EDGE, TextureWrap::CLAMP_TO_EDGE)){
                Log::error("Baked lighting: the depth atlas of %d x %d texels could not be made into a texture", side, side);
                bakedDepthTexture.destroyTexture();
            }
        }
        {
            std::lock_guard<std::mutex> lock(bakedLightingFallbacksMutex);
            bakedLightingFallbacks.clear();
        }
        needReloadMeshVariants();
        restructured = true;
    }
    const bool bakeData = baked && baked->hasData();
    if (!bakeData && !scenePatterns)
        return;

    // R35: the guards of what changed, then each light's vectors (a script's Realtime is read live)
    auto lights = scene->getComponentArray<LightComponent>();
    if (bakeData){
        if (restructured)
            baked->structureChanged();
        for (int index : changedLights)
            baked->lightChanged(sceneLightEntities[(size_t)index]);
        baked->update();
    }
    const double seconds = scene->getLightEffectsTime();
    for (size_t i = 0; i < sceneLights.size(); i++){
        SceneLight& light = sceneLights[i];
        if (!light.active)
            continue;
        const LightComponent& component = lights->getComponentFromIndex(i);
        light.baked = packBakedLight(bakeData ? baked : nullptr, sceneLightEntities[i], component);
        if (light.baked.x == 0.0f)
            continue;
        light.baked2 = packBakedLight2(bakeData ? baked : nullptr, sceneLightEntities[i], component, seconds);
        BakedLightingRuntime::LightSampling sampling;
        light.bakedSampling = bakeData && baked->getLightSampling(sceneLightEntities[i], sampling);
        bakedLightRows = true;
    }
    // what samples changed (a guard, the editor's staleness): every mesh picks its lights again (R32)
    if (bakeData && baked->getStateRevision() != bakedLightingStateRevision){
        bakedLightingStateRevision = baked->getStateRevision();
        restructured = true;
    }
}

void RenderSystem::releaseBakedLighting(){
    bakedLightingTexture.destroyTexture();
    bakedDepthTexture.destroyTexture();
    bakedLightingDataRevision = 0;
    bakedLightingStateRevision = 0;
    bakedLightRows = false;
    std::lock_guard<std::mutex> lock(bakedLightingFallbacksMutex);
    bakedLightingFallbacks.clear();
}

uint8_t RenderSystem::bakedLightingInput(Entity entity, unsigned int submesh) const{
    // (the runtime's receiverField takes its lock: meshes load on the scene loading thread too)
    const BakedLightingRuntime* baked = scene->findBakedLightingRuntime();
    return baked ? baked->receiverField(entity, submesh) : 0;
}

bool RenderSystem::nonContributorCasterInRange(const Vector3& position, float range) const{
    for (const AABB& bounds : nonContributorCasters){
        if (range <= 0.0f || bounds.squaredDistance(position) < range * range)
            return true;
    }
    return false;
}

void RenderSystem::writeBakedLightingTail(const LightDataTail& tail, Entity entity, unsigned int submesh, const MeshComponent& mesh,
                                          uint64_t properties, bool records, unsigned char* block, size_t size) const{
    if (tail.baked < 0)
        return;
    auto put = [&](int offset, const Vector4* values, size_t count){
        if (offset >= 0 && (size_t)offset + count * sizeof(Vector4) <= size)
            std::memcpy(block + offset, values, count * sizeof(Vector4));
    };
    const bool tiled = (properties & ShaderPool::getLightingProperty(ShaderPool::LightingFeature::TILED_LIGHTS)) != 0;
    const BakedLightingRuntime* baked = scene->findBakedLightingRuntime();
    BakedLightingRuntime::ReceiverPlacement placement;
    const bool sampling = baked && baked->hasData() && bakedLightingTexture.getWidth() > 0 && baked->getReceiver(entity, submesh, placement);

    // where the per-light vectors are: the block's own, the frame's records or the view's Tiled rows
    float rows = 1.0f;
    if (tiled){
        const TiledLightsView* tiles = ps().tiledLights.get();
        rows = (tiles && tiles->uploaded && tiles->bakedRows) ? 1.0f : 0.0f;
    }else if (records){
        rows = (lightDataBakedBase >= 0) ? (float)(lightDataBakedBase + 1) : 0.0f;
    }
    int view = 0;
    float viewValue = 0.0f;
    const BakedLightingData* data = baked ? baked->getData() : nullptr;
#ifdef JE_VIEW_DRAW_MODES
    // R69: the Scene view's baked Draw Modes, the Baked Shadow Mask's selected Mixed light alone
    // (its channel, and its x to tell it from a light sharing the channel elsewhere)
    if (!isDrawModeExempt(entity)){
        if (rv().drawMode == ViewDrawMode::BAKED_SHADOW_MASK){
            view = 1;
            BakedLightingRuntime::LightSampling selected;
            const Transform* lightTransform = scene->findComponent<Transform>(bakedViewLight);
            if (lightTransform && baked && baked->getLightSampling(bakedViewLight, selected) && selected.maskChannel >= 0){
                view |= (selected.maskChannel + 1) << 2;
                viewValue = lightTransform->worldPosition.x;
            }
        }else if (rv().drawMode == ViewDrawMode::LIGHTMAP_TEXEL_DENSITY){
            view = 2;
            viewValue = data ? data->settings.texelsPerMeter : 0.0f;
        }else if (rv().drawMode == ViewDrawMode::BAKED_BOUNCE){
            view = 3;
        }
    }
#endif
    const ShaderPool::BakedLighting field = ShaderPool::getBakedLighting(properties);
    const bool bounce = field == ShaderPool::BakedLighting::MASKS_AND_BOUNCE;
    Vector4 layers(0.0f, 0.0f, 0.0f, 0.0f);
    if (sampling){
        layers = Vector4((float)placement.firstMaskLayer, (float)placement.maskLayers, (float)std::max(placement.firstBounceLayer, 0),
                         bounce ? (float)placement.bounceLayers : 0.0f);
    }else if (field == ShaderPool::BakedLighting::DEPTH_TILES && data && bakedDepthTexture.getWidth() > 0){
        // R38: a tile's side, the tiles a row, and the taps: one on the Low tier, four above it
        layers = Vector4((float)data->depthTileSize, (float)data->depthTilesPerRow(),
                         LightingTiers::getTier() == LightingTier::LOW ? 1.0f : 4.0f, 0.0f);
    }
    const Vector4 members[3] = {
        sampling ? placement.scaleOffset : Vector4(0.0f, 0.0f, 0.0f, 0.0f),
        layers,
        Vector4(rows, (float)view, viewValue, data ? (float)data->pageSize : 0.0f)
    };
    put(tail.baked, members, 3);
    if (tail.bakedIndirect >= 0){
        // docs/specs/baked-probes-and-indirect.md R7, R8, R41, R63: the page's indirect layer + 1 (0: none,
        // or the receiver moved), the bake's indirect scale and the page's bounce colour layer + 1
        const bool indirect = sampling && placement.indirectLayer >= 0;
        const bool colour = sampling && placement.bounceColourLayer >= 0;
        const Vector4 bakedIndirect(indirect ? (float)(placement.indirectLayer + 1) : 0.0f, indirect ? placement.indirectScale : 0.0f,
                                    colour ? (float)(placement.bounceColourLayer + 1) : 0.0f, 0.0f);
        put(tail.bakedIndirect, &bakedIndirect, 1);
    }

    if (tail.bakedLights >= 0){
        // the block form: a vector a pixel light, in the order the block lists them
        const int capacity = (properties & shaderPropertyBit(29)) ? 4 : ((properties & shaderPropertyBit(30)) ? 16 : 8);
        int order[MAX_LIGHTS_PER_OBJECT];
        int pixelCount = 0;
        int vertexCount = 0;
        orderObjectLights(mesh, properties, order, pixelCount, vertexCount);
        Vector4 vectors[MAX_LIGHTS_PER_OBJECT];
        for (int n = 0; n < capacity; n++)
            vectors[n] = (n < pixelCount) ? sceneLights[(size_t)order[n]].baked : Vector4(0.0f, 0.0f, 0.0f, 0.0f);
        put(tail.bakedLights, vectors, (size_t)capacity);
        if (tail.bakedLights2 >= 0){
            for (int n = 0; n < capacity; n++)
                vectors[n] = (n < pixelCount) ? sceneLights[(size_t)order[n]].baked2 : Vector4(0.0f, 0.0f, 0.0f, 0.0f);
            put(tail.bakedLights2, vectors, (size_t)capacity);
        }
    }
}

void RenderSystem::applyBakedLighting(Submesh& submesh, ObjectRender& render){
    if (submesh.slotBakedLighting.first != -1){
        render.addTexture(submesh.slotBakedLighting, ShaderStageType::FRAGMENT,
                          bakedLightingTexture.isCreated() ? &bakedLightingTexture : &emptyArrayWhite);
    }
    // (until the atlas is made the block holds no tile side: no light reads it)
    if (submesh.slotBakedDepth.first != -1){
        render.addTexture(submesh.slotBakedDepth, ShaderStageType::FRAGMENT,
                          bakedDepthTexture.isCreated() ? &bakedDepthTexture : &emptyWhite);
    }
}

std::vector<RenderSystem::BakedLightingFallback> RenderSystem::getBakedLightingFallbacks() const{
    std::vector<BakedLightingFallback> fallbacks;
    std::lock_guard<std::mutex> lock(bakedLightingFallbacksMutex);
    for (const auto& [key, material] : bakedLightingFallbacks){
        BakedLightingFallback fallback;
        fallback.entity = key.first;
        fallback.submesh = key.second;
        fallback.material = material;
        fallbacks.push_back(fallback);
    }
    return fallbacks;
}
