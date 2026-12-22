// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef SUBSYSTEM_TILEMAP_COLLIDERS_H
#define SUBSYSTEM_TILEMAP_COLLIDERS_H

// The per-chunk colliders of a Tilemap Collider 2D (docs/specs/S50-grid-tilemap.md R38-R43, D8).
// The TilemapSystem calls update() once per fixed step, before physics, and the PhysicsSystem
// before a 2D query when a cell changed since (#416): update() finds the chunks whose cells
// changed by their revisions (so an edit made between frames, earlier in the step or earlier in
// the same callback is in the step's world and the query's), the dirty chunks and the neighbours
// that see their cells rebuild on jobs, and the chunks whose colliders changed are written to the
// Rigidbody2D's generated list (R42).
// Without JASPERENGINE_PHYSICS_2D every function here does nothing.

#include "Export.h"
#include "ecs/Entity.h"
#include "subsystem/TilemapValues.h"
#include "tilemap/TileColliderBuilder.h"

#include <cstdint>
#include <map>
#include <span>
#include <unordered_map>
#include <unordered_set>

namespace jasperengine{

    class Scene;
    struct TilemapLayerComponent;
    struct TilemapCollider2DComponent;
    struct TilesetRuntime;

    struct TileColliderState{
        std::unordered_set<ChunkCoord, ChunkCoordHash> dirty;
        bool allDirty = true;
        // the cells the colliders follow: the store and its revision, and each chunk's revision
        // (TileCells' clock), compared with the layer's at every update
        const void* seenStore = nullptr;
        uint64_t seenRevision = 0;
        std::unordered_map<ChunkCoord, uint64_t, ChunkCoordHash> seenChunks;
        // a collider without a Rigidbody2D warned once
        bool warnedNoBody = false;
        // what each chunk last gave: an unchanged result leaves its colliders alone (R41)
        std::map<ChunkCoord, TileColliderChunk> built;
        // chunks built and chunks whose colliders were replaced, for the tests and diagnostics
        uint64_t chunksBuilt = 0;
        uint64_t chunksReplaced = 0;
    };

    namespace tilemapcolliders{

        JASPERENGINE_API void markDirty(TilemapCollider2DComponent& collider, std::span<const ChunkCoord> chunks);
        // every chunk rebuilds; only the ones whose shapes differ are replaced (a changed field of
        // the collider itself replaces them all: needUpdate)
        JASPERENGINE_API void markAll(TilemapCollider2DComponent& collider);
        // rebuilds what is dirty (marked, or cells changed since the last update) and writes the
        // results to the entity's Rigidbody2D; `tileset` may be null while it loads (nothing is
        // generated from a null one). Source values (S106 R6): `values` is the Values layer's table
        // and `bounds` its R4 bounds
        JASPERENGINE_API void update(Scene* scene, Entity entity, const TilemapLayerComponent& layer,
                                     TilemapCollider2DComponent& collider, const TileGridSpec& grid,
                                     const TilesetRuntime* tileset, const std::vector<TileValueDef>* values = nullptr,
                                     const TileLayerBounds& bounds = TileLayerBounds());
        // a disabled or removed component: its generated colliders go
        JASPERENGINE_API void release(Scene* scene, Entity entity, TilemapCollider2DComponent& collider);
    }

}

#endif // SUBSYSTEM_TILEMAP_COLLIDERS_H
