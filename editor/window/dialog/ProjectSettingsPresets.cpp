// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Project Settings > Preset Manager (docs/specs/scene-check-presets-build-content.md R10, R25): the
// default preset of each component type, with an optional filter over the GameObject's name. Add
// Component and add_component apply the first matching row. Every change is one undo step of the
// project history (PresetManagerCmd).

#include "ProjectSettingsWindow.h"

#include "Project.h"
#include "Theme.h"
#include "command/CommandHistory.h"
#include "preset/PresetManagerCmd.h"
#include "external/IconsFontAwesome6.h"
#include "preset/Preset.h"
#include "util/UIProbe.h"

#include "imgui.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    void applyPresetManagerRows(Project* project, const std::vector<DefaultPreset>& rows, const char* step) {
        project->getProjectCommandHistory()->addCommand(new PresetManagerCmd(project, rows, step));
    }

    DefaultPreset presetManagerRow(Project* project, const std::string& path, ComponentType type) {
        DefaultPreset row;
        row.component = presets::componentKey(type);
        row.path = path;
        row.guid = project->getAssetDatabase().getAssetGuid(path).str();
        return row;
    }

}

void ProjectSettingsWindow::drawPresetManagerSettings() {
    Project* project = m_project;
    ImGui::TextWrapped("Default presets: Add Component (the Inspector and add_component) applies the first row of the component's type "
                       "whose filter matches the GameObject's name. Save presets from a component's Presets button.");
    ImGui::Spacing();
    std::vector<DefaultPreset> rows = project->getPresetManager();
    const std::vector<std::pair<std::string, ComponentType>> all = presets::listAll(project);
    const bool playing = project->isAnyScenePlaying();
    ImGui::BeginDisabled(playing);
    int removeRow = -1, upRow = -1;
    if (ImGui::BeginTable("##PresetManagerRows", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable)) {
        ImGui::TableSetupColumn("Component", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Preset", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Filter", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, Theme::dpi(56.0f));
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < rows.size(); i++) {
            DefaultPreset& row = rows[i];
            ImGui::PushID((int)i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ComponentType type;
            const bool known = presets::componentFromName(row.component, type);
            ImGui::TextUnformatted(known ? presets::componentLabel(type).c_str() : row.component.c_str());
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##preset", row.path.c_str())) {
                for (const auto& [path, presetType] : all) {
                    if (!known || presetType != type) continue;
                    if (ImGui::Selectable(path.c_str(), path == row.path) && path != row.path) {
                        std::vector<DefaultPreset> next = rows;
                        next[i] = presetManagerRow(project, path, type);
                        next[i].filter = row.filter;
                        applyPresetManagerRows(project, next, "Change Default Preset");
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::TableNextColumn();
            char buffer[128];
            std::snprintf(buffer, sizeof(buffer), "%s", row.filter.c_str());
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##filter", "all GameObjects", buffer, sizeof(buffer));
            ImGui::SetItemTooltip("A name glob (* any run, ? one character), case-insensitive: only GameObjects whose name matches get this preset");
            if (ImGui::IsItemDeactivatedAfterEdit() && row.filter != buffer) {
                std::vector<DefaultPreset> next = rows;
                next[i].filter = buffer;
                applyPresetManagerRows(project, next, "Change Default Preset Filter");
            }
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(i == 0);
            if (ImGui::SmallButton(ICON_FA_ARROW_UP)) upRow = (int)i;
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("Earlier rows win when several match");
            ImGui::SameLine();
            if (ImGui::SmallButton(ICON_FA_XMARK)) removeRow = (int)i;
            ImGui::SetItemTooltip("Remove this default");
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (removeRow >= 0) {
        rows.erase(rows.begin() + removeRow);
        applyPresetManagerRows(project, rows, "Remove Default Preset");
    } else if (upRow > 0) {
        std::swap(rows[(size_t)upRow], rows[(size_t)upRow - 1]);
        applyPresetManagerRows(project, rows, "Reorder Default Presets");
    }
    if (rows.empty()) ImGui::TextDisabled("No default presets.");

    ImGui::BeginDisabled(all.empty());
    if (ImGui::Button(ICON_FA_PLUS " Add Default Preset")) ImGui::OpenPopup("##AddDefaultPreset");
    if (UIProbe::enabled()) UIProbe::item("presetManager.add");
    ImGui::EndDisabled();
    if (all.empty()) ImGui::SetItemTooltip("Save a preset first: a component's Presets button > Save Current To...");
    if (ImGui::BeginPopup("##AddDefaultPreset")) {
        for (const auto& [path, type] : all) {
            const std::string label = presets::componentLabel(type) + "  " + path;
            if (ImGui::Selectable(label.c_str())) {
                std::vector<DefaultPreset> next = rows;
                next.push_back(presetManagerRow(project, path, type));
                applyPresetManagerRows(project, next, "Add Default Preset");
            }
        }
        ImGui::EndPopup();
    }
    ImGui::EndDisabled();
    if (playing) ImGui::TextDisabled("Stop Play to change the defaults.");
}
