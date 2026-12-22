// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "InspectorReferencedBy.h"

#include "Project.h"
#include "external/IconsFontAwesome6.h"
#include "util/ScriptReferences.h"
#include "util/UIProbe.h"

#include "imgui.h"

#include <string>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::editor;

void jasperengine::editor::drawReferencedBy(Project* project, SceneProject* sceneProject, Entity entity) {
    if (!project || !sceneProject || !sceneProject->scene || entity == NULL_ENTITY) return;
    const std::vector<ScriptReferenceSite> sites = ScriptReferences::to(sceneProject->scene, entity, sceneProject->id);
    if (sites.empty()) return;
    ImGui::Spacing();
    const std::string header = std::string(ICON_FA_LINK " Referenced By (") + std::to_string(sites.size()) + ")###inspector_referenced_by";
    const bool open = ImGui::CollapsingHeader(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
    ImGui::SetItemTooltip("The script properties of this scene that reference this GameObject; click one to select its GameObject. "
                          "Deleting this GameObject sets them to None (undo brings them back)");
    if (!open) return;
    for (size_t i = 0; i < sites.size(); i++) {
        const ScriptReferenceSite& site = sites[i];
        ImGui::PushID(static_cast<int>(i));
        const std::string label = ScriptReferences::describe(sceneProject->scene, site);
        if (ImGui::Selectable(label.c_str())) {
            project->replaceSelectedEntities(sceneProject->id, {site.referrer});
        }
        ImGui::SetItemTooltip("Select %s", sceneProject->scene->getEntityName(site.referrer).c_str());
        UIProbe::item("inspector.referencedBy." + std::to_string(i));
        ImGui::PopID();
    }
}
