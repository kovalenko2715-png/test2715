// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "imgui.h"

#include <cstdint>

namespace jasperengine::editor {

    class Project;
    struct SceneProject;

    // The Scene view's side of the zone gizmos (docs/specs/ambience-zones.md R20): each frame it
    // gathers the selected Ambience and Audio Reverb Zones (ZoneGizmos), draws their shapes and
    // handles over the view's image, and drags a handle along its axis: the radius, a box's size or a
    // reverb distance follows live, and the release makes one undo step; Esc puts it back. Called by
    // SceneWindow; nothing is drawn or read in Play or without a selected zone.
    class ZoneGizmoView {
    public:
        // over the view's image; canvasMin is its top-left corner on screen, engineScale the engine
        // pixels per view pixel
        static void draw(Project* project, SceneProject& sceneProject, ImVec2 canvasMin, ImVec2 engineScale);

        // a left press at engine canvas coordinates x, y: true when it took a handle
        static bool mousePress(Project* project, SceneProject* sceneProject, float x, float y);
        static void mouseDrag(Project* project, SceneProject* sceneProject, float x, float y);
        // the drag ends: one undo step when the value changed
        static void mouseRelease(Project* project, SceneProject* sceneProject);
        // Esc in the middle of a drag: the value goes back; false when no drag was going on
        static bool cancelDrag(Project* project, SceneProject* sceneProject);
        static bool isDragging(uint32_t sceneId);
    };

}
