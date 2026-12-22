// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "imgui.h"

#include <cstdint>

namespace jasperengine::editor {

    class Project;
    struct SceneProject;

    // The Scene view's side of the script-field gizmos (docs/specs/S106-level-design.md R45, R46, R113):
    // each frame it gathers the selected objects' gizmos, or every object's while Gizmos > Field
    // Gizmos is on (FieldGizmos), and draws them over the view's image, batched by kind; the error
    // marks always. The selected objects' points, path and loop values get handles: a drag moves one,
    // snapped to the nearest Grid's cell centres unless Ctrl is held, as one undo step. Called by
    // SceneWindow; nothing runs in Play, and nothing is read while the toggle is off and nothing is
    // selected (R91).
    class FieldGizmoView {
    public:
        // over the view's image; canvasMin is its top-left corner on screen, engineScale the engine
        // pixels per view pixel
        static void draw(Project* project, SceneProject& sceneProject, ImVec2 canvasMin, ImVec2 engineScale);

        // a left press at engine canvas coordinates x, y: true when it took a handle (its drag is
        // the handle's until the release)
        static bool mousePress(Project* project, SceneProject* sceneProject, float x, float y);
        // freeMove: Ctrl held, no snapping
        static void mouseDrag(Project* project, SceneProject* sceneProject, float x, float y, bool freeMove);
        // the drag ends: one undo step when the point moved
        static void mouseRelease(Project* project, SceneProject* sceneProject);
        // Esc in the middle of a drag: the point goes back; false when no drag was going on
        static bool cancelDrag(Project* project, SceneProject* sceneProject);
        static bool isDragging(uint32_t sceneId);
    };

}
