// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The open scenes re-solve their Rule layers after an edit of a Tile Rules asset or of a tileset
// a rule layer draws with (docs/specs/S106-level-design.md R33, R106): the Tile Rules window calls
// it after each write (and its undo), the hot reload of a .tilerules or a .tileset after the file
// changed on disk. The asset itself goes through TileRulesPool first (set after a write,
// invalidate after a change on disk); this makes the Rule layers that read it solve again at the
// next frame and the Scene views redraw.

#pragma once

#include <string>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::tilemap {

    // every Rule layer of the open scenes and prefab stages reading `assetsPath` (a .tilerules, or
    // the tileset a Rule layer draws with; assets relative) re-solves; "" every Rule layer
    void refreshTileRules(Project& project, const std::string& assetsPath);

}
