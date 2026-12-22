// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The LDtk importer's level-design view (docs/specs/S106-level-design.md R67 to R82): what
// LdtkImporter.cpp hands over once S50's view is read, and the rule conversion of R71. Internal to
// the importer.

#ifndef TILEMAP_LDTK_LEVEL_DESIGN_H
#define TILEMAP_LDTK_LEVEL_DESIGN_H

#include "tilemap/import/ImportJsonReader.h"
#include "tilemap/import/ImportPlan.h"

#include "json.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace jasperengine::editor::tilemapimport::detail {

    // A level as read: inline, or the .ldtkl it names, with the context its errors carry
    struct LdtkLevelSource {
        const nlohmann::json* level = nullptr;
        std::string path;          // "" for an external level (its own file's root)
        SourceContext ctx;
        int world = 0;             // index in the world sources
    };

    // A world: an entry of `worlds`, or the project's root for a single-world project
    struct LdtkWorldSource {
        const nlohmann::json* world = nullptr;
        std::string path;
    };

    // The tile id of an LDtk tile's `src` pixel position in a tileset made from its image (ids are
    // positions, S50 D11); -1 when the position is not a tile's corner of that image
    inline int64_t ldtkTileId(const TilesetData& data, int64_t sx, int64_t sy) {
        if (data.sources.empty() || data.tiles.empty()) return -1;
        const TilesetSource& source = data.sources[0];
        const int stepX = data.tileWidth + source.spacing;
        const int stepY = data.tileHeight + source.spacing;
        const int64_t sourceX = sx - source.margin;
        const int64_t sourceY = sy - source.margin;
        const int columns = data.tiles.back().atX + 1;
        const int rows = data.tiles.back().atY + 1;
        if (sourceX < 0 || sourceY < 0 || sourceX % stepX != 0 || sourceY % stepY != 0 || sourceX / stepX >= columns || sourceY / stepY >= rows) return -1;
        return sourceY / stepY * columns + sourceX / stepX;
    }

    // Fills the plan's level-design view. S50's view is read first, so the tilesets every tile
    // layer uses exist (`tilesetIndices`: LDtk tileset uid -> plan tileset)
    void readLdtkLevelDesign(const nlohmann::json& root, const SourceContext& ctx, const std::vector<LdtkWorldSource>& worlds,
                             const std::vector<LdtkLevelSource>& levels, const std::map<int64_t, int>& tilesetIndices, ImportPlan& plan);

    // A layer definition whose rule groups become one rule layer of a Tile Rules asset
    struct LdtkRuleLayerSource {
        const nlohmann::json* def = nullptr;
        std::string path;
    };

    struct LdtkConvertedRules {
        ImportRuleAsset asset;
        // per layer definition uid: rule group uid -> its group's name in the document
        std::map<int64_t, std::map<int64_t, std::string>> groupNames;
    };

    // R70, R71: an IntGrid layer definition's values and the rule groups of `ruleLayers` (the
    // IntGrid layer itself and the auto-layers reading it) as a §6.2 document. Rules and values that
    // do not convert are named in plan.notImported
    LdtkConvertedRules convertLdtkRules(const nlohmann::json& intGridDef, const std::string& path, const std::vector<LdtkRuleLayerSource>& ruleLayers,
                                        const std::map<int64_t, int>& tilesetIndices, ImportPlan& plan, const SourceContext& ctx);

    // A name usable as a value or group token of a pattern (§6.2): letters, digits and '_', not
    // starting with a digit; `fallback` when nothing is left
    std::string ldtkIdentifier(const std::string& text, const std::string& fallback);

}

#endif // TILEMAP_LDTK_LEVEL_DESIGN_H
