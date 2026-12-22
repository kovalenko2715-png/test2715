// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "subsystem/TilemapSystem.h"

#include "Engine.h"
#include "Log.h"
#include "Scene.h"
#include "component/MeshComponent.h"
#include "component/Rigidbody2DComponent.h"
#include "component/Transform.h"
#include "jobs/JobSystem.h"
#include "profiler/Profile.h"
#include "subsystem/MeshSystem.h"
#include "subsystem/RenderSystem.h"
#include "subsystem/TilemapColliders.h"
#include "tilemap/TileRuleSolver.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

using namespace jasperengine;

namespace{

    // R33: a layer's dirty chunks build on jobs above this many (their builds are independent)
    constexpr size_t kMaxSerialChunkBuilds = 4;
    // R33: a chunk nobody saw for this long gives its GPU buffers back
    constexpr float kChunkResidencySeconds = 2.0f;
    // S106 R85: Edit mode's full solve spends at most this much of a frame (the chunks nearest
    // the camera first); a game solves a scene's Rule layers whole at its first update
    constexpr double kEditSolveBudgetMs = 4.0;
    // solve pieces handed to jobs at once (one piece is at most one chunk)
    constexpr size_t kRuleSolveBatch = 16;

    // the chunk-sized pieces of a rectangle (each inside one chunk of `size` cells)
    void tileRulePieces(const CellRect& rect, int size, std::vector<CellRect>& out){
        if (rect.isEmpty())
            return;
        const ChunkCoord low = TileCells::chunkOf(CellCoord{rect.minX, rect.minY}, size);
        const ChunkCoord high = TileCells::chunkOf(CellCoord{rect.maxX, rect.maxY}, size);
        for (int64_t cy = low.y; cy <= high.y; cy++){
            for (int64_t cx = low.x; cx <= high.x; cx++){
                CellRect piece;
                piece.minX = (int32_t)std::max<int64_t>(rect.minX, cx * size);
                piece.minY = (int32_t)std::max<int64_t>(rect.minY, cy * size);
                piece.maxX = (int32_t)std::min<int64_t>(rect.maxX, cx * size + size - 1);
                piece.maxY = (int32_t)std::min<int64_t>(rect.maxY, cy * size + size - 1);
                out.push_back(piece);
            }
        }
    }

    bool tileRectsTouch(const CellRect& a, const CellRect& b){
        return (int64_t)a.minX <= (int64_t)b.maxX + 1 && (int64_t)b.minX <= (int64_t)a.maxX + 1 &&
               (int64_t)a.minY <= (int64_t)b.maxY + 1 && (int64_t)b.minY <= (int64_t)a.maxY + 1;
    }

    // R88: the rectangles merged where they touch, so a cell is solved once per frame
    std::vector<CellRect> tileMergeRects(std::vector<CellRect> rects){
        bool merged = true;
        while (merged){
            merged = false;
            for (size_t i = 0; i < rects.size() && !merged; i++){
                for (size_t j = i + 1; j < rects.size(); j++){
                    if (!tileRectsTouch(rects[i], rects[j]))
                        continue;
                    rects[i].minX = std::min(rects[i].minX, rects[j].minX);
                    rects[i].minY = std::min(rects[i].minY, rects[j].minY);
                    rects[i].maxX = std::max(rects[i].maxX, rects[j].maxX);
                    rects[i].maxY = std::max(rects[i].maxY, rects[j].maxY);
                    rects.erase(rects.begin() + (std::ptrdiff_t)j);
                    merged = true;
                    break;
                }
            }
        }
        return rects;
    }

    CellRect tileClipRect(const CellRect& rect, const CellRect& to){
        CellRect out;
        out.minX = std::max(rect.minX, to.minX);
        out.minY = std::max(rect.minY, to.minY);
        out.maxX = std::min(rect.maxX, to.maxX);
        out.maxY = std::min(rect.maxY, to.maxY);
        return out;
    }

    // the entries anchored outside `region` go (a full solve's output covers the region only)
    void tileDropOutside(TileEntries& entries, const CellRect& region){
        for (const ChunkCoord& coord : entries.sortedChunks()){
            const CellRect chunk = entries.chunkRect(coord);
            const CellRect inside = tileClipRect(chunk, region);
            if (inside.isEmpty()){
                entries.removeRect(chunk);
                continue;
            }
            if (inside.minY > chunk.minY) entries.removeRect(CellRect{chunk.minX, chunk.minY, chunk.maxX, inside.minY - 1});
            if (inside.maxY < chunk.maxY) entries.removeRect(CellRect{chunk.minX, inside.maxY + 1, chunk.maxX, chunk.maxY});
            if (inside.minX > chunk.minX) entries.removeRect(CellRect{chunk.minX, inside.minY, inside.minX - 1, inside.maxY});
            if (inside.maxX < chunk.maxX) entries.removeRect(CellRect{inside.maxX + 1, inside.minY, chunk.maxX, inside.maxY});
        }
    }

}

TilemapSystem::TilemapSystem(Scene* scene): SubSystem(scene){
    signature.set(scene->getComponentId<TilemapLayerComponent>());
    declareHookType(scene->getComponentId<TilemapLayerComponent>());
    declareHookType(scene->getComponentId<TilemapCollider2DComponent>());
}

void TilemapSystem::load(){
}

void TilemapSystem::draw(){
}

void TilemapSystem::destroy(){
    auto layers = scene->getComponentArray<TilemapLayerComponent>();
    for (size_t i = 0; i < layers->size(); i++)
        releaseLayer(layers->getEntity(i), layers->getComponentFromIndex(i));
}

void TilemapSystem::onComponentRemoved(Entity entity, ComponentId componentId){
    if (componentId == scene->getComponentId<TilemapLayerComponent>()){
        if (TilemapLayerComponent* layer = scene->findComponent<TilemapLayerComponent>(entity))
            releaseLayer(entity, *layer);
    }else if (componentId == scene->getComponentId<TilemapCollider2DComponent>()){
        if (TilemapCollider2DComponent* collider = scene->findComponent<TilemapCollider2DComponent>(entity))
            tilemapcolliders::release(scene, entity, *collider);
    }
}

Entity TilemapSystem::findGrid(Entity entity) const{
    Entity current = entity;
    while (current != NULL_ENTITY){
        if (scene->findComponent<GridComponent>(current))
            return current;
        const Transform* transform = scene->findComponent<Transform>(current);
        if (!transform)
            break;
        current = transform->parent;
    }
    return NULL_ENTITY;
}

TileGridSpec TilemapSystem::layerSpec(Entity entity, const TilemapLayerComponent& layer) const{
    const Entity gridEntity = findGrid(entity);
    if (gridEntity != NULL_ENTITY)
        return gridSpecOf(scene->getComponent<GridComponent>(gridEntity));
    TileGridSpec spec;
    const double ppu = (double)Engine::getPixelsPerUnit();
    if (std::shared_ptr<const TilesetRuntime> runtime = layer.tileset.empty() ? nullptr : TilesetPool::get(layer.tileset.path)){
        spec.cellWidth = runtime->data->tileWidth / ppu;
        spec.cellHeight = runtime->data->tileHeight / ppu;
    }
    return spec;
}

void TilemapSystem::releaseLayer(Entity entity, TilemapLayerComponent& layer){
    if (!layer.state)
        return;
    if (layer.state->attached){
        if (std::shared_ptr<RenderSystem> render = scene->findSystem<RenderSystem>())
            render->detachInstanceChunks(entity);
    }
    layer.state.reset();
}

TilemapChunkParams TilemapSystem::chunkParams(const TilemapLayerComponent& layer) const{
    const TilemapLayerState& state = *layer.state;
    TilemapChunkParams params;
    params.cells = &layer.cells.read();
    params.grid = state.spec;
    params.tileset = state.tileset.get();
    params.pixelsPerUnit = state.ppu;
    params.tileAnchorX = layer.tileAnchor.x;
    params.tileAnchorY = layer.tileAnchor.y;
    params.dualGrid = layer.dualGrid;
    params.snapEdges = state.snapEdges;
    params.seed = layer.seed;
    params.animationMs = (int64_t)state.animationMs;
    params.individual = layer.mode == TilemapRenderMode::Individual;
    params.entries = drawnEntries(layer);
    params.cellsHideEntries = tilemapvalues::isRuleLayer(layer);
    return params;
}

void TilemapSystem::buildChunk(TilemapLayerComponent& layer, TilemapChunkRuntime& chunk) const{
    TilemapLayerState& state = *layer.state;
    chunk.batch.setPivotsEnabled(state.list.lead.hasPivots());
    if (state.list.lead.hasFx())
        chunk.batch.enableFx();
    tilechunk::build(chunkParams(layer), chunk.coord, chunk.batch, chunk.build);
}

void TilemapSystem::syncChunkList(TilemapLayerComponent& layer){
    TilemapLayerState& state = *layer.state;
    const TileGridSpec& spec = state.spec;
    SpriteInstanceChunkList& list = state.list;
    const TileCells& cells = layer.cells.read();
    std::vector<ChunkCoord> order;
    order.reserve(state.chunks.size());
    for (const auto& entry : state.chunks)
        order.push_back(entry.first);
    const int size = cells.getChunkSize();
    std::sort(order.begin(), order.end(), [&](const ChunkCoord& a, const ChunkCoord& b){
        return tilegrid::painterLess(spec, CellCoord{a.x * size, a.y * size}, CellCoord{b.x * size, b.y * size});
    });
    const TilePoint shift = tilegrid::tileShift(spec, layer.tileAnchor.x, layer.tileAnchor.y, layer.dualGrid);
    AABB union_;
    union_.setNull();
    std::vector<SpriteInstanceChunk> previous = std::move(list.chunks);
    list.chunks.clear();
    list.chunks.reserve(order.size());
    for (const ChunkCoord& coord : order){
        TilemapChunkRuntime& runtime = *state.chunks.at(coord);
        SpriteInstanceChunk entry;
        // only what the chunk's batch went through: an Individual layer's entries are its rows
        // (a range of the batch and a sort item each), and the list made here is whole chunks
        if (runtime.listIndex < previous.size() && previous[runtime.listIndex].batch == &runtime.batch){
            entry.lastDrawn = previous[runtime.listIndex].lastDrawn;
            entry.needsBuild = previous[runtime.listIndex].needsBuild;
        }
        entry.batch = &runtime.batch;
        entry.bounds = tilechunk::chunkBounds(spec, cells.chunkRect(coord), state.overhangX, state.overhangY, shift);
        union_.merge(entry.bounds);
        runtime.listIndex = list.chunks.size();
        list.chunks.push_back(entry);
    }
    list.bounds = union_;
    list.revision++;
}

void TilemapSystem::syncIndividualRows(TilemapLayerComponent& layer){
    TilemapLayerState& state = *layer.state;
    SpriteInstanceChunkList& list = state.list;
    const std::vector<SpriteInstanceChunk> chunks = list.chunks;
    list.chunks.clear();
    for (size_t c = 0; c < chunks.size(); c++){
        for (auto& entry : state.chunks){
            if (&entry.second->batch != chunks[c].batch)
                continue;
            TilemapChunkRuntime& runtime = *entry.second;
            bool first = true;
            for (const TilemapChunkRow& row : runtime.build.rows){
                SpriteInstanceChunk part = chunks[c];
                part.rangeFirst = row.first;
                part.rangeCount = row.count;
                part.sortItem = true;
                float local[3];
                tilegrid::planeToLocal(state.spec, TilePoint{row.anchorU, row.anchorV}, local);
                part.sortPoint = Vector3(local[0], local[1], local[2]);
                if (first){
                    runtime.listIndex = list.chunks.size();
                    first = false;
                }
                list.chunks.push_back(part);
            }
            if (first){
                // an empty chunk keeps one entry, so the next sync still knows its batch
                SpriteInstanceChunk part = chunks[c];
                part.rangeFirst = 0;
                part.rangeCount = 0;
                part.sortItem = true;
                runtime.listIndex = list.chunks.size();
                list.chunks.push_back(part);
            }
            break;
        }
    }
    list.revision++;
}

void TilemapSystem::updateAnimations(Entity entity, TilemapLayerComponent& layer, double dt){
    TilemapLayerState& state = *layer.state;
    (void)entity;
    if (!paused)
        state.animationMs += dt * 1000.0 * (double)layer.animationSpeed;
    if (!state.tileset || state.tileset->animations.empty())
        return;
    const int64_t ms = (int64_t)state.animationMs;
    const TilemapChunkParams params = chunkParams(layer);
    for (auto& entry : state.chunks){
        TilemapChunkRuntime& chunk = *entry.second;
        if (chunk.build.animated.empty())
            continue;
        // one comparison while no frame changes (R60)
        if (ms < chunk.build.nextFrameMs)
            continue;
        bool changed = false;
        if (!tilechunk::updateAnimation(params, chunk.batch, chunk.build, ms, changed)){
            if (layer.mode == TilemapRenderMode::Individual)
                layer.needUpdate = true;
            else
                state.list.chunks[chunk.listIndex].needsBuild = true;
        }
    }
}

void TilemapSystem::updateLayer(Entity entity, TilemapLayerComponent& layer, double dt){
    // S106 R2, R8: a Values layer draws nothing; updateValuesLayer did its work
    if (tilemapvalues::isValuesLayer(layer))
        return;
    if (!layer.enabled){
        releaseLayer(entity, layer);
        return;
    }
    if (!layer.state)
        layer.state = std::make_shared<TilemapLayerState>();
    TilemapLayerState& state = *layer.state;
    state.rebuilt = 0;

    // ---- what the chunks depend on
    bool allDirty = layer.needUpdate;
    layer.needUpdate = false;
    if (state.tilesetPath != layer.tileset.path || state.tilesetRevision != TilesetPool::revision()){
        state.tilesetPath = layer.tileset.path;
        state.tilesetRevision = TilesetPool::revision();
        std::shared_ptr<const TilesetRuntime> next = layer.tileset.empty() ? nullptr : TilesetPool::get(layer.tileset.path);
        if (next != state.tileset){
            state.tileset = next;
            allDirty = true;
        }
    }
    const Entity gridEntity = findGrid(entity);
    const uint64_t gridRevision = gridEntity != NULL_ENTITY ? scene->getComponent<GridComponent>(gridEntity).revision : 0;
    if (gridEntity != state.grid || gridRevision != state.gridRevision || state.ppu != (double)Engine::getPixelsPerUnit()){
        state.grid = gridEntity;
        state.gridRevision = gridRevision;
        state.spec = layerSpec(entity, layer);
        state.ppu = (double)Engine::getPixelsPerUnit();
        allDirty = true;
    }
    if (state.spec.cellWidth <= 0.0 || state.spec.cellHeight <= 0.0)
        return;
    std::shared_ptr<RenderSystem> render = scene->findSystem<RenderSystem>();
    const bool snap = render && render->hasPixelSnapVariants();
    if (snap != state.snapEdges){
        state.snapEdges = snap;
        allDirty = true;
    }

    // ---- the cells (S106: a layer drawing entries takes its chunk size even with no cell painted,
    // as its entries share the cells' chunks)
    const bool drawsEntries = tilemapvalues::isRuleLayer(layer) || layer.bakedTiles.isSet();
    if ((layer.cells.isSet() || drawsEntries) && layer.chunkSize != layer.cells.read().getChunkSize() && TileCells::isValidChunkSize(layer.chunkSize))
        layer.cells.edit().setChunkSize(layer.chunkSize);
    const TileCells& cells = layer.cells.read();
    layer.cellCount = (uint32_t)cells.cellCount();
    layer.chunkCount = (uint32_t)cells.chunkCount();

    // ---- S106: a Rule layer's generated entries, a layer's baked ones; both in the cells' chunks
    if (tilemapvalues::isRuleLayer(layer)){
        updateRuleLayer(entity, layer);
    }else if (state.generated.isSet() || state.ruleReady){
        // no longer a Rule layer: its generated entries go
        state.generated = TileEntriesRef();
        state.ruleReady = false;
        state.pendingSolve.clear();
        state.refusal.clear();
    }
    if (!tilemapvalues::isRuleLayer(layer) && layer.bakedTiles.isSet() && layer.bakedTiles.read().getChunkSize() != cells.getChunkSize() &&
            !layer.bakedTiles.read().empty())
        layer.bakedTiles.edit().setChunkSize(cells.getChunkSize());
    const TileEntries* entries = drawnEntries(layer);
    if (entries && entries->empty())
        entries = nullptr;
    const bool entriesMoved = entries != state.entriesStore || (entries && entries->getRevision() != state.entriesStoreRevision);
    bool overhangMoved = false;
    if (entriesMoved){
        layer.generatedTiles = entries ? (uint32_t)entries->entryCount() : 0u;
        // R38: the culling bounds reach the entries' offsets (a stamp's tiles are entries too)
        double reachX = 0.0, reachY = 0.0;
        if (entries){
            for (const auto& [coord, chunk] : entries->chunks()){
                for (const TileEntry& entry : chunk.entries){
                    reachX = std::max(reachX, (double)std::abs((int)entry.offsetX));
                    reachY = std::max(reachY, (double)std::abs((int)entry.offsetY));
                }
            }
        }
        if (reachX != state.entryOverhangX || reachY != state.entryOverhangY){
            state.entryOverhangX = reachX;
            state.entryOverhangY = reachY;
            state.overhangX = (state.tileOverhangX + state.entryOverhangX) / state.ppu;
            state.overhangY = (state.tileOverhangY + state.entryOverhangY) / state.ppu;
            overhangMoved = true;
        }
    }

    // ---- the mesh the instances draw (R2: a layer without a Mesh draws nothing)
    MeshComponent* mesh = scene->findComponent<MeshComponent>(entity);
    if (!mesh)
        return;
    bool meshChanged = false;
    if (!mesh->tileLayer){
        mesh->tileLayer = true;
        meshChanged = true;
    }
    if (mesh->buffer.getCount() == 0 || mesh->numSubmeshes == 0 || mesh->buffer.getAttribute(AttributeType::POSITION) == nullptr){
        MeshSystem::prepareTileLayerMesh(*mesh);
        meshChanged = true;
    }
    if (mesh->numSubmeshes > 0 && state.tileset && !state.tileset->pages.empty()){
        Texture& texture = mesh->submeshes[0].material.baseColorTexture;
        if (texture.getPath() != state.tileset->pages[0]){
            texture.setAlphaBorderAuto(true);
            texture.setPath(state.tileset->pages[0]);
            mesh->submeshes[0].needUpdateTexture = true;
        }
    }
    // the Scene view's Focus On dims the other layers through the alpha (S50 R65): runtime only
    Vector4 tint = layer.tint;
    tint.w *= layer.focusDim;
    if (mesh->numSubmeshes > 0 && std::memcmp(state.appliedTint, &tint, sizeof(state.appliedTint)) != 0){
        std::memcpy(state.appliedTint, &tint, sizeof(state.appliedTint));
        mesh->submeshes[0].material.baseColorFactor = tint;
    }
    uint8_t attributes = MeshSystem::spriteBatchAttributes(*mesh, false, scene->getDefaultCustomShader(ShaderType::MESH));
    attributes &= (uint8_t)MeshBatchAttribute_SpriteFx;
    if (attributes != mesh->batchAttributes){
        mesh->batchAttributes = attributes;
        meshChanged = true;
    }
    if (meshChanged && mesh->loaded)
        mesh->needReload = true;

    if (!state.attached && render){
        render->attachInstanceChunks(entity, &state.list);
        state.attached = true;
    }
    if (!state.list.build){
        const Entity owner = entity;
        Scene* ownerScene = scene;
        state.list.build = [this, owner, ownerScene](SpriteInstanceChunk& chunk){
            TilemapLayerComponent* target = ownerScene->findComponent<TilemapLayerComponent>(owner);
            if (!target || !target->state)
                return;
            for (auto& entry : target->state->chunks){
                if (&entry.second->batch == chunk.batch){
                    buildChunk(*target, *entry.second);
                    target->state->rebuilt++;
                    break;
                }
            }
            chunk.needsBuild = false;
        };
    }

    // ---- which chunks changed, by revision: a chunk's revision names its cells in this store and
    // in every copy of it (TileCells' clock), so another store (an undo snapshot, a clone that
    // wrote) is compared chunk by chunk too
    bool listChanged = overhangMoved;
    std::vector<ChunkCoord> changed;
    // (the chunks of the cells and of the entries drawn with them, S106: a Rule layer's cells are
    // mostly empty and its chunks are its generated entries')
    if (state.tileset && (allDirty || &cells != state.store || cells.getRevision() != state.storeRevision || entriesMoved)){
        for (auto it = state.chunks.begin(); it != state.chunks.end();){
            if (!cells.chunk(it->first) && !(entries && entries->chunk(it->first))){
                changed.push_back(it->first);
                it = state.chunks.erase(it);
                listChanged = true;
            }else{
                ++it;
            }
        }
        auto visit = [&](ChunkCoord coord){
            const TileChunk* cellChunk = cells.chunk(coord);
            const TileEntryChunk* entryChunk = entries ? entries->chunk(coord) : nullptr;
            const uint64_t cellRevision = cellChunk ? cellChunk->revision : 0;
            const uint64_t entryRevision = entryChunk ? entryChunk->revision : 0;
            auto found = state.chunks.find(coord);
            if (found == state.chunks.end()){
                auto runtime = std::make_unique<TilemapChunkRuntime>();
                runtime->coord = coord;
                found = state.chunks.emplace(coord, std::move(runtime)).first;
                changed.push_back(coord);
                listChanged = true;
            }else if (allDirty || found->second->seenRevision != cellRevision || found->second->seenEntriesRevision != entryRevision){
                changed.push_back(coord);
            }
            found->second->seenRevision = cellRevision;
            found->second->seenEntriesRevision = entryRevision;
        };
        for (const auto& entry : cells.chunks())
            visit(entry.first);
        if (entries){
            for (const auto& entry : entries->chunks()){
                if (!cells.chunk(entry.first))
                    visit(entry.first);
            }
        }
        state.store = &cells;
        state.storeRevision = cells.getRevision();
        state.entriesStore = entries;
        state.entriesStoreRevision = entries ? entries->getRevision() : 0;
    }
    if (!state.tileset && !state.chunks.empty()){
        // R89: a missing tileset draws nothing and keeps the cells
        state.chunks.clear();
        listChanged = true;
    }
    if (state.tileset && allDirty){
        double overhangX = 0.0, overhangY = 0.0;
        for (const TileRenderInfo& tile : state.tileset->tiles){
            if (tile.valid){
                overhangX = std::max(overhangX, std::max<double>(tile.width, tile.height) + std::abs(tile.offsetX));
                overhangY = std::max(overhangY, std::max<double>(tile.width, tile.height) + std::abs(tile.offsetY));
            }
        }
        state.tileOverhangX = overhangX;
        state.tileOverhangY = overhangY;
        state.overhangX = (state.tileOverhangX + state.entryOverhangX) / state.ppu;
        state.overhangY = (state.tileOverhangY + state.entryOverhangY) / state.ppu;
        listChanged = true;
    }
    const bool individual = layer.mode == TilemapRenderMode::Individual;
    // (Individual mode sorted the list into rows: back to one entry per chunk to compare)
    if (listChanged || (individual && !changed.empty()))
        syncChunkList(layer);
    if (individual){
        for (const ChunkCoord& coord : changed){
            auto found = state.chunks.find(coord);
            if (found != state.chunks.end()){
                buildChunk(layer, *found->second);
                state.rebuilt++;
            }
        }
        for (SpriteInstanceChunk& entry : state.list.chunks)
            entry.needsBuild = false;
    }
    for (const ChunkCoord& coord : changed){
        auto found = state.chunks.find(coord);
        if (found != state.chunks.end() && !individual)
            state.list.chunks[found->second->listIndex].needsBuild = true;
    }

    // ---- the pages every chunk binds, and the chunks in view rebuilt now
    if (state.tileset && mesh->numSubmeshes > 0){
        for (auto& entry : state.chunks){
            entry.second->batch.setPages(state.tileset->pages, mesh->submeshes[0].material.baseColorTexture);
            entry.second->batch.setPivotsEnabled(state.list.lead.hasPivots());
        }
    }
    const uint64_t commit = SokolSystem::getCommitCount();
    std::vector<TilemapChunkRuntime*> builds;
    for (auto& entry : state.chunks){
        SpriteInstanceChunk& listed = state.list.chunks[entry.second->listIndex];
        // R33: built the first time it is visible, then again when dirty and still seen
        if (listed.needsBuild && listed.lastDrawn != 0 && commit - listed.lastDrawn <= 1){
            builds.push_back(entry.second.get());
            listed.needsBuild = false;
        }
        if (!individual && layer.gpuResidency == TilemapGpuResidency::Visible && entry.second->batch.isGpuCreated()){
            if (listed.lastDrawn + 1 >= commit){
                entry.second->unseenSeconds = 0.0f;
            }else{
                entry.second->unseenSeconds += (float)dt;
                if (entry.second->unseenSeconds > kChunkResidencySeconds){
                    entry.second->batch.destroyGpu();
                }
            }
        }
    }
    if (!builds.empty()){
        state.rebuilt += (uint32_t)builds.size();
        if (builds.size() > kMaxSerialChunkBuilds){
            jobs::parallelFor(builds.size(), [&](size_t i){ buildChunk(layer, *builds[i]); });
        }else{
            for (TilemapChunkRuntime* chunk : builds)
                buildChunk(layer, *chunk);
        }
    }
    if (individual && (listChanged || !changed.empty()))
        syncIndividualRows(layer);
    // the edited chunks the colliders find themselves, at the next fixed step or 2D query (TilemapColliders.h)
    if (allDirty){
        if (TilemapCollider2DComponent* collider = scene->findComponent<TilemapCollider2DComponent>(entity))
            tilemapcolliders::markAll(*collider);
    }
    updateAnimations(entity, layer, dt);
}

void TilemapSystem::updateColliders(){
    auto colliders = scene->getComponentArray<TilemapCollider2DComponent>();
    for (size_t i = 0; i < colliders->size(); i++){
        TilemapCollider2DComponent& collider = colliders->getComponentFromIndex(i);
        const Entity entity = colliders->getEntity(i);
        TilemapLayerComponent* layer = scene->findComponent<TilemapLayerComponent>(entity);
        if (!layer || !layer->enabled || !collider.enabled){
            tilemapcolliders::release(scene, entity, collider);
            continue;
        }
        if (collider.source == TileColliderSource::Values){
            // S106 R6, R8: a Values layer's cells by their value's collision, without a tileset;
            // R136: no table (a missing .tilerules), no shapes
            if (!layer->state || !tilemapvalues::isValuesLayer(*layer))
                continue;
            const TileValueTableRef table = tilemapvalues::tableOf(*layer);
            static const std::vector<TileValueDef> kNoValues;
            tilemapcolliders::update(scene, entity, *layer, collider, layer->state->spec, nullptr, table.known() ? table.values : &kNoValues,
                                     layer->state->valueBounds);
            continue;
        }
        if (!layer->state || !layer->state->tileset)
            continue;
        tilemapcolliders::update(scene, entity, *layer, collider, layer->state->spec, layer->state->tileset.get(), nullptr, TileLayerBounds());
    }
}

void TilemapSystem::update(double dt){
    auto layers = scene->getComponentArray<TilemapLayerComponent>();
    if (layers->size() == 0)
        return;
    // S106: what every Values layer's values changed this frame, before the Rule layers read it
    for (size_t i = 0; i < layers->size(); i++){
        TilemapLayerComponent& layer = layers->getComponentFromIndex(i);
        if (tilemapvalues::isValuesLayer(layer))
            updateValuesLayer(layers->getEntity(i), layer);
    }
    for (size_t i = 0; i < layers->size(); i++)
        updateLayer(layers->getEntity(i), layers->getComponentFromIndex(i), dt);
    updateColliders();
}

// ---- S106 Tile Rules

const TileEntries* TilemapSystem::drawnEntries(const TilemapLayerComponent& layer){
    if (tilemapvalues::isRuleLayer(layer))
        return layer.state && layer.state->generated.isSet() ? &layer.state->generated.read() : nullptr;
    if (tilemapvalues::isValuesLayer(layer))
        return nullptr;
    return layer.bakedTiles.isSet() ? &layer.bakedTiles.read() : nullptr;
}

bool TilemapSystem::rulesLive(const TilemapLayerComponent& layer) const{
    if (editMode)
        return true;
    if (tilemapvalues::isValuesLayer(layer))
        return layer.runtimeRules;
    const TilemapLayerComponent* source = layer.valueSource != NULL_ENTITY ? scene->findComponent<TilemapLayerComponent>(layer.valueSource) : nullptr;
    return source && source->runtimeRules;
}

void TilemapSystem::refreshRules(const std::string& path){
    auto layers = scene->getComponentArray<TilemapLayerComponent>();
    for (size_t i = 0; i < layers->size(); i++){
        TilemapLayerComponent& layer = layers->getComponentFromIndex(i);
        if (!tilemapvalues::isRuleLayer(layer) || !layer.state)
            continue;
        if (!path.empty() && TileRulesPool::pathOf(layer.tileRules) != path && layer.tileset.path != path)
            continue;
        layer.state->refreshAll = true;
        // the asset is looked up again (the editor may have replaced it in the pool)
        layer.state->rulesPoolRevision = UINT64_MAX;
    }
}

bool TilemapSystem::refreshRuleLayer(Entity entity, const CellRect* rect, std::string& error){
    TilemapLayerComponent* layer = scene->findComponent<TilemapLayerComponent>(entity);
    if (!layer || !tilemapvalues::isRuleLayer(*layer)){
        error = "this is not a Rule layer (a Tilemap Layer with Tile Rules and a Rule Layer)";
        return false;
    }
    if (!rulesLive(*layer)){
        error = "its Value Source's Runtime Rules is off, so its Tile Rules are not part of the game: turn on Runtime Rules on the Values layer";
        return false;
    }
    if (!layer->state)
        layer->state = std::make_shared<TilemapLayerState>();
    if (rect){
        if (!rect->isEmpty())
            layer->state->refreshRegions.push_back(*rect);
    }else{
        layer->state->refreshAll = true;
    }
    return true;
}

void TilemapSystem::updateValuesLayer(Entity entity, TilemapLayerComponent& layer){
    if (!layer.state)
        layer.state = std::make_shared<TilemapLayerState>();
    TilemapLayerState& state = *layer.state;
    // R2, R8: no instance is drawn: its mesh stays a tile layer's with an empty chunk list, as a
    // layer without a tileset is (a layer that just became a Values layer gives its chunks back)
    if (MeshComponent* mesh = scene->findComponent<MeshComponent>(entity)){
        bool meshChanged = false;
        if (!mesh->tileLayer){
            mesh->tileLayer = true;
            meshChanged = true;
        }
        if (mesh->buffer.getCount() == 0 || mesh->numSubmeshes == 0 || mesh->buffer.getAttribute(AttributeType::POSITION) == nullptr){
            MeshSystem::prepareTileLayerMesh(*mesh);
            meshChanged = true;
        }
        if (meshChanged && mesh->loaded)
            mesh->needReload = true;
        if (!state.attached){
            if (std::shared_ptr<RenderSystem> render = scene->findSystem<RenderSystem>()){
                render->attachInstanceChunks(entity, &state.list);
                state.attached = true;
            }
        }
    }
    if (!state.chunks.empty() || !state.list.chunks.empty()){
        state.chunks.clear();
        state.list.chunks.clear();
        state.list.revision++;
        state.store = nullptr;
        state.entriesStore = nullptr;
    }
    if (state.generated.isSet() || state.ruleReady){
        state.generated = TileEntriesRef();
        state.ruleReady = false;
        state.pendingSolve.clear();
    }
    bool allDirty = layer.needUpdate;
    layer.needUpdate = false;

    const Entity gridEntity = findGrid(entity);
    const uint64_t gridRevision = gridEntity != NULL_ENTITY ? scene->getComponent<GridComponent>(gridEntity).revision : 0;
    if (gridEntity != state.grid || gridRevision != state.gridRevision || state.ppu != (double)Engine::getPixelsPerUnit()){
        state.grid = gridEntity;
        state.gridRevision = gridRevision;
        state.spec = layerSpec(entity, layer);
        state.ppu = (double)Engine::getPixelsPerUnit();
        allDirty = true;
    }

    if (layer.cells.isSet() && layer.chunkSize != layer.cells.read().getChunkSize() && TileCells::isValidChunkSize(layer.chunkSize))
        layer.cells.edit().setChunkSize(layer.chunkSize);
    const TileCells& cells = layer.cells.read();
    layer.cellCount = (uint32_t)cells.cellCount();
    layer.chunkCount = (uint32_t)cells.chunkCount();
    layer.generatedTiles = 0;

    // the table its collider and NavGrid read: the cooked one, else its asset's (R138, R91)
    if (!layer.valueTable.isSet()){
        if (state.valueRulesPath != layer.tileRules.path || state.valueRulesPoolRevision != TileRulesPool::revision()){
            state.valueRulesPath = layer.tileRules.path;
            state.valueRulesPoolRevision = TileRulesPool::revision();
            state.valueRules = TileRulesPool::get(layer.tileRules);
        }
    }else{
        state.valueRules.reset();
        state.valueRulesPath.clear();
    }
    const void* table = layer.valueTable.isSet() ? (const void*)&layer.valueTable : (const void*)state.valueRules.get();
    const uint64_t generation = layer.valueTable.isSet() ? 0 : (state.valueRules ? state.valueRules->generation : 0);
    if (table != state.valueTableSeen || generation != state.valueTableGeneration){
        state.valueTableSeen = table;
        state.valueTableGeneration = generation;
        allDirty = true;
    }
    const TileLayerBounds bounds = tilemapvalues::layerBounds(scene, entity);
    if (bounds != state.valueBounds){
        state.valueBounds = bounds;
        allDirty = true;
    }

    // ---- which values changed: the chunks by revision (any writer: brushes, undo, MCP), and the
    // exact rectangles when only tilemapvalues::writeValues wrote since the last look (R88)
    std::vector<ChunkCoord> changed;
    std::vector<CellRect> regions;
    bool full = !state.valueCompared;
    if (!full && (&cells != state.valueStore || cells.getRevision() != state.valueStoreRevision)){
        for (auto it = state.valueSeen.begin(); it != state.valueSeen.end();){
            if (!cells.chunk(it->first)){
                changed.push_back(it->first);
                it = state.valueSeen.erase(it);
            }else{
                ++it;
            }
        }
        for (const auto& [coord, chunk] : cells.chunks()){
            auto found = state.valueSeen.find(coord);
            if (found == state.valueSeen.end() || found->second != chunk.revision)
                changed.push_back(coord);
        }
        const bool exact = !state.valueEdits.empty() && state.valueEditsStore == &cells && state.valueEditsFrom == state.valueStoreRevision &&
                           state.valueEditsTo == cells.getRevision();
        if (exact){
            regions = state.valueEdits;
        }else{
            for (const ChunkCoord& coord : changed)
                regions.push_back(cells.chunkRect(coord));
        }
    }
    if (full || &cells != state.valueStore || cells.getRevision() != state.valueStoreRevision){
        state.valueSeen.clear();
        for (const auto& [coord, chunk] : cells.chunks())
            state.valueSeen[coord] = chunk.revision;
        state.valueStore = &cells;
        state.valueStoreRevision = cells.getRevision();
    }
    state.valueEdits.clear();
    state.valueEditsStore = nullptr;
    if (full || !regions.empty()){
        state.valueSerial++;
        state.valueFull = full;
        state.valueRegions = full ? std::vector<CellRect>() : std::move(regions);
    }
    state.valueCompared = true;

    // R6, R8: its collider follows, tileset or not
    if (TilemapCollider2DComponent* collider = scene->findComponent<TilemapCollider2DComponent>(entity)){
        if (allDirty || full)
            tilemapcolliders::markAll(*collider);
        else if (!changed.empty())
            tilemapcolliders::markDirty(*collider, std::span<const ChunkCoord>(changed));
    }
}

void TilemapSystem::refuseRuleLayer(Entity entity, TilemapLayerComponent& layer, const std::string& why){
    TilemapLayerState& state = *layer.state;
    if (state.refusal != why){
        state.refusal = why;
        Log::warn("Rule layer '%s': %s", scene->getEntityName(entity).c_str(), why.c_str());
    }
    // nothing generated is drawn while it is refused
    if (state.generated.isSet())
        state.generated = TileEntriesRef();
    state.ruleReady = false;
    state.pendingSolve.clear();
    state.solvedRules = nullptr;
}

void TilemapSystem::queueFullSolve(Entity entity, TilemapLayerComponent& layer, const CellRect& region){
    TilemapLayerState& state = *layer.state;
    TileEntries& out = state.generated.edit();
    tileDropOutside(out, region);
    std::vector<CellRect> pieces;
    tileRulePieces(region, out.getChunkSize(), pieces);
    // R85: the chunks nearest the camera first
    const Entity camera = scene->getCamera();
    const Transform* cameraTransform = camera != NULL_ENTITY ? scene->findComponent<Transform>(camera) : nullptr;
    const Transform* layerTransform = scene->findComponent<Transform>(entity);
    if (cameraTransform && layerTransform){
        const Vector3 local = layerTransform->modelMatrix.inverse() * cameraTransform->worldPosition;
        const float xyz[3] = {local.x, local.y, local.z};
        const CellCoord eye = tilegrid::localToCell(state.spec, tilegrid::localToPlane(state.spec, xyz));
        auto distance = [&](const CellRect& piece){
            const int64_t dx = std::max<int64_t>({(int64_t)piece.minX - eye.x, (int64_t)eye.x - piece.maxX, 0});
            const int64_t dy = std::max<int64_t>({(int64_t)piece.minY - eye.y, (int64_t)eye.y - piece.maxY, 0});
            return dx * dx + dy * dy;
        };
        std::stable_sort(pieces.begin(), pieces.end(), [&](const CellRect& a, const CellRect& b){ return distance(a) < distance(b); });
    }
    state.pendingSolve = std::move(pieces);
}

void TilemapSystem::solveRuleRects(Entity entity, TilemapLayerComponent& layer, const TileCells& values, const tilerules::SolveContext& context,
                                   std::vector<CellRect> rects){
    (void)entity;
    // the profiler's band for R91's check: a scene without Rule layers never shows it
    JE_PROFILE_SCOPE("TileRules.Solve");
    TilemapLayerState& state = *layer.state;
    TileEntries& out = state.generated.edit();
    std::vector<CellRect> pieces;
    for (const CellRect& rect : rects)
        tileRulePieces(rect, out.getChunkSize(), pieces);
    if (pieces.empty())
        return;
    // R85: one job per chunk piece (synchronous where there are no threads), then written in order
    std::vector<std::vector<TileCellEntry>> solved(pieces.size());
    auto solveOne = [&](size_t i){ tilerules::solveEntries(values, context, pieces[i], solved[i]); };
    if (pieces.size() > kMaxSerialChunkBuilds){
        jobs::parallelFor(pieces.size(), solveOne);
    }else{
        for (size_t i = 0; i < pieces.size(); i++)
            solveOne(i);
    }
    for (size_t i = 0; i < pieces.size(); i++)
        out.replaceRect(pieces[i], solved[i]);
}

void TilemapSystem::updateRuleLayer(Entity entity, TilemapLayerComponent& layer){
    TilemapLayerState& state = *layer.state;
    // ---- the Values layer it reads (R3: under the same Grid) and its Grid's layout (R17)
    TilemapLayerComponent* source = layer.valueSource != NULL_ENTITY ? scene->findComponent<TilemapLayerComponent>(layer.valueSource) : nullptr;
    if (!source || !tilemapvalues::isValuesLayer(*source) || !source->state){
        refuseRuleLayer(entity, layer, "its Value Source is not a Values layer (a Tilemap Layer with Tile Rules and an empty Rule Layer): it draws no generated tiles");
        return;
    }
    if (findGrid(layer.valueSource) != findGrid(entity)){
        refuseRuleLayer(entity, layer, "its Value Source '" + scene->getEntityName(layer.valueSource) +
                                       "' is under another Grid, so their cells do not agree (R3): put both layers under one Grid");
        return;
    }
    if (!tilerules::supportsLayout(state.spec.layout)){
        refuseRuleLayer(entity, layer, "layout_mismatch: Tile Rules need a Rectangle or Isometric Grid, where a square pattern has one meaning (R17)");
        return;
    }
    const TilemapLayerState& values = *source->state;
    const int chunkSize = layer.cells.read().getChunkSize();

    // ---- R138: a cooked scene's output is drawn as loaded; a game re-solves it only with Runtime Rules
    if (!editMode && !state.ruleReady && layer.bakedTiles.isSet()){
        state.generated = layer.bakedTiles;
        if (state.generated.read().getChunkSize() != chunkSize && !state.generated.read().empty())
            state.generated.edit().setChunkSize(chunkSize);
        state.ruleReady = true;
        state.sourceSerial = values.valueSerial;
        state.refusal.clear();
        state.solvedRules = nullptr;
        state.solvedSource = layer.valueSource;
        state.solvedSeed = layer.seed;
        state.solvedGroups = layer.enabledGroups;
        state.solvedGridRevision = state.gridRevision;
        state.solvedBounds = tilemapvalues::layerBounds(scene, layer.valueSource);
        state.solvedChunkSize = chunkSize;
        return;
    }
    const bool live = editMode || source->runtimeRules;
    const bool sourceMoved = values.valueSerial != state.sourceSerial;
    if (state.ruleReady && !live){
        // R9: the art stays as it was (the write API warned once)
        state.sourceSerial = values.valueSerial;
        state.refreshAll = false;
        state.refreshRegions.clear();
        return;
    }
    if (state.ruleReady && !sourceMoved && !state.refreshAll && state.refreshRegions.empty() && state.pendingSolve.empty() &&
            state.rulesPoolRevision == TileRulesPool::revision() && state.tileset.get() == state.solvedTileset &&
            (!state.tileset || state.tileset->generation == state.solvedTilesetGeneration) && layer.seed == state.solvedSeed &&
            layer.enabledGroups == state.solvedGroups && layer.valueSource == state.solvedSource && state.gridRevision == state.solvedGridRevision &&
            chunkSize == state.solvedChunkSize && state.solvedRules && state.rules && state.rules->data.get() == state.solvedRules &&
            layer.ruleLayer == state.rules->data->layers[(size_t)state.solvedRuleLayer].name &&
            tilemapvalues::layerBounds(scene, layer.valueSource) == state.solvedBounds)
        return;     // nothing it reads changed (one comparison per input while a level sits still)

    // ---- the asset (only now: a scene without a Rule layer that solves never loads one, R91)
    if (state.rulesPath != layer.tileRules.path || state.rulesPoolRevision != TileRulesPool::revision()){
        state.rulesPath = layer.tileRules.path;
        state.rulesPoolRevision = TileRulesPool::revision();
        state.rules = TileRulesPool::get(layer.tileRules);
    }
    if (!state.rules || !state.rules->data){
        const std::string why = TileRulesPool::lastError(TileRulesPool::pathOf(layer.tileRules));
        refuseRuleLayer(entity, layer, "tile_rules_missing: its Tile Rules '" + layer.tileRules.path + "' did not load" +
                                       (why.empty() ? std::string() : " (" + why + ")") + ": it draws no generated tiles until it does");
        return;
    }
    const TileRulesData& rules = *state.rules->data;
    const int ruleIndex = rules.findLayer(layer.ruleLayer);
    if (ruleIndex < 0){
        std::string names;
        for (const TileRuleLayer& each : rules.layers)
            names += (names.empty() ? "" : ", ") + each.name;
        refuseRuleLayer(entity, layer, "unknown_rule_layer: '" + layer.ruleLayer + "' is not a rule layer of '" + layer.tileRules.path +
                                       "' (its rule layers: " + (names.empty() ? "none" : names) + ")");
        return;
    }
    if (!state.tileset || !state.tileset->data)
        return;     // its tileset loads first (R25: it draws with it)
    state.refusal.clear();

    // ---- what it was solved from: a change of any of it is a full solve (R33)
    const TileLayerBounds bounds = tilemapvalues::layerBounds(scene, layer.valueSource);
    // cooked entries (R138) count as solved from the asset and tileset they meet first
    const bool cooked = state.ruleReady && !state.solvedRules;
    const bool inputsMoved = !state.ruleReady ||
                             (!cooked && (state.solvedRules != &rules || state.solvedRulesGeneration != state.rules->generation ||
                                          state.solvedRuleLayer != ruleIndex || state.solvedTileset != state.tileset.get() ||
                                          state.solvedTilesetGeneration != state.tileset->generation)) ||
                             state.solvedSeed != layer.seed ||
                             state.solvedGroups != layer.enabledGroups || state.solvedSource != layer.valueSource ||
                             state.solvedGridRevision != state.gridRevision || state.solvedBounds != bounds || state.solvedChunkSize != chunkSize;
    if (!state.compiled || state.solvedRules != &rules || state.solvedRulesGeneration != state.rules->generation || state.solvedRuleLayer != ruleIndex ||
            state.solvedGroups != layer.enabledGroups)
        state.compiled = tilerules::compile(rules, ruleIndex, layer.enabledGroups);
    if (state.generated.read().getChunkSize() != chunkSize)
        state.generated.edit().setChunkSize(chunkSize);

    tilerules::SolveContext context{rules, ruleIndex, *state.tileset->data};
    context.seed = layer.seed;
    context.enabledGroups = std::span<const std::string>(layer.enabledGroups);
    context.bounds = bounds.cells;
    context.bounded = bounds.bounded;
    context.layout = state.spec.layout;
    context.opaque = std::span<const uint8_t>(state.tileset->opaque);
    context.compiled = state.compiled.get();
    const TileCells& valueCells = source->cells.read();

    bool solvedNow = false;
    std::vector<CellRect> rects;
    const bool full = inputsMoved || state.refreshAll || (sourceMoved && (values.valueFull || values.valueSerial != state.sourceSerial + 1));
    if (full){
        const CellRect region = tilerules::solveRegion(valueCells, context);
        if (editMode){
            queueFullSolve(entity, layer, region);
        }else{
            // a game shows the whole output at its first frame
            tileDropOutside(state.generated.edit(), region);
            rects.push_back(region);
            state.pendingSolve.clear();
        }
    }else if (sourceMoved){
        // R23: each changed rectangle grown by floor(N / 2); nothing propagates further
        for (const CellRect& changed : values.valueRegions){
            CellRect grown = tilerules::affected(rules, ruleIndex, changed, std::span<const std::string>(layer.enabledGroups));
            if (bounds.bounded)
                grown = tileClipRect(grown, bounds.cells);
            if (!grown.isEmpty())
                rects.push_back(grown);
        }
    }
    for (const CellRect& rect : state.refreshRegions)
        rects.push_back(bounds.bounded ? tileClipRect(rect, bounds.cells) : rect);
    state.refreshRegions.clear();
    state.refreshAll = false;
    state.sourceSerial = values.valueSerial;
    state.solvedRules = &rules;
    state.solvedRulesGeneration = state.rules->generation;
    state.solvedRuleLayer = ruleIndex;
    state.solvedTileset = state.tileset.get();
    state.solvedTilesetGeneration = state.tileset->generation;
    state.solvedSeed = layer.seed;
    state.solvedGroups = layer.enabledGroups;
    state.solvedSource = layer.valueSource;
    state.solvedGridRevision = state.gridRevision;
    state.solvedBounds = bounds;
    state.solvedChunkSize = chunkSize;
    state.ruleReady = true;

    if (!rects.empty()){
        // R88: the merged regions in one solve, each touched chunk changed once
        solveRuleRects(entity, layer, valueCells, context, tileMergeRects(std::move(rects)));
        solvedNow = true;
    }
    if (!state.pendingSolve.empty()){
        // Edit mode's full solve: within the frame's budget, nearest the camera first
        const auto start = std::chrono::steady_clock::now();
        size_t done = 0;
        while (done < state.pendingSolve.size()){
            const size_t count = std::min(kRuleSolveBatch, state.pendingSolve.size() - done);
            std::vector<CellRect> batch(state.pendingSolve.begin() + (std::ptrdiff_t)done, state.pendingSolve.begin() + (std::ptrdiff_t)(done + count));
            solveRuleRects(entity, layer, valueCells, context, std::move(batch));
            done += count;
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            if (ms >= kEditSolveBudgetMs)
                break;
        }
        state.pendingSolve.erase(state.pendingSolve.begin(), state.pendingSolve.begin() + (std::ptrdiff_t)done);
        solvedNow = true;
    }
    if (solvedNow)
        layer.ruleSolves++;
}

void TilemapSystem::fixedUpdate(double){
    if (scene->getComponentArray<TilemapCollider2DComponent>()->size() == 0)
        return;
    updateColliders();
}
