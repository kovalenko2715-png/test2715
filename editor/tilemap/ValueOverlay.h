// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The values over the Scene view's art (docs/specs/S106-level-design.md R104): the active Values
// layer's cells in their value colours while a tile tool is up on it, and every Values layer's with
// the Scene view's Gizmos > Show Values (SceneDisplaySettings::showValues). Only the cells in view
// are drawn, capped; values outside a Level's bounds (R4: stored, read by nothing) are drawn faint.
// A scene with no Values layer pays one look at its Tilemap Layers (R91).

#pragma once

#include "imgui.h"

namespace jasperengine::editor {
    class Project;
    struct SceneProject;
}

namespace jasperengine::editor::tilemap {

    void drawValueOverlay(Project* project, SceneProject& sceneProject, const ImVec2& canvasMin, const ImVec2& engineScale);

}
