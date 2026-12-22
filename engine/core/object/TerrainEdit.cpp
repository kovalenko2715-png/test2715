// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "TerrainEdit.h"
#include "physics/PhysicsSurfaces.h"

#include "Engine.h"
#include "Scene.h"
#include "component/TerrainComponent.h"
#include "component/Transform.h"
#include "math/Matrix4.h"
#include "texture/Texture.h"
#include "texture/TextureData.h"
#if JASPERENGINE_TERRAIN_WORLD
#include "jobs/JobSystem.h"
#include "subsystem/TerrainWorldRuntime.h"
#endif
#include "texture/TexturePrepare.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

using namespace jasperengine;

namespace {

    TextureData* loadedPixels(const Texture& texture) {
        if (texture.empty() || texture.isFramebuffer() || !texture.hasData()) return nullptr;
        TextureData& data = texture.getData();
        return data.getData() ? &data : nullptr;
    }

    // A hole map is R8 (T3 R52). Any other pixels draw no holes, as a map that fails to load does.
    void fillHoles(terraincore::SurfaceView& view, TerrainComponent& terrain) {
        if (terrain.holeMap.empty()) return;
        TextureData* pixels = loadedPixels(terrain.holeMap);
        if (!pixels || pixels->getChannels() != 1 || TextureData::getBytesPerChannel(pixels->getColorFormat()) != 1) return;
        view.holes.texels = static_cast<const uint8_t*>(pixels->getData());
        view.holes.width = pixels->getWidth();
        view.holes.height = pixels->getHeight();
    }

    // What the terrain's maps may be for a store that writes them: 8-bit or 16-bit unsigned
    bool writableFormat(ColorFormat format) {
        return format == ColorFormat::RED || format == ColorFormat::RED16 || format == ColorFormat::RGBA;
    }

    // and what it reads besides: a float map's CPU view (an .exr or .hdr source, TextureData's
    // RGBA32F), which foliage, queries and sampling read and edits cannot write
    bool readableFormat(ColorFormat format) {
        return writableFormat(format) || format == ColorFormat::RGBA32F || format == ColorFormat::R32F;
    }

    const char* const FLOAT_MAP_ERROR = "the map is a float image (.exr or .hdr), which terrain edits cannot write: "
                                        "import it as a 16-bit PNG or RAW (import_terrain_raw)";

    // A map made or removed is a structural change: the terrain builds again (T1 R23)
    void markMapRebuilt(TerrainComponent& terrain, terraincore::MapId map) {
        switch (map.kind) {
            case terraincore::MapKind::Height:
                terrain.heightMapLoaded = false;
                terrain.needUpdateTerrain = true;
                terrain.needUpdateTexture = true;
                break;
            case terraincore::MapKind::Blend:
            case terraincore::MapKind::Hole:
                terrain.needUpdateTexture = true;
                // T3 R26: a hole takes its foliage with it, and a filled one gives it back
                if (map.kind == terraincore::MapKind::Hole) {
                    terrain.needUpdateFoliage = true;
                    terrain.holeMapRevision++;
                }
                break;
            case terraincore::MapKind::Density:
                break;
        }
        if (Texture* texture = terrainMapTexture(terrain, map)) {
            texture->invalidateRender();
        }
    }

    // ---------------------------------------------------------------- the events

    using EventSignal = Signal<const Scene*, Entity, terraincore::MapId, terraincore::TexelRect>;

    struct PendingEvent {
        const Scene* scene;
        Entity terrain;
        terraincore::MapId map;
        terraincore::TexelRect rect;
    };

    struct EventState {
        EventSignal signal;
        std::vector<PendingEvent> pending;
    };

    // Made by the first subscriber, so an unedited game holds nothing
    EventState* eventState = nullptr;
    bool eventsPending = false;

    EventState& ensureEventState() {
        // Lives to the process's end: subscriptions and scenes go away in any order at exit
        if (!eventState) eventState = new EventState();
        return *eventState;
    }

}

namespace {

    // T4 R28, D12: a World's maps are its tiles, through its TiledMapStore; every store route (brush,
    // edit_terrain, Lua, bakes, generation) reaches them by the entity, unchanged
    terraincore::TerrainMapStore* worldStoreOf(const TerrainComponent& terrain) {
#if JASPERENGINE_TERRAIN_WORLD
        return terrain.world && terrain.world->started() ? &terrain.world->store() : nullptr;
#else
        (void)terrain;
        return nullptr;
#endif
    }

}

terraincore::SurfaceView jasperengine::terrainSurfaceView(TerrainComponent& terrain) {
    terraincore::SurfaceView view;
    view.size = terrain.terrainSize;
    view.maxHeight = terrain.maxHeight;
    if (TextureData* pixels = loadedPixels(terrain.heightMap)) {
        view.pixels = static_cast<const uint8_t*>(pixels->getData());
        view.width = pixels->getWidth();
        view.height = pixels->getHeight();
        view.channels = pixels->getChannels();
        view.bytesPerChannel = TextureData::getBytesPerChannel(pixels->getColorFormat());
    }
    fillHoles(view, terrain);
    return view;
}

ResourceLoadState jasperengine::prepareTerrainHoleMap(TerrainComponent& terrain) {
    Texture& map = terrain.holeMap;
    if (map.empty()) return ResourceLoadState::Finished;
    map.setReleaseDataAfterLoad(false);
    if (map.getMinFilter() != TextureFilter::NEAREST) map.setMinFilter(TextureFilter::NEAREST);
    if (map.getMagFilter() != TextureFilter::NEAREST) map.setMagFilter(TextureFilter::NEAREST);
    if (map.getWrapU() != TextureWrap::CLAMP_TO_EDGE) map.setWrapU(TextureWrap::CLAMP_TO_EDGE);
    if (map.getWrapV() != TextureWrap::CLAMP_TO_EDGE) map.setWrapV(TextureWrap::CLAMP_TO_EDGE);
    return map.load().state;
}

terraincore::SurfaceSample jasperengine::querySurface(TerrainComponent& terrain, float localX, float localZ) {
#if JASPERENGINE_TERRAIN_WORLD
    // T4 R24: the tile's own samples; a job or the editor may wait for a cold tile, the game's main
    // thread answers from the overview (exact false)
    if (terrain.world && terrain.world->started()) {
        return terrain.world->query(localX, localZ, !jobs::isMainThread() || !terrain.world->playing());
    }
#endif
    return sampleSurface(terrainSurfaceView(terrain), localX, localZ);
}

bool jasperengine::raycastTerrain(TerrainComponent& terrain, const Transform& transform, const Ray& ray, bool skipHoles, Vector3& worldPoint) {
#if JASPERENGINE_TERRAIN_WORLD
    // T4 R24: a grid walk over the tiles (MeshRaycast.TERRAIN, picking, the brush cursor); a World
    // only translates (R4)
    if (terrain.world && terrain.world->started()) {
        const Vector3 localOrigin = ray.getOrigin() - transform.worldPosition;
        Vector3 localPoint;
        float t = 0.0f;
        if (!terrain.world->raycast(localOrigin, ray.getDirection(), 1.0f, skipHoles, !terrain.world->playing(), localPoint, t)) return false;
        worldPoint = localPoint + transform.worldPosition;
        return true;
    }
#endif
    // A ray may be the first to want the pixels, so it asks for them; it is on the main thread
    if (!terrain.heightMap.empty() && !terrain.heightMap.isFramebuffer()) {
        terrain.heightMap.setReleaseDataAfterLoad(false);
        terrain.heightMap.load();
    }
    prepareTerrainHoleMap(terrain);
    const terraincore::SurfaceView view = terrainSurfaceView(terrain);

    const Matrix4 inverseModel = transform.modelMatrix.inverse();
    const Vector3 localOrigin = inverseModel * ray.getOrigin();
    const Vector3 localEnd = inverseModel * (ray.getOrigin() + ray.getDirection());

    Vector3 localPoint;
    float t = 0.0f;
    if (!terraincore::raycastSurface(view, localOrigin, localEnd - localOrigin, 1.0f, skipHoles, localPoint, t)) {
        return false;
    }
    worldPoint = transform.modelMatrix * localPoint;
    return true;
}

terraincore::SurfaceSample TerrainComponentQuery::sample(float localX, float localZ) const {
    return querySurface(*component, localX, localZ);
}

float TerrainComponentQuery::heightAt(float localX, float localZ) const {
#if JASPERENGINE_TERRAIN_WORLD
    if (component->world && component->world->started()) return querySurface(*component, localX, localZ).height;
#endif
    return sampleHeight(terrainSurfaceView(*component), localX, localZ);
}

bool TerrainComponentQuery::raycast(const Vector3& origin, const Vector3& direction, float maxT, bool skipHoles, Vector3& point, float& t) const {
#if JASPERENGINE_TERRAIN_WORLD
    if (component->world && component->world->started()) {
        return component->world->raycast(origin, direction, maxT, skipHoles, !jobs::isMainThread() || !component->world->playing(), point, t);
    }
#endif
    return raycastSurface(terrainSurfaceView(*component), origin, direction, maxT, skipHoles, point, t);
}

void jasperengine::snapshotTerrainSurface(TerrainComponent& terrain, TerrainSurfaceSnapshot& out) {
    const terraincore::SurfaceView live = terrainSurfaceView(terrain);
    out.view = live;
    out.pixels.clear();
    out.holes.clear();
    if (live.pixels) {
        const size_t bytes = static_cast<size_t>(live.width) * live.height * live.channels * live.bytesPerChannel;
        out.pixels.assign(live.pixels, live.pixels + bytes);
        out.view.pixels = out.pixels.data();
    }
    if (live.holes.texels) {
        out.holes.assign(live.holes.texels, live.holes.texels + static_cast<size_t>(live.holes.width) * live.holes.height);
        out.view.holes.texels = out.holes.data();
    }
}

void jasperengine::applyNewTerrainDefaults(TerrainComponent& terrain) {
    // T3 R53: a new terrain keeps the strongest layers of a pixel; the struct default stays off, so an
    // old terrain draws what it drew
    terrain.limitLayersPerPixel = true;
    // T5 F12: an old scene's 0 means no Terrain-wide limit
    terrain.detailDistance = 80.0f;
}

void jasperengine::applyLayerOrder(TerrainComponent& terrain, std::span<const int> order) {
    if (order.empty() || order.size() != terrain.surfaceLayers.size()) return;
    std::vector<TerrainSurfaceLayer> moved(terrain.surfaceLayers.size());
    for (size_t layer = 0; layer < order.size(); layer++) {
        moved[order[layer]] = terrain.surfaceLayers[layer];
    }
    terrain.surfaceLayers = std::move(moved);
    terrain.needUpdateTexture = true;
}

Subscription TerrainEditEvents::subscribe(Handler handler) {
    return ensureEventState().signal.subscribe([handler = std::move(handler)](const Scene*, Entity terrain, terraincore::MapId map, terraincore::TexelRect rect) {
        handler(terrain, map, rect);
    });
}

Subscription TerrainEditEvents::subscribe(const Scene* scene, Handler handler) {
    return ensureEventState().signal.subscribe([scene, handler = std::move(handler)](const Scene* from, Entity terrain, terraincore::MapId map, terraincore::TexelRect rect) {
        if (from == scene) handler(terrain, map, rect);
    });
}

void TerrainEditEvents::publish(const Scene* scene, Entity terrain, terraincore::MapId map, terraincore::TexelRect rect) {
    if (!eventState || rect.empty() || eventState->signal.empty()) return;
    for (PendingEvent& pending : eventState->pending) {
        if (pending.scene == scene && pending.terrain == terrain && pending.map == map) {
            pending.rect = unite(pending.rect, rect);
            return;
        }
    }
    eventState->pending.push_back(PendingEvent{scene, terrain, map, rect});
    eventsPending = true;
}

bool TerrainEditEvents::hasPending() {
    return eventsPending;
}

void TerrainEditEvents::flush(const Scene* scene) {
    if (!eventState || !eventsPending) return;
    // A handler may edit: what it writes waits for the next flush
    std::vector<PendingEvent> delivering;
    std::vector<PendingEvent>& pending = eventState->pending;
    for (size_t i = 0; i < pending.size();) {
        if (pending[i].scene == scene) {
            delivering.push_back(pending[i]);
            pending.erase(pending.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            i++;
        }
    }
    eventsPending = !pending.empty();
    for (const PendingEvent& event : delivering) {
        eventState->signal.invoke(event.scene, event.terrain, event.map, event.rect);
    }
}

void TerrainEditEvents::forgetScene(const Scene* scene) {
    if (!eventState || !eventsPending) return;
    std::vector<PendingEvent>& pending = eventState->pending;
    pending.erase(std::remove_if(pending.begin(), pending.end(), [&](const PendingEvent& event) { return event.scene == scene; }), pending.end());
    eventsPending = !pending.empty();
}

Texture* jasperengine::terrainMapTexture(TerrainComponent& terrain, terraincore::MapId map) {
    switch (map.kind) {
        case terraincore::MapKind::Height:
            return &terrain.heightMap;
        case terraincore::MapKind::Hole:
            return &terrain.holeMap;
        case terraincore::MapKind::Blend:
            return map.index >= 0 && map.index < static_cast<int>(terrain.blendMaps.size()) ? &terrain.blendMaps[map.index] : nullptr;
        case terraincore::MapKind::Density:
            return map.index >= 0 && map.index < static_cast<int>(terrain.foliageLayers.size()) ? &terrain.foliageLayers[map.index].densityMap : nullptr;
    }
    return nullptr;
}

namespace {

    // The terrain-local rectangle a map's texels reach: a height texel is read bilinearly up to a
    // texel away, a hole texel only where it lies (T3 R19). A map gone (the last fill) reaches it all.
    void markCollision(TerrainComponent& terrain, terraincore::MapId map, terraincore::TexelRect rect) {
        const float half = terrain.terrainSize * 0.5f;
        float minX = -half, minZ = -half, maxX = half, maxZ = half;
        Texture* texture = terrainMapTexture(terrain, map);
        if (texture && !texture->empty() && texture->hasData() && texture->getData().getWidth() > 0 && texture->getData().getHeight() > 0) {
            const float width = static_cast<float>(texture->getData().getWidth());
            const float height = static_cast<float>(texture->getData().getHeight());
            const int reach = map.kind == terraincore::MapKind::Height ? 1 : 0;
            minX = static_cast<float>(rect.x - reach) / width * terrain.terrainSize - half;
            maxX = static_cast<float>(rect.right() + reach) / width * terrain.terrainSize - half;
            minZ = static_cast<float>(rect.y - reach) / height * terrain.terrainSize - half;
            maxZ = static_cast<float>(rect.bottom() + reach) / height * terrain.terrainSize - half;
        }
        if (!terrain.editState) terrain.editState = std::make_shared<TerrainEditState>();
        TerrainEditState& state = *terrain.editState;
        if (!state.collisionDirty) {
            state.collisionDirty = true;
            state.collisionMinX = minX;
            state.collisionMinZ = minZ;
            state.collisionMaxX = maxX;
            state.collisionMaxZ = maxZ;
            return;
        }
        state.collisionMinX = std::min(state.collisionMinX, minX);
        state.collisionMinZ = std::min(state.collisionMinZ, minZ);
        state.collisionMaxX = std::max(state.collisionMaxX, maxX);
        state.collisionMaxZ = std::max(state.collisionMaxZ, maxZ);
    }

}

namespace {

    // R21: blend texels whose squares may have another dominant layer now (one texel of reach:
    // the weights are read bilinearly)
    void markLayerMaterials(TerrainComponent& terrain, terraincore::MapId map, terraincore::TexelRect rect) {
        if (!PhysicsSurfaces::hasLayerMaterials(terrain)) return;
        const float half = terrain.terrainSize * 0.5f;
        float minX = -half, minZ = -half, maxX = half, maxZ = half;
        Texture* texture = terrainMapTexture(terrain, map);
        if (texture && !texture->empty() && texture->hasData() && texture->getData().getWidth() > 0 && texture->getData().getHeight() > 0) {
            const float width = static_cast<float>(texture->getData().getWidth());
            const float height = static_cast<float>(texture->getData().getHeight());
            minX = static_cast<float>(rect.x - 1) / width * terrain.terrainSize - half;
            maxX = static_cast<float>(rect.right() + 1) / width * terrain.terrainSize - half;
            minZ = static_cast<float>(rect.y - 1) / height * terrain.terrainSize - half;
            maxZ = static_cast<float>(rect.bottom() + 1) / height * terrain.terrainSize - half;
        }
        if (!terrain.editState) terrain.editState = std::make_shared<TerrainEditState>();
        TerrainEditState& state = *terrain.editState;
        if (!state.materialsDirty) {
            state.materialsDirty = true;
            state.materialMinX = minX;
            state.materialMinZ = minZ;
            state.materialMaxX = maxX;
            state.materialMaxZ = maxZ;
            return;
        }
        state.materialMinX = std::min(state.materialMinX, minX);
        state.materialMinZ = std::min(state.materialMinZ, minZ);
        state.materialMaxX = std::max(state.materialMaxX, maxX);
        state.materialMaxZ = std::max(state.materialMaxZ, maxZ);
    }

}

void jasperengine::markTerrainLayerMaterials(TerrainComponent& terrain) {
    // the squares' layers come from the blend weights: keep them on the CPU from now on (at
    // runtime only: the stored releaseDataAfterLoad is the user's and old scenes re-save unchanged)
    for (Texture& blendMap : terrain.blendMaps) {
        blendMap.setKeepCpuData(true);
    }
    if (!terrain.editState) terrain.editState = std::make_shared<TerrainEditState>();
    TerrainEditState& state = *terrain.editState;
    const float half = terrain.terrainSize * 0.5f;
    state.materialsDirty = true;
    state.materialMinX = state.materialMinZ = -half;
    state.materialMaxX = state.materialMaxZ = half;
}

void jasperengine::noteTerrainMapEdited(const Scene* scene, Entity entity, TerrainComponent& terrain, terraincore::MapId map, terraincore::TexelRect rect) {
    switch (map.kind) {
        case terraincore::MapKind::Height: {
            if (!terrain.editState) terrain.editState = std::make_shared<TerrainEditState>();
            terrain.editState->refit = unite(terrain.editState->refit, rect);
            terrain.editState->surfaceMoved = true;
            terrain.needUpdateTexture = true;
            markCollision(terrain, map, rect);
            break;
        }
        case terraincore::MapKind::Hole:
            terrain.needUpdateTexture = true;
            // T3 R26: a hole takes its foliage with it, and a filled one gives it back
            terrain.needUpdateFoliage = true;
            terrain.holeMapRevision++;
            markCollision(terrain, map, rect);
            break;
        case terraincore::MapKind::Blend:
            terrain.needUpdateTexture = true;
            markLayerMaterials(terrain, map, rect);
            break;
        case terraincore::MapKind::Density:
            terrain.needUpdateFoliage = true;
            break;
    }
    // DC9: the image follows from MeshSystem's flush, paced; the CPU pixels and the query are
    // current already
    if (!terrain.editState) terrain.editState = std::make_shared<TerrainEditState>();
    bool queued = false;
    for (TerrainEditState::Upload& upload : terrain.editState->uploads) {
        if (upload.map == map) {
            upload.waiting = true;
            queued = true;
        }
    }
    for (TerrainEditState::Upload& upload : terrain.editState->uploads) {
        if (upload.map == map) upload.dirty = unite(upload.dirty, rect);
    }
    if (!queued) {
        TerrainEditState::Upload upload;
        upload.map = map;
        upload.waiting = true;
        upload.dirty = rect;
        terrain.editState->uploads.push_back(std::move(upload));
    }
    TerrainEditEvents::publish(scene, entity, map, rect);
}

void jasperengine::convertTerrainHeightRect(const uint16_t* source, int width, terraincore::TexelRect rect, TerrainUploadFormat format, uint8_t* shadow) {
    for (int y = rect.y; y < rect.y + rect.h; y++) {
        for (int x = rect.x; x < rect.x + rect.w; x++) {
            const size_t i = static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x);
            const float value = static_cast<float>(source[i]) / 65535.0f;
            if (format == TerrainUploadFormat::Float32) {
                std::memcpy(shadow + i * 4, &value, 4);
            } else {
                const uint16_t half = floatToHalf(value);
                std::memcpy(shadow + i * 2, &half, 2);
            }
        }
    }
}

uint64_t jasperengine::terrainUploadInterval(size_t mapBytes, size_t budget) {
    if (budget == 0 || mapBytes <= budget) return 1;
    return static_cast<uint64_t>((mapBytes + budget - 1) / budget);
}

TerrainWorldPlacement jasperengine::terrainWorldPlacement(Scene* scene, Entity entity) {
    TerrainWorldPlacement placement;
    const Transform* transform = scene ? scene->findComponent<Transform>(entity) : nullptr;
    if (!transform) return placement;
    placement.valid = true;
    placement.model = transform->modelMatrix;
    placement.position = transform->worldPosition;
    placement.scale = transform->worldScale;
    placement.rotated = transform->worldRotation != Quaternion::IDENTITY;
    return placement;
}

std::string jasperengine::terrainRuntimeEditRefusal(TerrainComponent& terrain) {
    Texture& height = terrain.heightMap;
    if (height.empty() || height.isFramebuffer()) return std::string();
    if (!height.hasData()) {
        height.setReleaseDataAfterLoad(false);
        height.load();
    }
    if (!height.hasData()) return std::string();
    // the 2 MB frame budget is the mobile and web one (Engine::defaultTerrainUploadBytes); an
    // upload is the whole image, 32-bit floats where 16-bit heights do not filter (GLES3)
    const GraphicBackend backend = Engine::getGraphicBackend();
    return terrainRuntimeEditRefusalFor(height.getData().getWidth(), height.getData().getHeight(), Engine::defaultTerrainUploadBytes() < 8 * 1024 * 1024,
                                        backend == GraphicBackend::VULKAN, backend == GraphicBackend::GLES3 ? 4 : 2,
                                        Engine::getGpuResourceLimits().streamStagingBytes);
}

std::string jasperengine::terrainRuntimeEditRefusalFor(int width, int rows, bool smallDevice, bool vulkan, size_t texelBytes, int stagingBytes) {
    if (smallDevice && std::max(width, rows) > MAX_RUNTIME_EDIT_SIDE_SMALL) {
        return "the height map is " + std::to_string(width) + " x " + std::to_string(rows) + ", over " +
               std::to_string(MAX_RUNTIME_EDIT_SIDE_SMALL) + " a side, which mobile and web devices do not edit at runtime";
    }
    const size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(rows) * texelBytes;
    if (vulkan && stagingBytes > 0 && bytes > static_cast<size_t>(stagingBytes)) {
        return "one upload of the height map takes " + std::to_string(bytes) + " bytes, past the " + std::to_string(stagingBytes) +
               "-byte stream staging buffer of this device";
    }
    return std::string();
}

bool jasperengine::detachTerrainMapsForRuntime(TerrainComponent& terrain, Entity entity) {
    if (!terrain.editState) terrain.editState = std::make_shared<TerrainEditState>();
    if (terrain.editState->runtimeDetached) return true;

    static std::atomic<uint32_t> nextId{0};
    const std::string prefix = "__terrain_runtime_" + std::to_string(nextId.fetch_add(1)) + "_" + std::to_string(entity) + "_";
    std::vector<terraincore::MapId> maps = {terraincore::MapId{terraincore::MapKind::Height, 0}, terraincore::MapId{terraincore::MapKind::Hole, 0}};
    for (size_t i = 0; i < terrain.blendMaps.size(); i++) maps.push_back(terraincore::MapId{terraincore::MapKind::Blend, static_cast<int>(i)});
    for (size_t i = 0; i < terrain.foliageLayers.size(); i++) maps.push_back(terraincore::MapId{terraincore::MapKind::Density, static_cast<int>(i)});

    for (const terraincore::MapId& map : maps) {
        Texture* texture = terrainMapTexture(terrain, map);
        if (!texture || texture->empty() || texture->isFramebuffer()) continue;
        if (!texture->hasData()) {
            texture->setReleaseDataAfterLoad(false);
            texture->load();
        }
        if (!texture->hasData() || !texture->getData().getData()) continue;
        TextureData& source = texture->getData();
        const size_t size = source.getSize();
        unsigned char* raw = static_cast<unsigned char*>(std::malloc(size));
        if (!raw) return false;
        std::memcpy(raw, source.getData(), size);
        TextureData copy(source.getWidth(), source.getHeight(), static_cast<unsigned int>(size), source.getColorFormat(), source.getChannels(), raw);
        copy.setDataOwned(false);
        const char* kind = map.kind == terraincore::MapKind::Height ? "height" : map.kind == terraincore::MapKind::Hole ? "hole" : map.kind == terraincore::MapKind::Blend ? "blend" : "density";
        texture->setData(prefix + kind + std::to_string(map.index), copy);
        texture->setReleaseDataAfterLoad(false);
        if (texture->hasData() && texture->getData().getData() == raw) {
            texture->getData().setDataOwned(true);
        } else {
            std::free(raw);
            return false;
        }
    }
    terrain.needUpdateTexture = true;
    terrain.editState->runtimeDetached = true;
    return true;
}

void jasperengine::beginTerrainStroke(TerrainComponent& terrain) {
    if (!terrain.editState) terrain.editState = std::make_shared<TerrainEditState>();
    terrain.editState->strokes++;
}

void jasperengine::endTerrainStroke(TerrainComponent& terrain) {
    if (terrain.editState && terrain.editState->strokes > 0) terrain.editState->strokes--;
}

TerrainComponentStore::TerrainComponentStore(Scene* scene, Entity entity, TerrainComponent& terrain)
    : scene(scene), entity(entity), terrainPtr(&terrain), bytes(terrain.terrainSize, terrain.maxHeight) {}

bool TerrainComponentStore::sync(terraincore::MapId map) const {
    Texture* texture = terrainMapTexture(*terrainPtr, map);
    if (!texture || texture->empty() || texture->isFramebuffer()) return false;
    if (!texture->hasData()) {
        texture->setReleaseDataAfterLoad(false);
        texture->load();
    }
    if (!texture->hasData()) return false;
    TextureData& data = texture->getData();
    if (!data.getData() || !readableFormat(data.getColorFormat())) return false;
    const int bits = TextureData::getBytesPerChannel(data.getColorFormat()) * 8;
    bytes.borrowMap(map, data.getWidth(), data.getHeight(), data.getChannels(), bits, static_cast<uint8_t*>(data.getData()));
    return true;
}

void TerrainComponentStore::afterWrite() {
    std::vector<std::pair<terraincore::MapId, terraincore::TexelRect>> changed;
    bytes.takeDirty(changed);
    for (const auto& [id, rect] : changed) {
        bool merged = false;
        for (auto& [keptId, keptRect] : dirty) {
            if (keptId == id) {
                keptRect = unite(keptRect, rect);
                merged = true;
            }
        }
        if (!merged) dirty.emplace_back(id, rect);
        noteTerrainMapEdited(scene, entity, *terrainPtr, id, rect);
    }
}

terraincore::TerrainFrame TerrainComponentStore::frame() const {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) return world->frame();
    return terraincore::TerrainFrame{terrainPtr->maxHeight};
}

terraincore::MapFormat TerrainComponentStore::format(terraincore::MapId map) const {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) return world->format(map);
    return sync(map) ? bytes.format(map) : terraincore::MapFormat{};
}

bool TerrainComponentStore::read(terraincore::MapId map, terraincore::TexelRect rect, std::span<float> out) const {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) return world->read(map, rect, out);
    return sync(map) && bytes.read(map, rect, out);
}

terraincore::WriteResult TerrainComponentStore::write(terraincore::MapId map, terraincore::TexelRect rect, std::span<const float> in) {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) return world->write(map, rect, in);
    if (!sync(map)) return terraincore::WriteResult{false, "the terrain has no such map loaded", 0};
    if (bytes.format(map).bitsPerChannel >= 32) return terraincore::WriteResult{false, FLOAT_MAP_ERROR, 0};
    const terraincore::WriteResult result = bytes.write(map, rect, in);
    afterWrite();
    return result;
}

bool TerrainComponentStore::readBytes(terraincore::MapId map, terraincore::TexelRect rect, std::span<uint8_t> out) const {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) return world->readBytes(map, rect, out);
    return sync(map) && bytes.readBytes(map, rect, out);
}

terraincore::WriteResult TerrainComponentStore::writeBytes(terraincore::MapId map, terraincore::TexelRect rect, std::span<const uint8_t> in) {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) return world->writeBytes(map, rect, in);
    if (!sync(map)) return terraincore::WriteResult{false, "the terrain has no such map loaded", 0};
    if (bytes.format(map).bitsPerChannel >= 32) return terraincore::WriteResult{false, FLOAT_MAP_ERROR, 0};
    const terraincore::WriteResult result = bytes.writeBytes(map, rect, in);
    afterWrite();
    return result;
}

bool TerrainComponentStore::canWrite(terraincore::MapId map, terraincore::TexelRect rect, std::string* why) const {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) return world->canWrite(map, rect, why);
    if (!sync(map)) {
        if (why) *why = "the terrain has no such map loaded";
        return false;
    }
    if (bytes.format(map).bitsPerChannel >= 32) {
        if (why) *why = FLOAT_MAP_ERROR;
        return false;
    }
    return bytes.canWrite(map, rect, why);
}

bool TerrainComponentStore::canCreateMap(terraincore::MapId map, std::string* why) const {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) return world->canCreateMap(map, why);
    if (map.kind == terraincore::MapKind::Density && (map.index < 0 || map.index >= static_cast<int>(terrainPtr->foliageLayers.size()))) {
        if (why) *why = "foliage layer " + std::to_string(map.index) + " does not exist: the terrain has " +
                        std::to_string(terrainPtr->foliageLayers.size()) + " foliage layer(s).";
        return false;
    }
    if (map.kind == terraincore::MapKind::Blend && (map.index < 0 || map.index >= MAX_TERRAIN_BLENDMAPS)) {
        if (why) *why = "a terrain holds at most " + std::to_string(MAX_TERRAIN_BLENDMAPS) + " blend maps.";
        return false;
    }
    return true;
}

terraincore::WriteResult TerrainComponentStore::createMap(terraincore::MapId map, terraincore::MapFormat newFormat, float fill) {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) return world->createMap(map, newFormat, fill);
    std::string why;
    if (!canCreateMap(map, &why)) return terraincore::WriteResult{false, why, 0};
    if (format(map).exists) return terraincore::WriteResult{false, "map already exists", 0};
    if (newFormat.bounds.empty() || newFormat.channels <= 0) return terraincore::WriteResult{false, "empty map", 0};

    if (map.kind == terraincore::MapKind::Blend && map.index >= static_cast<int>(terrainPtr->blendMaps.size())) {
        terrainPtr->blendMaps.resize(map.index + 1);
    }
    Texture* texture = terrainMapTexture(*terrainPtr, map);
    if (!texture) return terraincore::WriteResult{false, "no such map", 0};

    // The pixels this store fills; an editor store seeds a file instead (EditorTerrainStore)
    const int bytesPerChannel = newFormat.bitsPerChannel >= 16 ? 2 : 1;
    const size_t size = static_cast<size_t>(newFormat.bounds.area()) * newFormat.channels * bytesPerChannel;
    unsigned char* raw = static_cast<unsigned char*>(std::malloc(size));
    if (!raw) return terraincore::WriteResult{false, "out of memory", 0};
    const uint32_t quantized = terraincore::quantizeChannel(fill, newFormat.bitsPerChannel);
    const uint32_t opaque = newFormat.bitsPerChannel >= 16 ? 65535u : 255u;
    const size_t texels = static_cast<size_t>(newFormat.bounds.area());
    for (size_t i = 0; i < texels; i++) {
        uint8_t* stored = raw + i * newFormat.channels * bytesPerChannel;
        for (int c = 0; c < newFormat.channels; c++) {
            terraincore::encodeChannel(stored + c * bytesPerChannel, c == 3 ? opaque : quantized, newFormat.bitsPerChannel);
        }
    }

    static std::atomic<uint32_t> nextId{0};
    const std::string id = "__terrain_map_" + std::to_string(nextId.fetch_add(1)) + "_" + std::to_string(entity);
    const ColorFormat colorFormat = newFormat.channels == 1 ? (bytesPerChannel == 2 ? ColorFormat::RED16 : ColorFormat::RED) : ColorFormat::RGBA;
    TextureData seed(newFormat.bounds.w, newFormat.bounds.h, static_cast<unsigned int>(size), colorFormat, newFormat.channels, raw);
    seed.setDataOwned(false);
    texture->setData(id, seed);
    texture->setReleaseDataAfterLoad(false);
    if (texture->hasData() && texture->getData().getData() == raw) {
        texture->getData().setDataOwned(true);
    } else {
        std::free(raw);
        return terraincore::WriteResult{false, "the new map could not be stored", 0};
    }

    markMapRebuilt(*terrainPtr, map);
    TerrainEditEvents::publish(scene, entity, map, format(map).bounds);
    return terraincore::WriteResult{true, "", 0};
}

bool TerrainComponentStore::canRemoveMap(terraincore::MapId map) const {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) return world->canRemoveMap(map);
    // T3 R29: while a volume holds it, a last fill keeps the map, all solid
    return map.kind == terraincore::MapKind::Hole && !terrainPtr->holeMap.empty() && terrainPtr->holeMapHolds == 0;
}

terraincore::WriteResult TerrainComponentStore::removeMap(terraincore::MapId map) {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) return world->removeMap(map);
    if (!canRemoveMap(map)) return terraincore::WriteResult{false, "this map stays with the terrain", 0};
    const terraincore::MapFormat before = format(map);
    terrainPtr->holeMap = Texture();
    // the colliders take the whole terrain back, as the map is gone
    noteTerrainMapEdited(scene, entity, *terrainPtr, map, before.bounds);
    return terraincore::WriteResult{true, "", 0};
}

void TerrainComponentStore::takeDirty(std::vector<std::pair<terraincore::MapId, terraincore::TexelRect>>& out) {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) {
        world->takeDirty(out);
        return;
    }
    out.insert(out.end(), dirty.begin(), dirty.end());
    dirty.clear();
}

Vector2 TerrainComponentStore::worldOfTexel(terraincore::MapId map, int x, int y) const {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) return world->worldOfTexel(map, x, y);
    sync(map);
    bytes.setFrame(terrainPtr->terrainSize, terrainPtr->maxHeight);
    return bytes.worldOfTexel(map, x, y);
}

Vector2 TerrainComponentStore::texelOfWorld(terraincore::MapId map, float localX, float localZ) const {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) return world->texelOfWorld(map, localX, localZ);
    sync(map);
    bytes.setFrame(terrainPtr->terrainSize, terrainPtr->maxHeight);
    return bytes.texelOfWorld(map, localX, localZ);
}

terraincore::TexelRect TerrainComponentStore::preferredBlock(terraincore::MapId map) const {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) return world->preferredBlock(map);
    return sync(map) ? bytes.preferredBlock(map) : terraincore::TexelRect{};
}

std::unique_ptr<terraincore::TerrainLargeEdit> TerrainComponentStore::beginLarge(terraincore::MapId map, terraincore::TexelRect rect) {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) return world->beginLarge(map, rect);
    return nullptr;
}

std::unique_ptr<terraincore::TerrainStoreUndoHook> TerrainComponentStore::takeUndoHook() {
    if (TerrainMapStore* world = worldStoreOf(*terrainPtr)) return world->takeUndoHook();
    return nullptr;
}
