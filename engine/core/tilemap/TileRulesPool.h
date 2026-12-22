// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef TILEMAP_TILE_RULES_POOL_H
#define TILEMAP_TILE_RULES_POOL_H

// Tile Rules assets loaded for use (docs/specs/S106-level-design.md R10, R33, R136): a .tilerules
// loads by path (or by an AssetRef: its GUID first, then its path hint) and is cached; tile names
// in its rules are resolved to ids against each rule layer's tileset (TilesetPool) as it loads, so
// the solver only ever sees ids. The editor invalidates an entry when the file changes on disk
// (S05) and replaces it after its own writes (set), as TilesetPool does; a layer compares
// revision() to know when to solve again.
//
// Nothing loads a .tilerules until a Rule layer (or a Values layer with runtimeRules) asks for it:
// a scene without Rule layers never touches this pool (R91).
//
// Thread-safe: get() may be called from jobs; the returned data is immutable.

#include "Export.h"
#include "asset/AssetRef.h"
#include "tilemap/TileRules.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine{

    struct TileRulesRuntime{
        std::string path;
        std::shared_ptr<const TileRulesData> data;
        // the load's problems as "field: message" (unknown keys, a tile name no tileset has, a
        // rule layer's tileset that does not load); the asset still loads with them
        std::vector<std::string> warnings;
        // moves on with every load or set of any entry, so users rebuild what they derived
        uint64_t generation = 0;
    };

    class JASPERENGINE_API TileRulesPool{
    public:
        // cached, else loaded, its tile names resolved; null when the file does not load or parse
        // (the warning is logged once until the file changes)
        static std::shared_ptr<const TileRulesRuntime> get(const std::string& path);
        // by GUID first (AssetMap: a moved file keeps its references), then the path hint
        static std::shared_ptr<const TileRulesRuntime> get(const AssetRef& ref);
        // cached only (no load)
        static std::shared_ptr<const TileRulesRuntime> find(const std::string& path);
        // a document from memory (an unsaved edit, an MCP preview), its names resolved as get()
        // does; not cached
        static std::shared_ptr<const TileRulesRuntime> resolve(const std::string& path, std::shared_ptr<const TileRulesData> data);
        // replaces the cached entry with `data` (the editor after a write)
        static void set(const std::string& path, std::shared_ptr<const TileRulesData> data);
        static void invalidate(const std::string& path);
        static void clear();
        // moves on with every change of any entry
        static uint64_t revision();
        // the error of the last failed load of `path` ("" when it loaded)
        static std::string lastError(const std::string& path);
        // the path an AssetRef names now: its GUID's current path when the asset map knows it, else its hint
        static std::string pathOf(const AssetRef& ref);
    };

}

#endif // TILEMAP_TILE_RULES_POOL_H
