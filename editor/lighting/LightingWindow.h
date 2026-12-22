// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Window > Rendering > Lighting (docs/specs/S105-baked-dynamic-lighting.md R66) for the selected scene:
// Generate Lighting (a dirty final bake) with Bake Preview, Bake Everything and Clear Baked Data, the
// running bake's phase, progress and Cancel; the scene's bake Settings (undo steps); the Status of its
// bake; the Findings of R52 with their one-step Fix; and Preview Effects (editor-only, not saved).
// Also the bake's other human surfaces that read the same job (R70): the light badges of the Scene
// view and the Hierarchy (a running bake's status bar line is App's, beside the MCP jobs). The buttons' logic is in
// LightingActions.h.

#include "ecs/Entity.h"
#include "imgui.h"
#include "lighting/LightBakeFindings.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace jasperengine {
    class Vector3;
}

namespace jasperengine::editor {

    class Project;
    struct SceneProject;

    class LightingWindow {
    public:
        static constexpr const char* WINDOW_NAME = "Lighting";
        // the findings and the file's size are read again at most this often (s)
        static constexpr double REFRESH_SECONDS = 0.5;

        explicit LightingWindow(Project* project);

        void show();
        void setOpen(bool open);
        void openBakedAO();
        bool isOpen() const { return windowOpen; }

        // R70: the badge of each Mixed light's state (stale, overflow, not baked) and the marks of an
        // effect, a pattern and bounce, over the light icons of a stopped 3D scene. Reads the bake
        // job's staleness (checked at most once a second), nothing else per frame
        using ToScreen = std::function<bool(const Vector3& world, float& x, float& y)>;
        static void drawSceneBadges(Project* project, SceneProject& sceneProject, const ToScreen& toScreen, ImVec2 canvasMin, ImVec2 canvasSize);
        // R70: the same badge on a Hierarchy row's icon (rowMin: the row's top left, label at labelX)
        static void drawHierarchyBadge(Project* project, SceneProject& sceneProject, Entity entity, ImVec2 rowMin, ImVec2 rowMax, float labelX,
                                       const std::string& icon);

    private:
        Project* project;
        bool windowOpen = false;
        bool focusBakedAO = false;
        // a setting being dragged or typed: its value until the edit ends (then one undo step)
        std::string editingSetting;
        double editingValue = 0.0;
        // what the window last read (REFRESH_SECONDS)
        double refreshedAt = -1.0;
        uint32_t refreshedScene = 0;
        std::vector<LightBakeFinding> findings;
        uint64_t diskBytes = 0;
        std::string fixError;

        void refresh(SceneProject& sceneProject, bool force);
        void drawBakeBar(SceneProject& sceneProject);
        void drawSettings(SceneProject& sceneProject);
        void drawStatus(SceneProject& sceneProject);
        void drawFindings(SceneProject& sceneProject);
    };

}
