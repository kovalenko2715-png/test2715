// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT
//
// .tileset files (S50 R11, S05): the pool drops its copy, so the layers using the file resolve it
// again on their next update and rebuild their chunks (its revision moved). .tilerules files
// (S106 R33) likewise through their own pool; the Rule layers reading either re-solve.

#include "ReloadHandlers.h"

#include "Project.h"
#include "tilemap/TileRulesRefresh.h"
#include "tilemap/TileRulesPool.h"
#include "tilemap/TilesetPool.h"

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

void reload::reloadTilesets(Context& ctx, const std::vector<fs::path>& files) {
    for (const fs::path& path : files) {
        const std::string assetPath = ctx.project.normalizeToAssetsRelative(path).generic_string();
        TilesetPool::invalidate(assetPath);
        tilemap::refreshTileRules(ctx.project, assetPath);
        ctx.service.recordDone("tileset", path, 0.0);
    }
}

void reload::reloadTileRules(Context& ctx, const std::vector<fs::path>& files) {
    for (const fs::path& path : files) {
        const std::string assetPath = ctx.project.normalizeToAssetsRelative(path).generic_string();
        TileRulesPool::invalidate(assetPath);
        tilemap::refreshTileRules(ctx.project, assetPath);
        ctx.service.recordDone("tilerules", path, 0.0);
    }
}
