// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Presets in the Inspector (docs/specs/scene-check-presets-build-content.md R24): the Presets
// button of every component header (the project's presets of that component, a click applies one
// as one undo step; Save Current To...; Add to Default), and the Inspector of a .preset asset (its
// component, an Include box per property, Apply To, Update From, Set as Default).

#include "InspectorWindow.h"

#include "Project.h"
#include "Theme.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "preset/PresetManagerCmd.h"
#include "external/IconsFontAwesome6.h"
#include "mcp/McpRefs.h"
#include "preset/Preset.h"
#include "reflect/Reflect.h"
#include "util/FileUtils.h"
#include "util/UIProbe.h"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    // a Preset Manager row added for `path`, one undo step (false when it is a default already)
    bool addPresetDefault(Project* project, const std::string& path, ComponentType type) {
        std::vector<DefaultPreset> rows = project->getPresetManager();
        const std::string key = presets::componentKey(type);
        for (const DefaultPreset& row : rows) {
            if (row.component == key && row.path == path && row.filter.empty()) return false;
        }
        DefaultPreset row;
        row.component = key;
        row.path = path;
        row.guid = project->getAssetDatabase().getAssetGuid(path).str();
        rows.push_back(row);
        return project->getProjectCommandHistory()->addCommand(new PresetManagerCmd(project, rows, "Add Default Preset"));
    }

    // the preset a file holds, read again only when the file changes (the Inspector draws every frame)
    bool presetCached(Project* project, const std::string& path, Preset& out, std::string& error) {
        struct Entry {
            uintmax_t size = 0;
            int64_t time = 0;
            bool ok = false;
            Preset preset;
            std::string error;
        };
        static std::map<std::string, Entry> cache;
        const fs::path file = project->getProjectPath() / FileUtils::pathFromUtf8(path);
        std::error_code ec;
        const uintmax_t size = fs::file_size(file, ec);
        const int64_t time = ec ? 0 : (int64_t)fs::last_write_time(file, ec).time_since_epoch().count();
        auto it = cache.find(path);
        if (it == cache.end() || it->second.size != size || it->second.time != time) {
            Entry entry;
            entry.size = size;
            entry.time = time;
            entry.ok = presets::read(project, path, entry.preset, entry.error);
            it = cache.insert_or_assign(path, std::move(entry)).first;
        }
        out = it->second.preset;
        error = it->second.error;
        return it->second.ok;
    }

    bool presetNumber(const YAML::Node& node, double& out) {
        if (!node || !node.IsScalar()) return false;
        const std::string text = node.Scalar();
        char* end = nullptr;
        out = std::strtod(text.c_str(), &end);
        return !text.empty() && end && *end == '\0';
    }

    // an editor for one value of a preset: true with `out` when an edit is committed (a box at
    // once, typed values when the field is left)
    bool presetValueEditor(const std::string& id, const YAML::Node& value, YAML::Node& out) {
        struct Buffer {
            double numbers[4] = {0, 0, 0, 0};
            char text[256] = {};
        };
        static std::map<std::string, Buffer> buffers;
        static std::string active;
        Buffer& buffer = buffers[id];
        const bool editing = active == id;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (value && value.IsScalar() && (value.Scalar() == "true" || value.Scalar() == "false")) {
            bool on = value.Scalar() == "true";
            if (ImGui::Checkbox(("##" + id).c_str(), &on)) {
                out = YAML::Node(on);
                return true;
            }
            return false;
        }
        double number = 0.0;
        if (presetNumber(value, number)) {
            if (!editing) buffer.numbers[0] = number;
            ImGui::InputDouble(("##" + id).c_str(), &buffer.numbers[0], 0.0, 0.0, "%.4g");
        } else if (value && value.IsSequence() && value.size() >= 2 && value.size() <= 4 &&
                   std::all_of(value.begin(), value.end(), [](const YAML::Node& item) { double v; return presetNumber(item, v); })) {
            float floats[4] = {0, 0, 0, 0};
            if (!editing) {
                for (size_t i = 0; i < value.size(); i++) presetNumber(value[i], buffer.numbers[i]);
            }
            for (size_t i = 0; i < value.size(); i++) floats[i] = (float)buffer.numbers[i];
            const int count = (int)value.size();
            const bool changed = count == 2 ? ImGui::InputFloat2(("##" + id).c_str(), floats) : count == 3 ? ImGui::InputFloat3(("##" + id).c_str(), floats)
                                                                                                         : ImGui::InputFloat4(("##" + id).c_str(), floats);
            if (changed) {
                for (int i = 0; i < count; i++) buffer.numbers[i] = floats[i];
            }
        } else if (!value || value.IsScalar()) {
            if (!editing) std::snprintf(buffer.text, sizeof(buffer.text), "%s", value ? value.Scalar().c_str() : "");
            ImGui::InputText(("##" + id).c_str(), buffer.text, sizeof(buffer.text));
        } else {
            std::string shown = YAML::Dump(value);
            std::replace(shown.begin(), shown.end(), '\n', ' ');
            if (shown.size() > 60) shown = shown.substr(0, 57) + "...";
            ImGui::TextDisabled("%s", shown.c_str());
            ImGui::SetItemTooltip("Edit it on a GameObject, then Update From...");
            return false;
        }
        if (ImGui::IsItemActive()) active = id;
        else if (active == id) active.clear();
        if (!ImGui::IsItemDeactivatedAfterEdit()) return false;
        if (presetNumber(value, number)) {
            out = YAML::Node(buffer.numbers[0]);
        } else if (value && value.IsSequence()) {
            out = YAML::Node(YAML::NodeType::Sequence);
            for (size_t i = 0; i < value.size(); i++) out.push_back(buffer.numbers[i]);
            out.SetStyle(YAML::EmitterStyle::Flow);
        } else {
            out = YAML::Node(std::string(buffer.text));
        }
        return true;
    }

    // the scene's GameObjects with a component of `type`, in the scene's order
    std::vector<Entity> presetTargets(SceneProject* sceneProject, ComponentType type) {
        std::vector<Entity> out;
        if (!sceneProject || !sceneProject->scene) return out;
        for (Entity entity : sceneProject->entities) {
            if (!sceneProject->scene->isEntityCreated(entity)) continue;
            const std::vector<ComponentType> has = Catalog::findComponents(sceneProject->scene, entity);
            if (std::find(has.begin(), has.end(), type) != has.end()) out.push_back(entity);
        }
        return out;
    }

}

void editor::InspectorWindow::drawComponentPresetsPopup(const char* popupId, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                                        ComponentType cpType, bool readOnly) {
    if (!ImGui::BeginPopup(popupId)) return;
    const std::string label = presets::componentLabel(cpType);
    ImGui::TextDisabled("%s Presets", label.c_str());
    ImGui::Separator();
    const bool playing = project->isAnyScenePlaying();
    const std::vector<std::string> found = presets::list(project, cpType);
    if (found.empty()) ImGui::TextDisabled("None yet: save the current values below.");
    for (const std::string& path : found) {
        ImGui::PushID(path.c_str());
        ImGui::BeginDisabled(readOnly || playing || entities.empty());
        if (ImGui::Selectable(FileUtils::pathToUtf8(FileUtils::pathFromUtf8(path).stem()).c_str(), false, ImGuiSelectableFlags_DontClosePopups,
                              ImVec2(ImGui::GetFontSize() * 14.0f, 0.0f))) {
            Preset preset;
            std::string error;
            Command* command = presets::read(project, path, preset, error) ?
                presets::buildApply(project, sceneProject->id, entities, preset, path, {}, error) : nullptr;
            if (command && CommandHandle::get(sceneProject->id)->addCommandNoMerge(command)) {
                presetNotice.clear();
                ImGui::CloseCurrentPopup();
            } else {
                presetNotice = error.empty() ? "The preset did not apply." : error;
            }
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s: apply its values (one undo step)", path.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton(ICON_FA_STAR "##default")) addPresetDefault(project, path, cpType);
        ImGui::SetItemTooltip("Add to Default: Add Component applies it (Project Settings > Preset Manager)");
        ImGui::PopID();
    }
    ImGui::Separator();
    if (presetSaveName[0] == '\0') std::snprintf(presetSaveName, sizeof(presetSaveName), "%s", label.c_str());
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0f);
    ImGui::InputText("##preset_name", presetSaveName, sizeof(presetSaveName));
    ImGui::SameLine();
    ImGui::BeginDisabled(entities.empty() || presetSaveName[0] == '\0');
    if (ImGui::Button("Save Current To...")) {
        Preset preset;
        std::string error, saved;
        const std::string path = std::string("Presets/") + presetSaveName + presets::EXTENSION;
        if (presets::fromComponent(project, sceneProject->id, entities.front(), cpType, {}, preset, error) &&
            presets::save(project, path, preset, error, &saved)) {
            presetNotice = "Saved " + saved;
        } else {
            presetNotice = error;
        }
    }
    if (UIProbe::enabled()) UIProbe::item("presets.save");
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Saves this %s's values as Presets/<name>.preset (one undo step); references to GameObjects are left out", label.c_str());
    if (!presetNotice.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 24.0f);
        ImGui::TextColored(Theme::Colors::SubtleText, "%s", presetNotice.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::EndPopup();
}

void editor::InspectorWindow::drawPresetAsset(const fs::path& asset) {
    drawAssetHeader(ICON_FA_SLIDERS, asset, "Preset");
    const std::string path = FileUtils::pathToGenericUtf8(project->normalizeToProjectRelative(asset));
    Preset preset;
    std::string error;
    if (!presetCached(project, path, preset, error)) {
        ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION);
        ImGui::SameLine();
        ImGui::TextWrapped("It does not read as a preset: %s. Fix the file or delete it.", error.c_str());
        return;
    }
    const std::string label = presets::componentLabel(preset.type);
    const bool playing = project->isAnyScenePlaying();
    ImGui::Text("Component: %s", label.c_str());
    ImGui::TextDisabled("Excluded properties keep each target's own value when the preset applies.");
    ImGui::Spacing();

    // Include and the value per property: each change one undo step rewriting the file
    ImGui::BeginDisabled(playing);
    if (ImGui::BeginTable("##preset_properties", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("Include", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4.0f);
        ImGui::TableSetupColumn("Property", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableHeadersRow();
        const reflect::ComponentDesc* desc = reflect::find(preset.type);
        for (size_t i = 0; desc && i < desc->body.fields.size(); i++) {
            const reflect::FieldDesc& field = desc->body.fields[i];
            ImGui::PushID((int)i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const auto at = std::find(preset.excluded.begin(), preset.excluded.end(), field.name);
            bool included = at == preset.excluded.end();
            if (ImGui::Checkbox("##include", &included)) {
                Preset edited = preset;
                if (included) edited.excluded.erase(std::find(edited.excluded.begin(), edited.excluded.end(), field.name));
                else edited.excluded.push_back(field.name);
                std::string why;
                if (!presets::save(project, path, edited, why, nullptr, std::string(included ? "Include " : "Exclude ") + field.name + " in Preset")) presetNotice = why;
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(field.label ? field.label : field.name);
            ImGui::TableNextColumn();
            const YAML::Node value = YAML::Clone(preset.values[field.yamlKey]);
            YAML::Node changed;
            if (presetValueEditor(path + "#" + field.yamlKey, value, changed)) {
                Preset edited = preset;
                edited.values = YAML::Clone(preset.values);
                edited.values[field.yamlKey] = changed;
                std::string why;
                if (!presets::save(project, path, edited, why, nullptr, std::string("Edit ") + field.name + " in Preset")) presetNotice = why;
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::EndDisabled();
    ImGui::Spacing();

    SceneProject* sceneProject = project->getSelectedScene();
    const std::vector<Entity> targets = presetTargets(sceneProject, preset.type);
    ImGui::BeginDisabled(playing || targets.empty());
    if (ImGui::Button("Apply To...")) ImGui::OpenPopup("##preset_apply_to");
    ImGui::SameLine();
    if (ImGui::Button("Update From...")) ImGui::OpenPopup("##preset_update_from");
    ImGui::EndDisabled();
    if (targets.empty()) ImGui::SetItemTooltip("The open scene has no GameObject with a %s", label.c_str());
    ImGui::SameLine();
    if (ImGui::Button("Set as Default")) addPresetDefault(project, path, preset.type);
    ImGui::SetItemTooltip("Add Component applies it to a new %s (Project Settings > Preset Manager)", label.c_str());

    if (ImGui::BeginPopup("##preset_apply_to")) {
        for (Entity entity : targets) {
            if (ImGui::Selectable(mcp::McpRefs::entityPath(sceneProject, entity).c_str())) {
                Command* command = presets::buildApply(project, sceneProject->id, {entity}, preset, path, {}, error);
                if (!command || !CommandHandle::get(sceneProject->id)->addCommandNoMerge(command)) presetNotice = error;
            }
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##preset_update_from")) {
        for (Entity entity : targets) {
            if (ImGui::Selectable(mcp::McpRefs::entityPath(sceneProject, entity).c_str())) {
                Preset updated;
                if (presets::fromComponent(project, sceneProject->id, entity, preset.type, preset.excluded, updated, error)) {
                    updated.unknown = preset.unknown;
                    if (!presets::save(project, path, updated, error, nullptr, "Update Preset From " + sceneProject->scene->getEntityName(entity)))
                        presetNotice = error;
                } else {
                    presetNotice = error;
                }
            }
        }
        ImGui::EndPopup();
    }
    if (!presetNotice.empty()) ImGui::TextColored(Theme::Colors::SubtleText, "%s", presetNotice.c_str());
}
