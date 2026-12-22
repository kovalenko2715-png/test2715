// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef TILEMAP_SYSTEM_H
#define TILEMAP_SYSTEM_H

// Tilemap Layers at runtime (docs/specs/S50-grid-tilemap.md R29, R31-R37, R41, R62): after the
// frame's world transforms it finds each layer's Grid and Tileset, compares the cell store's chunk
// revisions with what it built, rebuilds the changed chunks that are in view, advances animated
// tiles, and keeps the chunks' GPU buffers resident only where they are seen. Registered after
// NavigationSystem and before PhysicsSystem, so a Tilemap Collider 2D's chunks rebuild before the
// physics step. A scene with no layers stops at the empty component arrays.
//
// Tile Rules (docs/specs/S106-level-design.md R2-R9, R11, R23-R26, R33, R35-R42, R85, R88, R91):
// Values layers draw nothing and report their changed chunks to their collider (and, through their
// revisions, NavGrids) without a tileset; each frame first finds what every Values layer's values
// changed, then each Rule layer re-solves what that touched (R23's affected() rectangles, merged:
// one solve per frame and one rebuild per touched chunk) into its generated entries, which its
// chunks draw with its cells. In Edit mode (the editor's scenes) a Rule layer re-solves on every
// change of its inputs, a full solve on jobs per chunk, the chunks nearest the camera first, within
// a frame budget; otherwise (games, Play) it draws its cooked entries, or solves once when it has
// none, and re-solves value writes only when its Values layer's Runtime Rules is on. A scene without
// Rule layers runs no solver code and loads no .tilerules (R91).

#include "SubSystem.h"

#include "component/GridComponent.h"
#include "component/TilemapCollider2DComponent.h"
#include "component/TilemapLayerComponent.h"
#include "render/sprite/SpriteInstanceBatch.h"
#include "subsystem/TilemapValues.h"
#include "tilemap/TileEntries.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TilemapChunkBuilder.h"
#include "tilemap/TilesetPool.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace jasperengine{

    namespace tilerules{
        struct CompiledRuleLayer;
        struct SolveContext;
    }

    struct TilemapChunkRuntime{
        ChunkCoord coord;
        SpriteInstanceBatch batch;
        TilemapChunkBuild build;
        // the chunk's revision last compared: a chunk out of view is not built, and its next edit
        // is still told from the ones before it (its colliders rebuild once per change, R58)
        uint64_t seenRevision = 0;
        // and its entries' (S106: generated or baked tiles)
        uint64_t seenEntriesRevision = 0;
        float unseenSeconds = 0.0f;
        size_t listIndex = 0;
    };

    // a Tilemap Layer's runtime: its chunks and what they were built from (never saved)
    struct JASPERENGINE_API TilemapLayerState{
        SpriteInstanceChunkList list;
        std::unordered_map<ChunkCoord, std::unique_ptr<TilemapChunkRuntime>, ChunkCoordHash> chunks;
        std::shared_ptr<const TilesetRuntime> tileset;
        std::string tilesetPath;
        uint64_t tilesetRevision = 0;
        uint64_t gridRevision = 0;
        Entity grid = NULL_ENTITY;
        TileGridSpec spec;
        double overhangX = 0.0, overhangY = 0.0;
        const TileCells* store = nullptr;
        uint64_t storeRevision = 0;
        float appliedTint[4] = {-1.0f, -1.0f, -1.0f, -1.0f};
        double animationMs = 0.0;
        bool attached = false;
        bool snapEdges = false;
        double ppu = 0.0;
        // the chunks rebuilt last update (R33's, for tests)
        uint32_t rebuilt = 0;

        // ---- S106: the entries drawn (TilemapSystem::drawnEntries), as last compared
        const TileEntries* entriesStore = nullptr;
        uint64_t entriesStoreRevision = 0;
        // the culling overhang (R38) of the tiles and of the entries' offsets, in pixels
        double tileOverhangX = 0.0, tileOverhangY = 0.0;
        double entryOverhangX = 0.0, entryOverhangY = 0.0;

        // ---- S106: a Values layer: its plane's chunk revisions as last compared, and what changed
        // the last frame they changed (valueSerial moves on then)
        std::unordered_map<ChunkCoord, uint64_t, ChunkCoordHash> valueSeen;
        const TileCells* valueStore = nullptr;
        uint64_t valueStoreRevision = 0;
        bool valueCompared = false;
        uint64_t valueSerial = 0;
        bool valueFull = false;                  // every cell (a new store, the first look)
        std::vector<CellRect> valueRegions;      // else these
        // the exact rectangles tilemapvalues::writeValues recorded since the last compare, valid
        // while the store went from valueEditsFrom to valueEditsTo through those writes only (R88)
        std::vector<CellRect> valueEdits;
        const TileCells* valueEditsStore = nullptr;
        uint64_t valueEditsFrom = 0;
        uint64_t valueEditsTo = 0;
        // its asset (only without a cooked table), and what its collider was last built from
        std::shared_ptr<const TileRulesRuntime> valueRules;
        std::string valueRulesPath;
        uint64_t valueRulesPoolRevision = UINT64_MAX;
        const void* valueTableSeen = nullptr;
        uint64_t valueTableGeneration = UINT64_MAX;
        TileLayerBounds valueBounds;
        // R9: the warning of a write in a game with Runtime Rules off was logged
        bool runtimeRulesWarned = false;

        // ---- S106: a Rule layer: its generated entries (runtime, never saved: D3) and what they
        // were solved from
        TileEntriesRef generated;
        bool ruleReady = false;                  // generated holds a whole output (solved or cooked)
        std::shared_ptr<const TileRulesRuntime> rules;
        std::string rulesPath;
        uint64_t rulesPoolRevision = UINT64_MAX;
        std::shared_ptr<const tilerules::CompiledRuleLayer> compiled;
        const TileRulesData* solvedRules = nullptr;
        uint64_t solvedRulesGeneration = 0;
        int solvedRuleLayer = -1;
        const TilesetRuntime* solvedTileset = nullptr;
        uint64_t solvedTilesetGeneration = 0;
        uint32_t solvedSeed = 0;
        std::vector<std::string> solvedGroups;
        Entity solvedSource = NULL_ENTITY;
        uint64_t solvedGridRevision = 0;
        TileLayerBounds solvedBounds;
        int solvedChunkSize = 0;
        uint64_t sourceSerial = 0;
        // refreshRules: everything, or these rectangles, at the next update
        bool refreshAll = false;
        std::vector<CellRect> refreshRegions;
        // Edit mode's full solve: the chunk pieces still to solve, nearest the camera first
        std::vector<CellRect> pendingSolve;
        // the last refusal logged (a reason is logged once until it changes)
        std::string refusal;
    };

    class JASPERENGINE_API TilemapSystem : public SubSystem{
    public:
        explicit TilemapSystem(Scene* scene);

        void load() override;
        void draw() override;
        void destroy() override;
        void update(double dt) override;
        void fixedUpdate(double dt) override;
        void onComponentRemoved(Entity entity, ComponentId componentId) override;

        // the nearest Grid on the GameObject or above; NULL_ENTITY: none
        Entity findGrid(Entity entity) const;
        // the layout a layer uses: its Grid's, or a Rectangle of the tileset's tile size over the
        // project's Pixels Per Unit (R2)
        TileGridSpec layerSpec(Entity entity, const TilemapLayerComponent& layer) const;
        // every Tilemap Collider 2D's chunks whose cells changed rebuild (TilemapColliders.h): at
        // each fixed step before Physics, each frame, and before a 2D query
        // (PhysicsSystem::prepareQueries2D)
        void updateColliders();
        // the chunks rebuilt on the last update of this layer (tests, R33)
        uint32_t getRebuiltChunks(const TilemapLayerComponent& layer) const { return layer.state ? layer.state->rebuilt : 0; }

        // ---- S106 Tile Rules
        // Edit mode (the editor's own scenes): Rule layers re-solve on every change of their inputs.
        // Off, the default (games and Play): a Rule layer draws its cooked entries, or solves once
        // when it has none, and re-solves value writes only when its Values layer's Runtime Rules
        // is on (R9, R33, R138)
        void setEditMode(bool edit) { editMode = edit; }
        bool isEditMode() const { return editMode; }
        // R33, R106: every Rule layer that reads `path` (its .tilerules or its tileset, assets
        // relative; "" every Rule layer) re-solves all its cells at the next update
        void refreshRules(const std::string& path = std::string());
        // R125 refreshRules: a Rule layer re-solves its cells (all, or `rect`) at the next update;
        // false with the error when it may not (not a Rule layer; in a game, its Values layer's
        // Runtime Rules off, so its asset is not in the build)
        bool refreshRuleLayer(Entity entity, const CellRect* rect, std::string& error);
        // whether a layer's rules may solve now: Edit mode, or its Values layer's Runtime Rules
        bool rulesLive(const TilemapLayerComponent& layer) const;
        // the entries a layer draws: a Rule layer's generated ones, else its baked ones; null: none
        static const TileEntries* drawnEntries(const TilemapLayerComponent& layer);
        // a Rule layer's full solve has chunks left (Edit mode solves them over several frames)
        bool isSolving(const TilemapLayerComponent& layer) const { return layer.state && !layer.state->pendingSolve.empty(); }

    private:
        bool editMode = false;

        void updateLayer(Entity entity, TilemapLayerComponent& layer, double dt);
        void updateValuesLayer(Entity entity, TilemapLayerComponent& layer);
        void updateRuleLayer(Entity entity, TilemapLayerComponent& layer);
        void refuseRuleLayer(Entity entity, TilemapLayerComponent& layer, const std::string& why);
        void solveRuleRects(Entity entity, TilemapLayerComponent& layer, const TileCells& values, const tilerules::SolveContext& context, std::vector<CellRect> rects);
        void queueFullSolve(Entity entity, TilemapLayerComponent& layer, const CellRect& region);
        void releaseLayer(Entity entity, TilemapLayerComponent& layer);
        void buildChunk(TilemapLayerComponent& layer, TilemapChunkRuntime& chunk) const;
        TilemapChunkParams chunkParams(const TilemapLayerComponent& layer) const;
        void syncChunkList(TilemapLayerComponent& layer);
        void syncIndividualRows(TilemapLayerComponent& layer);
        void updateAnimations(Entity entity, TilemapLayerComponent& layer, double dt);
    };

}

#endif // TILEMAP_SYSTEM_H
