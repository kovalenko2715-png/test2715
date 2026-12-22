// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Check Level in the Inspector (docs/specs/S106-level-design.md R123, R128): a button on the Level,
// Level World and Grid Inspectors opens the Scene Check window on that GameObject
// (docs/specs/scene-check-presets-build-content.md R24), where each finding selects and frames its
// GameObject or cells and the fixable ones are fixed.

#include "InspectorWindow.h"

#include "App.h"
#include "Backend.h"
#include "external/IconsFontAwesome6.h"
#include "util/UIProbe.h"
#include "window/SceneCheckWindow.h"

#include "imgui.h"

using namespace jasperengine;
using namespace jasperengine::editor;

void editor::InspectorWindow::drawLevelCheckButton(SceneProject* sceneProject, const std::vector<Entity>& entities) {
    if (entities.size() != 1 || !sceneProject || !sceneProject->scene) return;
    if (ImGui::Button(ICON_FA_LIST_CHECK " Check Level")) {
        if (SceneCheckWindow* window = Backend::getApp().getSceneCheckWindow()) window->openFor(sceneProject->id, entities[0]);
    }
    if (UIProbe::enabled()) UIProbe::item("level.check_level");
    ImGui::SetItemTooltip("Opens the Scene Check on this GameObject: references, fields, bounds, coverage, collision, seams, limits and "
                          "the scene rules, with fixes");
}
