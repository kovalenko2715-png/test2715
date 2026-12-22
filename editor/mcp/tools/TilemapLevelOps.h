// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Levels for agents in edit_tilemap and get_tilemap (docs/specs/S106-level-design.md R65, R119,
// R121, R124, R129, R132; guide docs/mcp/guide/tilemaps.md "Levels"). TilemapGridTools.cpp asks
// these first; they add no parameter to either tool: the ops are free-form objects, and get_tilemap
// answers by the kind of its `entity`.

#include <memory>

namespace jasperengine::editor::mcp {

    class McpCall;

    namespace tilemaplevelops {
        // edit_tilemap whose ops hold add_level, move_level or resize_level: all of the call's ops
        // run as one undo step (any failure rolls them all back; preview writes nothing). True when
        // the call was one and has been answered
        bool editLevels(const std::shared_ptr<McpCall>& call);
        // get_tilemap on a Level or a Level World: the overview (each Level's name, rectangle,
        // depth, neighbours with their spans, layer and object counts; `image`: one composite).
        // True when the entity was one and the call has been answered
        bool getLevels(const std::shared_ptr<McpCall>& call);
    }

}
