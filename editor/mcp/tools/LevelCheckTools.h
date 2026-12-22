// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// check_level (docs/specs/S106-level-design.md R123, R124, R126, R128, R129, §6.7; group tilemaps;
// agent guide docs/mcp/guide/tilemaps.md "Checking a level"): the MCP face of tilemap/LevelCheck.h,
// and the hint other tools owe it (R127).

#include "ecs/Entity.h"
#include "mcp/McpJson.h"

namespace jasperengine::editor {
    struct SceneProject;
}

namespace jasperengine::editor::mcp::levelchecktools {

    // R127: an edit_tilemap result that changed a level's content (a `place` op that wrote, a
    // `values` op that wrote) points at check_level: `next` gains the call that checks the Level
    // holding `edited` (a Grid or a layer), else its Grid. A `next` already there keeps its text
    // first. Call it only for an edit that was applied, not for a preview.
    void addCheckLevelHint(Json& result, SceneProject* sceneProject, Entity edited);

}
