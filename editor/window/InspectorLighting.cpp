// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Inspector's rows of baked lighting that reflection cannot draw (docs/specs/S105-baked-dynamic-lighting.md
// R65, R67): a Mixed light's status line from the bake job's staleness, with Bake (a dirty bake), and a
// contributor's help box when the findings say its lightmap UV set cannot be used, with Fix (Generate
// Lightmap UVs of its model, one undo step) when the mesh comes from a model. The buttons' logic is
// lighting/LightingActions.h; both read the bake job's caches (checked at most once a second).

#include "InspectorWindow.h"

#include "EditorHost.h"
#include "Theme.h"
#include "component/MeshComponent.h"
#include "external/IconsFontAwesome6.h"
#include "lighting/BakedLightingRuntime.h"
#include "lighting/LightBakeEditor.h"
#include "lighting/LightingActions.h"
#include "util/FileUtils.h"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <string>

using namespace jasperengine;

void editor::InspectorWindow::drawLightBakeStatus(SceneProject* sceneProject, Entity entity){
    // the staleness is the edited scene's: in Play the light may stand anywhere, and the runtime's
    // guards (R35) say whether it left its baked place
    if (sceneProject->playState != ScenePlayState::STOPPED){
        const BakedLightingRuntime* runtime = sceneProject->scene->findBakedLightingRuntime();
        if (runtime && runtime->isLightDemoted(entity)){
            propertyHeader("");
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(Theme::Colors::WarningText, "Drawing as a realtime light: moved from its baked position");
            ImGui::PopTextWrapPos();
        }
        return;
    }
    LightBakeEditor& bakes = LightBakeEditor::get();
    const LightBakeStaleness* staleness = bakes.staleness(project, sceneProject->id);
    const LightBakeLightStatus* status = staleness ? staleness->find(entity) : nullptr;
    const LightBakeState state = status ? status->state : LightBakeState::NOT_BAKED;
    const bool running = bakes.isRunning(sceneProject->id);

    propertyHeader("");
    const ImVec4 color = running || state == LightBakeState::BAKED ? ImGui::GetStyleColorVec4(ImGuiCol_Text)
                       : state == LightBakeState::OVERFLOWED ? Theme::Colors::ErrorText : Theme::Colors::WarningText;
    const float buttonWidth = ImGui::CalcTextSize("Bake").x + ImGui::GetStyle().FramePadding.x * 2.0f;
    const float textRight = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - buttonWidth - ImGui::GetStyle().ItemSpacing.x;
    ImGui::AlignTextToFramePadding();
    ImGui::PushTextWrapPos(textRight);
    ImGui::TextColored(color, "%s", running ? "Baking..." : lightingui::lightStatusText(status).c_str());
    ImGui::PopTextWrapPos();
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), textRight + ImGui::GetStyle().ItemSpacing.x));
    ImGui::BeginDisabled(running);
    if (ImGui::Button("Bake##light_bake")) lightingui::startBake(project, sceneProject->id, LightBakeRunMode::DIRTY);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Generate Lighting: bake this scene's stale and new Mixed lights (Window > Rendering > Lighting)");
}

void editor::InspectorWindow::drawBakedReflectionProbeStatus(SceneProject* sceneProject, Entity entity){
    if (sceneProject->playState != ScenePlayState::STOPPED) return;
    LightBakeEditor& bakes = LightBakeEditor::get();
    const LightBakeStaleness* staleness = bakes.staleness(project, sceneProject->id);
    const LightBakeReflectionStatus* status = staleness ? staleness->findReflectionProbe(entity) : nullptr;
    const bool running = bakes.isRunning(sceneProject->id);
    std::string text = "Not baked";
    if (status && status->reasons == 0){
        text = "Baked";
    }else if (status && !(status->reasons & REFLECTION_STALE_NOT_BAKED)){
        char moved[64];
        std::snprintf(moved, sizeof(moved), "moved %.2f m", status->movedBy);
        text = std::string("Needs a bake: ") + ((status->reasons & REFLECTION_STALE_PROBE_MOVED) ? std::string(moved)
                                                : std::string(reflectionStaleReasonNames(status->reasons).front()));
    }
    propertyHeader("");
    const ImVec4 color = running || (status && status->reasons == 0) ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : Theme::Colors::WarningText;
    const float buttonWidth = ImGui::CalcTextSize("Bake").x + ImGui::GetStyle().FramePadding.x * 2.0f;
    const float textRight = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - buttonWidth - ImGui::GetStyle().ItemSpacing.x;
    ImGui::AlignTextToFramePadding();
    ImGui::PushTextWrapPos(textRight);
    ImGui::TextColored(color, "%s", running ? "Baking..." : text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), textRight + ImGui::GetStyle().ItemSpacing.x));
    ImGui::BeginDisabled(running);
    if (ImGui::Button("Bake##reflection_bake")) lightingui::startReflectionBake(project, sceneProject->id);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Bake Reflection Probes: capture this scene's Baked probes from the static scene (Window > Rendering > Lighting)");
}

void editor::InspectorWindow::drawMeshLightmapHelp(SceneProject* sceneProject, Entity entity){
    const MeshComponent* mesh = sceneProject->scene->findComponent<MeshComponent>(entity);
    if (!mesh || !mesh->contributeBakedLighting || !mesh->receiveShadows) return;
    const std::vector<LightBakeFinding>* findings = LightBakeEditor::get().findings(project, sceneProject->id);
    const LightBakeFinding* uv = nullptr;
    for (size_t i = 0; findings && i < findings->size() && !uv; i++){
        const LightBakeFinding& finding = (*findings)[i];
        if (finding.entity == entity && (finding.code == "mesh_missing_lightmap_uv" || finding.code == "mesh_uv_overlap")) uv = &finding;
    }
    if (!uv) return;
    const bool missing = uv->code == "mesh_missing_lightmap_uv";
    const std::string model = lightingui::lightmapUvModel(project, sceneProject->id, entity);
    const std::string problem = missing ? "This mesh has no lightmap UV set"
                              : uv->details.value("problem", std::string()) == "out_of_range" ? "This mesh's lightmap UV set leaves the unit square"
                                                                                               : "This mesh's lightmap UV set overlaps itself";
    const std::string text = !model.empty()
        ? problem + ": it occludes but is lit as a moving object. Generate Lightmap UVs on its model gives it a set that bakes."
        : problem + (missing ? ", and this kind of mesh cannot have one" : "") + ": it will occlude and be lit as a moving object.";

    propertyHeader("");
    ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION);
    ImGui::SameLine();
    ImGui::TextWrapped("%s", text.c_str());
    if (model.empty()) return;
    if (ImGui::Button("Fix##lightmap_uvs")){
        std::string error;
        if (!lightingui::generateLightmapUvs(project, model, &error)) editor::getEditorHost().registerAlert("Generate Lightmap UVs", error);
    }
    ImGui::SetItemTooltip("Turn on Generate Lightmap UVs of %s (one undo step; the model cooks again)",
                          FileUtils::pathFromUtf8(model).filename().string().c_str());
}
