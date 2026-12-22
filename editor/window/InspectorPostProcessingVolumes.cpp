// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Inspector's Post-processing Volume parts (docs/specs/scene-rendering-controls.md R9, R10):
// - the volume: Mode, Size and Blend Distance (Box, Sphere), Priority, Weight, then the Profile
//   row (the asset field with its menu: None, the presets and Looks, the project's .postprofile
//   files; a .postprofile dropped on it), Used by N, New, Clone and Unlink, each one undo step
//   (LinkPostProcessingProfileCmd), disabled while playing; the profile's ticked fields with their
//   values and Add Field; the R3 and R6 warnings; its weight now at the camera;
// - a .postprofile picked in the Project window: name, description, the blendable fields grouped
//   by effect with an override tick per row and All / None per group, the base-only fields it
//   ticks with their warning, and who uses it. Every edit is one project undo step (a drag
//   merged, PostProcessingProfileAssetCmd).

#include "InspectorWindow.h"
#include "util/TextFit.h"
#include "widget/ColorField.h"
#include "widget/ColorPickerWindow.h"

#include "Catalog.h"
#include "EditorHost.h"
#include "Out.h"
#include "PostProcessingPresets.h"
#include "PostProcessingProfileAssets.h"
#include "Project.h"
#include "Scene.h"
#include "Theme.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/LinkPostProcessingProfileCmd.h"
#include "command/type/PostProcessingProfileAssetCmd.h"
#include "component/PostProcessingVolumeComponent.h"
#include "external/IconsFontAwesome6.h"
#include "reflect/Enums.h"
#include "object/Camera.h"
#include "reflect/Reflect.h"
#include "render/FogResolve.h"
#include "render/PostProcessingProfile.h"
#include "render/PostProcessingResolve.h"
#include "render/SceneRender.h"
#include "util/FileUtils.h"
#include "util/UIProbe.h"
#include "util/Util.h"

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace jasperengine::editor {

    struct InspectorPostVolumeState {
        // Used by, read again every half second (it walks the open scenes and the index)
        std::string usageKey;
        int usageFrame = -1000;
        postprofiles::PostProfileUsers usage;

        // the Profile menu's project profiles, read as it opens
        std::vector<postprofiles::ProjectPostProfile> menuProfiles;

        // the .postprofile inspector's text fields, refreshed while not edited
        std::string assetKey;
        char nameBuffer[256] = {};
        char descriptionBuffer[2048] = {};
        bool nameActive = false;
        bool descriptionActive = false;
    };

}

// file-local, in a namespace of its own: a unity build merges the editor's sources
namespace jasperengine::editor::inspectorpost {
namespace {

    struct PostValueEdit {
        bool begin = false;     // a colour window opened on it
        bool changed = false;
        bool commit = false;    // the edit is complete (one step)
    };

    // "vignetteIntensity" -> "Vignette Intensity"
    std::string postFieldLabel(size_t index) {
        const std::string name = PostFields::name(index);
        std::string label;
        for (size_t i = 0; i < name.size(); i++) {
            const char c = name[i];
            if (i == 0) {
                label += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            } else if (std::isupper(static_cast<unsigned char>(c))) {
                label += ' ';
                label += c;
            } else {
                label += c;
            }
        }
        return label;
    }

    const char* postFieldHelp(size_t index) {
        const PostProcessingSettings::Field* field = PostFields::info(index).field;
        return field && field->help ? field->help : "";
    }

    // the sRGB colour fields (vignetteColor, edgeDetectColor, bloomTint, halationTint)
    bool postIsColor(size_t index) {
        const std::string name = PostFields::name(index);
        auto endsWith = [&name](const char* tail) {
            const size_t n = std::char_traits<char>::length(tail);
            return name.size() >= n && name.compare(name.size() - n, n, tail) == 0;
        };
        return endsWith("Color") || endsWith("Tint");
    }

    std::string postDisplayName(const PostProcessingProfileData& data, const std::string& path) {
        if (!data.name.empty()) return data.name;
        return std::filesystem::path(FileUtils::pathFromUtf8(path)).stem().string();
    }

    // the assets-relative path of the file a reference names (by GUID first, as the editor
    // resolves references; else its path)
    std::string postRefAssetPath(Project* project, const AssetRef& ref) {
        if (!ref.guid.isNull() && project->getAssetDatabase().isOpen()) {
            const std::string hint = project->assetHintToProjectPath(ref.path, AssetPathBase::Assets);
            const AssetDatabase::Resolution found = project->getAssetDatabase().resolve(ref.guid, hint, AssetType::Unknown, true);
            if (found.found()) return PostProcessingProfileLibrary::normalizeKey(project->projectPathToAssetHint(found.path, AssetPathBase::Assets));
        }
        return PostProcessingProfileLibrary::normalizeKey(ref.path);
    }

    postprofiles::PostProfileUsers postReadUsage(Project* project, const std::string& assetPath) {
        postprofiles::PostProfileUsers usage = postprofiles::profileUsers(*project, assetPath);
        // until the index is ready, only the open scenes count: the row says "in open scenes"
        if (!usage.indexReady) usage.closedFiles.clear();
        return usage;
    }

    std::string postUsageText(const postprofiles::PostProfileUsers& usage) {
        std::string text = "Used by " + std::to_string(usage.count());
        if (!usage.indexReady) text += " in open scenes";
        return text;
    }

    void postUsageTooltip(Project* project, const postprofiles::PostProfileUsers& usage) {
        if (!ImGui::BeginItemTooltip()) return;
        if (usage.count() == 0) ImGui::TextUnformatted("Nothing uses this profile yet.");
        for (const postprofiles::PostProfileUser& user : usage.open) {
            SceneProject* sceneProject = project->getScene(user.sceneId);
            const std::string name = sceneProject && sceneProject->scene ? sceneProject->scene->getEntityName(user.entity) : std::string("?");
            ImGui::Text("Post-processing Volume  %s / %s", user.sceneName.c_str(), name.c_str());
        }
        for (const std::string& file : usage.closedFiles) ImGui::Text("%s (not open)", file.c_str());
        textfit::wrappedDisabled("Editing the profile changes every one of them.");
        ImGui::EndTooltip();
    }

    // the next button on this line when it fits, else on the next (a narrow Inspector)
    void postSameLineIfFits(const char* label) {
        const float width = ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        ImGui::SameLine();
        if (ImGui::GetContentRegionAvail().x < width) ImGui::NewLine();
    }

    // the value widget of a blendable field, editing `values` (within the field's range)
    PostValueEdit postValueWidget(size_t index, PostProcessingSettings& values) {
        PostValueEdit edit;
        const PostProcessingSettings::Field* field = PostFields::info(index).field;
        if (!field) return edit;
        const float width = std::max(ImGui::GetFrameHeight(), std::min(ImGui::CalcItemWidth(), ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("(?)").x -
                                                                                               ImGui::GetStyle().ItemSpacing.x * 2.0f));
        const std::string id = std::string("##post_profile_value_") + field->name;
        void* ref = field->ref(values);
        const float range = field->maxValue - field->minValue;
        const float step = range > 0.0f ? std::max(range / 200.0f, 0.001f) : 0.01f;
        if (field->type == PostProcessingSettings::FieldType::Float) {
            float& v = *static_cast<float*>(ref);
            ImGui::SetNextItemWidth(width);
            if (ImGui::DragFloat(id.c_str(), &v, step, field->minValue, field->maxValue, "%.3f", ImGuiSliderFlags_AlwaysClamp)) {
                v = std::clamp(v, field->minValue, field->maxValue);
                edit.changed = true;
            }
            edit.commit = ImGui::IsItemDeactivatedAfterEdit();
        } else if (field->type == PostProcessingSettings::FieldType::Vector3) {
            Vector3& v = *static_cast<Vector3*>(ref);
            if (postIsColor(index)) {
                ui::ColorFieldOptions options;
                options.alpha = false;
                options.linearStorage = false;
                options.label = field->name;
                options.width = width;
                const ui::EditPhase phase = ui::colorField(id.c_str(), v, options);
                edit.begin = phase == ui::EditPhase::Begin;
                edit.changed = phase == ui::EditPhase::Changing || phase == ui::EditPhase::Applied;
                edit.commit = phase == ui::EditPhase::Applied;
            } else {
                float f[3] = {v.x, v.y, v.z};
                ImGui::SetNextItemWidth(width);
                if (ImGui::DragFloat3(id.c_str(), f, step, field->minValue, field->maxValue, "%.3f", ImGuiSliderFlags_AlwaysClamp)) {
                    v = Vector3(std::clamp(f[0], field->minValue, field->maxValue), std::clamp(f[1], field->minValue, field->maxValue),
                                std::clamp(f[2], field->minValue, field->maxValue));
                    edit.changed = true;
                }
                edit.commit = ImGui::IsItemDeactivatedAfterEdit();
            }
        }
        return edit;
    }

    void postWarningLine(const std::string& message) {
        ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION);
        ImGui::SameLine();
        ImGui::TextWrapped("%s", message.c_str());
    }

}
}

editor::InspectorPostVolumeState& editor::InspectorWindow::postVolumeState() {
    if (!postState) postState = std::make_shared<InspectorPostVolumeState>();
    return *postState;
}

// ---- the volume (R9)

void editor::InspectorWindow::drawPostProcessingVolumeComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities) {
    InspectorPostVolumeState& state = postVolumeState();
    Scene* scene = sceneProject->scene;
    const PostProcessingVolumeComponent& volume = scene->getComponent<PostProcessingVolumeComponent>(entities[0]);
    const reflect::ComponentDesc* desc = reflect::find(cpType);
    auto help = [desc](const char* id) {
        const reflect::FieldDesc* field = desc ? reflect::findField(*desc, id) : nullptr;
        return field ? reflect::tooltip(*field) : std::string();
    };
    static std::vector<EnumEntry>& shapes = *enumEntries(reflect::enums::kPostProcessingVolumeShape);

    const float labelSize = getLabelSize("Blend Distance");
    RowSettings settingsShape;
    settingsShape.enumEntries = &shapes;
    settingsShape.help = help("shape");
    RowSettings settingsSize;
    settingsSize.help = help("size");
    settingsSize.unit = NumericUnit::Meters;
    RowSettings settingsBlend;
    settingsBlend.secondColSize = 6 * ImGui::GetFontSize();
    settingsBlend.help = help("blendDistance");
    settingsBlend.unit = NumericUnit::Meters;
    RowSettings settingsPriority;
    settingsPriority.secondColSize = 6 * ImGui::GetFontSize();
    settingsPriority.help = help("priority");
    RowSettings settingsWeight;
    settingsWeight.secondColSize = 6 * ImGui::GetFontSize();
    settingsWeight.stepSize = 0.01f;
    settingsWeight.help = help("weight");

    // Size and Blend Distance mean nothing while every selected volume is Global
    bool anyShape = false;
    for (Entity entity : entities)
        if (scene->getComponent<PostProcessingVolumeComponent>(entity).shape != PostProcessingVolumeShape::GLOBAL) anyShape = true;

    beginTable(cpType, labelSize);
    propertyRow(RowPropertyType::Enum, cpType, "shape", "Mode", sceneProject, entities, settingsShape);
    if (anyShape) {
        propertyRow(RowPropertyType::Vector3, cpType, "size", "Size", sceneProject, entities, settingsSize);
        propertyRow(RowPropertyType::FloatPositive, cpType, "blendDistance", "Blend Distance", sceneProject, entities, settingsBlend);
    }
    propertyRow(RowPropertyType::Int, cpType, "priority", "Priority", sceneProject, entities, settingsPriority);
    propertyRow(RowPropertyType::Float_0_1, cpType, "weight", "Weight", sceneProject, entities, settingsWeight);
    endTable();

    drawPostProcessingProfileRow(cpType, sceneProject, entities);

    // the volume's look is its profile's ticked fields: their values, then Add Field
    bool same = true;
    for (Entity entity : entities) {
        const AssetRef& other = scene->getComponent<PostProcessingVolumeComponent>(entity).profile;
        if (other.path != volume.profile.path || other.guid != volume.profile.guid) same = false;
    }
    const std::string key = same && volume.profile.isSet() ? inspectorpost::postRefAssetPath(project, volume.profile) : std::string();
    const std::shared_ptr<const PostProcessingProfileData> profile = key.empty() ? nullptr : PostProcessingProfileLibrary::get(key);
    const bool editable = sceneProject->playState == ScenePlayState::STOPPED;
    CommandHistory* history = CommandHandle::get(sceneProject->id);
    if (profile) {
        PostProcessingProfileData data = *profile;
        std::vector<size_t> unset;
        beginTable(cpType, labelSize, "volume_profile_fields");
        for (size_t i = 0; i < PostFields::count(); i++) {
            if (!PostFields::isBlendable(i)) continue;
            if (!data.isSet(i)) {
                unset.push_back(i);
                continue;
            }
            const std::string label = inspectorpost::postFieldLabel(i);
            bool untick = false;
            propertyLabelPrefix = [&]() {
                bool box = true;
                ImGui::BeginDisabled(!editable);
                if (ImGui::Checkbox((std::string("##volume_set_") + PostFields::name(i)).c_str(), &box)) untick = true;
                ImGui::EndDisabled();
                ImGui::SetItemTooltip("Set by the profile. Untick to remove it: the volume stops changing it.");
            };
            propertyHeader(label);
            propertyLabelPrefix = nullptr;
            ImGui::BeginDisabled(!editable);
            PostProcessingSettings edited = data.values;
            const inspectorpost::PostValueEdit edit = inspectorpost::postValueWidget(i, edited);
            UIProbe::item(std::string("inspector.postVolume.value.") + PostFields::name(i));
            ImGui::EndDisabled();
            ImGui::SameLine();
            helpMarker(inspectorpost::postFieldHelp(i));
            if (edit.begin) ui::ColorPickerWindow::beginEdit(history, label.c_str());
            PostProcessingProfileData after = data;
            if (edit.changed) after.setFrom(edited, i);
            if (untick) after.clear(i);
            if (edit.changed || untick) {
                pushFogProfileCommand(history, PostProcessingProfileAssetCmd::edit(project, key, data, after), edit.commit || untick);
                data = after;
            } else if (edit.commit) {
                pushFogProfileCommand(history, nullptr, true);
            }
        }
        endTable();
        if (data.set.none()) ImGui::TextDisabled("The profile sets no field: this volume changes nothing yet.");
        ImGui::BeginDisabled(!editable || unset.empty());
        if (ImGui::Button(ICON_FA_PLUS " Add Field " ICON_FA_CARET_DOWN "##volume_add_field")) ImGui::OpenPopup("##volume_add_field_menu");
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Picks a field for the profile to set; it starts at the scene's Post-processing value.");
        UIProbe::item("inspector.postVolume.addField");
        if (ImGui::BeginPopup("##volume_add_field_menu")) {
            for (const char* group : PostFields::groups()) {
                bool header = false;
                for (size_t i : unset) {
                    if (std::string(PostFields::info(i).group) != group) continue;
                    if (!header) {
                        ImGui::SeparatorText(group);
                        header = true;
                    }
                    if (ImGui::MenuItem((inspectorpost::postFieldLabel(i) + "##add_" + PostFields::name(i)).c_str())) {
                        PostProcessingProfileData after = data;
                        after.setFrom(scene->getPostProcessing(), i);
                        if (Command* command = PostProcessingProfileAssetCmd::edit(project, key, data, after)) history->addCommandNoMerge(command);
                    }
                    ImGui::SetItemTooltip("%s", inspectorpost::postFieldHelp(i));
                }
            }
            ImGui::EndPopup();
        }
        // R3 and R6: what the volume holds that cannot show
        for (const std::string& warning : PostProcessingScene::profileWarnings(scene, data)) {
            inspectorpost::postWarningLine(warning);
            UIProbe::item("inspector.postVolume.warning");
        }
    } else if (!volume.profile.isSet()) {
        textfit::wrappedDisabled("No profile: this volume has no effect. Pick one, or New makes an empty one.");
    }

    // its weight at the camera now (R9): the Scene view's at edit time, the game camera in Play,
    // from the resolve the renderer drew that view with (at the camera's place until it draws)
    if (entities.size() == 1) {
        const bool stopped = sceneProject->playState == ScenePlayState::STOPPED;
        Camera* viewCamera = stopped && sceneProject->sceneRender ? sceneProject->sceneRender->getCamera() : nullptr;
        const Entity camera = viewCamera ? viewCamera->getEntity() : scene->getCamera();
        const float weight = PostProcessingScene::drawnWeight(scene, entities[0], camera);
        char text[96];
        // (### keeps one id while the value changes: find_ui_item finds it scrolled away too)
        std::snprintf(text, sizeof(text), "Weight now %.2f at the %s###volume_weight_now", weight, stopped ? "Scene view camera" : "game camera");
        ImGui::Selectable(text, false, ImGuiSelectableFlags_Disabled);
        ImGui::SetItemTooltip("What this volume blends with at the camera drawing %s now (0 outside its blend distance).",
                              stopped ? "the Scene view" : "the game");
        UIProbe::item("inspector.postVolume.weightNow");
    }
    (void)state;
}

// ---- the Profile row (R9)

void editor::InspectorWindow::drawPostProcessingProfileRow(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities) {
    InspectorPostVolumeState& state = postVolumeState();
    Scene* scene = sceneProject->scene;
    AssetRef ref;
    bool mixed = false;
    for (size_t i = 0; i < entities.size(); i++) {
        const AssetRef& own = scene->getComponent<PostProcessingVolumeComponent>(entities[i]).profile;
        if (i == 0) ref = own;
        else if (own.path != ref.path || own.guid != ref.guid) mixed = true;
    }
    const std::string key = ref.isSet() ? inspectorpost::postRefAssetPath(project, ref) : std::string();
    const std::shared_ptr<const PostProcessingProfileData> profile = key.empty() ? nullptr : PostProcessingProfileLibrary::get(key);
    const bool missing = ref.isSet() && !profile;
    const bool stopped = sceneProject->playState == ScenePlayState::STOPPED;
    CommandHistory* history = CommandHandle::get(sceneProject->id);

    auto submit = [&](Command* command, const std::string& error) {
        if (command) history->addCommand(command);
        else if (!error.empty()) Out::warning("%s", error.c_str());
    };
    auto link = [&](const std::string& name) {
        std::string error;
        submit(LinkPostProcessingProfileCmd::link(project, sceneProject->id, entities, name, error), error);
    };
    auto unlink = [&]() {
        std::string error;
        submit(LinkPostProcessingProfileCmd::unlink(project, sceneProject->id, entities, error), error);
    };

    beginTable(cpType, getLabelSize("Blend Distance"), "post_profile");
    recordLayoutRow(RowPropertyType::Asset, cpType, "profile", "Profile", sceneProject, entities);
    propertyHeader("Profile");
    std::string shown;
    if (mixed) shown = "\xE2\x80\x94";
    else if (!ref.isSet()) shown = "None (no effect)";
    else if (missing) shown = "Missing: " + ref.path;
    else shown = inspectorpost::postDisplayName(*profile, key);
    std::string usedBy;
    if (profile && !mixed) {
        if (state.usageKey != key || ImGui::GetFrameCount() - state.usageFrame > 30) {
            state.usage = inspectorpost::postReadUsage(project, key);
            state.usageKey = key;
            state.usageFrame = ImGui::GetFrameCount();
        }
        usedBy = inspectorpost::postUsageText(state.usage);
    }
    ImGui::BeginDisabled(!stopped);
    if (missing) ImGui::PushStyleColor(ImGuiCol_Text, Theme::Colors::ErrorText);
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    const bool open = textfit::button((std::string(ICON_FA_FILM " ") + shown + "##post_profile_field").c_str(), ImVec2(-FLT_MIN, 0.0f));
    ImGui::PopStyleVar();
    if (missing) ImGui::PopStyleColor();
    UIProbe::item("inspector.postVolume.profile");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (!stopped) ImGui::SetTooltip("Stop Play to change the profile: its file is shared by every scene that uses it.");
        else if (ref.isSet()) ImGui::SetTooltip("%s\nPick another, or drop a .postprofile here.", key.c_str());
        else ImGui::SetTooltip("Pick a profile (a preset or Look is copied into assets/PostProcessingProfiles on first use), or drop a .postprofile here.");
    }
    if (open) {
        state.menuProfiles = postprofiles::listProjectProfiles(*project);
        ImGui::OpenPopup("##post_profile_menu");
    }
    if (stopped && ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files")) {
            const std::vector<std::string> dropped = Util::getStringsFromPayload(payload);
            if (!dropped.empty() && Util::isPostProcessingProfileFile(dropped[0]) && project->isInsideAssetsPath(dropped[0]))
                link(project->normalizeToAssetsRelative(dropped[0]).generic_string());
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::EndDisabled();
    if (ImGui::BeginPopup("##post_profile_menu")) {
        if (ImGui::MenuItem("None (no effect)", nullptr, !ref.isSet() && !mixed)) unlink();
        ImGui::SeparatorText("Presets");
        for (const PostProcessingPreset* preset : listPostProcessingPresets(PostProcessingPresetFilter::BUILT_IN)) {
            if (preset->id == "none") continue;
            const std::string copy = PostProcessingProfileLibrary::normalizeKey(PostProcessingProfileIO::presetCopyPath(preset->id));
            if (ImGui::MenuItem((preset->name + "##preset_" + preset->id).c_str(), nullptr, !mixed && key == copy)) link(preset->id);
            if (!preset->description.empty()) ImGui::SetItemTooltip("%s", preset->description.c_str());
        }
        const std::vector<const PostProcessingPreset*> looks = listPostProcessingPresets(PostProcessingPresetFilter::LOOKS);
        if (!looks.empty() && ImGui::BeginMenu("Looks")) {
            for (const PostProcessingPreset* preset : looks) {
                const std::string copy = PostProcessingProfileLibrary::normalizeKey(PostProcessingProfileIO::presetCopyPath(preset->id));
                if (ImGui::MenuItem((preset->name + "##look_" + preset->id).c_str(), nullptr, !mixed && key == copy)) link(preset->id);
                if (!preset->description.empty()) ImGui::SetItemTooltip("%s", preset->description.c_str());
            }
            ImGui::EndMenu();
        }
        ImGui::SeparatorText("Project");
        if (state.menuProfiles.empty()) ImGui::TextDisabled("No .postprofile in the project yet");
        for (const postprofiles::ProjectPostProfile& entry : state.menuProfiles) {
            const std::string label = inspectorpost::postDisplayName(entry.data, entry.assetPath) + "##project_" + entry.assetPath;
            if (ImGui::MenuItem(label.c_str(), nullptr, !mixed && key == entry.assetPath)) link(entry.assetPath);
            ImGui::SetItemTooltip("%s%s%s", entry.path.c_str(), entry.data.description.empty() ? "" : "\n", entry.data.description.c_str());
        }
        ImGui::EndPopup();
    }
    endTable();

    // New, Clone, Unlink and Used by N, the whole width under the field
    ImGui::BeginDisabled(!stopped);
    if (ImGui::Button(ICON_FA_PLUS " New##post_profile_new")) {
        PostProcessingProfileData data;
        data.name = scene->getEntityName(entities[0]);
        const std::string path = PostProcessingProfileAssetCmd::freePath(*project, "PostProcessingProfiles",
                                                                         data.name.empty() ? std::string("New Post-processing Profile") : data.name);
        std::string error;
        submit(LinkPostProcessingProfileCmd::linkNew(project, sceneProject->id, entities, path, data, error), error);
    }
    ImGui::SetItemTooltip("A new empty profile for this volume (assets/PostProcessingProfiles), linked. Add Field picks what it sets.");
    inspectorpost::postSameLineIfFits(ICON_FA_CLONE " Clone");
    ImGui::BeginDisabled(!profile || mixed);
    if (ImGui::Button(ICON_FA_CLONE " Clone##post_profile_clone")) {
        PostProcessingProfileData data = *profile;
        data.name = inspectorpost::postDisplayName(*profile, key) + " Copy";
        const std::filesystem::path source = FileUtils::pathFromUtf8(key);
        const std::string folder = FileUtils::pathToGenericUtf8(source.parent_path());
        const std::string path = PostProcessingProfileAssetCmd::freePath(*project, folder, source.stem().string() + " Copy");
        std::string error;
        submit(LinkPostProcessingProfileCmd::linkNew(project, sceneProject->id, entities, path, data, error), error);
    }
    ImGui::SetItemTooltip("Links a copy of the profile, so changing it changes only what uses the copy.");
    ImGui::EndDisabled();
    inspectorpost::postSameLineIfFits(ICON_FA_LINK_SLASH " Unlink");
    ImGui::BeginDisabled(!ref.isSet() && !mixed);
    if (ImGui::Button(ICON_FA_LINK_SLASH " Unlink##post_profile_unlink")) unlink();
    ImGui::SetItemTooltip("Clears the volume's profile: the volume has no effect without one.");
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (!usedBy.empty()) {
        const float width = ImGui::CalcTextSize(usedBy.c_str()).x;
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 2.0f);
        if (ImGui::GetContentRegionAvail().x < width) ImGui::NewLine();
        ImGui::AlignTextToFramePadding();
        if (state.usage.count() > 1) ImGui::TextColored(Theme::Colors::WarningText, "%s", usedBy.c_str());
        else ImGui::TextDisabled("%s", usedBy.c_str());
        UIProbe::item("inspector.postVolume.usedBy");
        inspectorpost::postUsageTooltip(project, state.usage);
    }
    if (missing && !mixed) {
        std::string reason;
        PostProcessingProfileLibrary::isMissing(key, &reason);
        inspectorpost::postWarningLine("The profile " + key + " does not read" + (reason.empty() ? std::string() : " (" + reason + ")") +
                                       ": this volume has no effect. Pick another or Unlink.");
    }
}

// ---- a .postprofile (R10)

void editor::InspectorWindow::drawPostProcessingProfileAsset(const std::filesystem::path& asset) {
    InspectorPostVolumeState& state = postVolumeState();
    drawAssetHeader(ICON_FA_FILM, asset, "Post-processing Profile");
    if (!project->isInsideAssetsPath(asset)) {
        ImGui::TextWrapped("Only a profile inside the assets folder can be used by a Post-processing Volume.");
        return;
    }
    const std::string key = PostProcessingProfileLibrary::normalizeKey(project->normalizeToAssetsRelative(asset).generic_string());
    const std::shared_ptr<const PostProcessingProfileData> loaded = PostProcessingProfileLibrary::get(key);
    if (!loaded) {
        std::string reason;
        PostProcessingProfileLibrary::isMissing(key, &reason);
        inspectorpost::postWarningLine("It does not read as a post-processing profile" + (reason.empty() ? std::string() : " (" + reason + ")") +
                                       ". Fix the file (Open as Text) or delete it.");
        return;
    }
    const PostProcessingProfileData data = *loaded;
    CommandHistory* history = project->getProjectCommandHistory();
    const bool editable = !project->isAnyScenePlaying();
    auto commitEdit = [&](const PostProcessingProfileData& after, bool commit) {
        pushFogProfileCommand(history, PostProcessingProfileAssetCmd::edit(project, key, data, after), commit);
    };

    // name and description, written when the field lets go
    const bool refresh = state.assetKey != key;
    state.assetKey = key;
    ImGui::BeginDisabled(!editable);
    const float labelSize = getLabelSize("Chromatic Aberration Intensity");
    const ComponentType tableType = ComponentType::PostProcessingVolumeComponent;
    beginTable(tableType, labelSize, "post_profile_asset_text");
    propertyHeader("Name");
    if (refresh || !state.nameActive) std::snprintf(state.nameBuffer, sizeof(state.nameBuffer), "%s", data.name.c_str());
    ImGui::InputText("##post_profile_name", state.nameBuffer, sizeof(state.nameBuffer));
    state.nameActive = ImGui::IsItemActive();
    UIProbe::item("asset.postProfile.name");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        PostProcessingProfileData after = data;
        after.name = state.nameBuffer;
        commitEdit(after, true);
    }
    propertyHeader("Description");
    if (refresh || !state.descriptionActive)
        std::snprintf(state.descriptionBuffer, sizeof(state.descriptionBuffer), "%s", data.description.c_str());
    ImGui::InputTextMultiline("##post_profile_description", state.descriptionBuffer, sizeof(state.descriptionBuffer),
                              ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 3.5f));
    state.descriptionActive = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        PostProcessingProfileData after = data;
        after.description = state.descriptionBuffer;
        commitEdit(after, true);
    }
    endTable();

    // the blendable fields by effect: ticked ones the profile sets, the others the scene's
    for (const char* group : PostFields::groups()) {
        std::vector<size_t> fields;
        for (size_t i = 0; i < PostFields::count(); i++) {
            if (PostFields::isBlendable(i) && std::string(PostFields::info(i).group) == group) fields.push_back(i);
        }
        if (fields.empty()) continue;
        ImGui::SeparatorText(group);
        ImGui::PushID(group);
        // (the group in the id: find_ui_item tells one group's buttons from another's)
        const bool all = ImGui::SmallButton((std::string("All##post_group_all_") + group).c_str());
        ImGui::SetItemTooltip("The profile sets every field of %s (at the values it shows).", group);
        ImGui::SameLine();
        const bool none = ImGui::SmallButton((std::string("None##post_group_none_") + group).c_str());
        ImGui::SetItemTooltip("The profile sets no field of %s: the scene's values apply.", group);
        ImGui::PopID();
        if (all || none) {
            PostProcessingProfileData after = data;
            for (size_t i : fields) {
                if (all && !after.isSet(i)) after.setFrom(data.values, i);
                if (none) after.clear(i);
            }
            commitEdit(after, true);
        }
        beginTable(tableType, labelSize, std::string("post_profile_asset_") + group);
        for (size_t i : fields) {
            const bool ticked = data.isSet(i);
            bool toggled = false;
            propertyLabelPrefix = [&]() {
                bool box = ticked;
                if (ImGui::Checkbox((std::string("##asset_set_") + PostFields::name(i)).c_str(), &box)) toggled = true;
                UIProbe::item(std::string("asset.postProfile.set.") + PostFields::name(i));
                ImGui::SetItemTooltip("%s", ticked ? "Overridden: every volume using the profile blends towards this value. Untick to leave it to the scene."
                                                   : "Not overridden: the scene's value applies. Tick to blend towards a value of the profile's.");
            };
            propertyHeader(inspectorpost::postFieldLabel(i));
            propertyLabelPrefix = nullptr;
            if (ticked) {
                PostProcessingSettings edited = data.values;
                const inspectorpost::PostValueEdit edit = inspectorpost::postValueWidget(i, edited);
                UIProbe::item(std::string("asset.postProfile.value.") + PostFields::name(i));
                ImGui::SameLine();
                helpMarker(inspectorpost::postFieldHelp(i));
                if (edit.begin) ui::ColorPickerWindow::beginEdit(history, PostFields::name(i));
                if (edit.changed) {
                    PostProcessingProfileData after = data;
                    after.setFrom(edited, i);
                    commitEdit(after, edit.commit);
                } else if (edit.commit) {
                    pushFogProfileCommand(history, nullptr, true);
                }
            } else {
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("not overridden (the scene's value)");
                ImGui::SetItemTooltip("%s", inspectorpost::postFieldHelp(i));
            }
            if (toggled) {
                PostProcessingProfileData after = data;
                if (ticked) after.clear(i);
                else after.setFrom(data.values, i);
                commitEdit(after, true);
            }
        }
        endTable();
    }

    // R3: what it holds that a volume never blends (a hand edit, set)
    const std::vector<size_t> baseOnly = data.baseOnlyFields();
    if (!baseOnly.empty()) {
        ImGui::SeparatorText("Ignored (scene settings only)");
        for (size_t i : baseOnly) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::SmallButton(ICON_FA_XMARK)) {
                PostProcessingProfileData after = data;
                after.clear(i);
                commitEdit(after, true);
            }
            ImGui::SetItemTooltip("Removes it from the profile.");
            ImGui::PopID();
            ImGui::SameLine();
            inspectorpost::postWarningLine(PostFields::baseOnlyWarning(i));
            UIProbe::item(std::string("asset.postProfile.baseOnly.") + PostFields::name(i));
        }
    }
    ImGui::EndDisabled();
    if (!editable) ImGui::TextDisabled("Stop Play to edit the profile.");

    // Used by: a click selects an open user, or opens a file that uses it
    if (state.usageKey != key || ImGui::GetFrameCount() - state.usageFrame > 30) {
        state.usage = inspectorpost::postReadUsage(project, key);
        state.usageKey = key;
        state.usageFrame = ImGui::GetFrameCount();
    }
    ImGui::SeparatorText(inspectorpost::postUsageText(state.usage).c_str());
    UIProbe::item("asset.postProfile.usedBy");
    if (state.usage.count() == 0) ImGui::TextDisabled("No Post-processing Volume uses it.");
    for (const postprofiles::PostProfileUser& user : state.usage.open) {
        SceneProject* sceneProject = project->getScene(user.sceneId);
        if (!sceneProject || !sceneProject->scene) continue;
        const std::string label = std::string(ICON_FA_FILM "  ") + user.sceneName + " / " + sceneProject->scene->getEntityName(user.entity) +
                                  "##post_user_" + std::to_string(user.sceneId) + "_" + std::to_string(user.entity);
        if (ImGui::Selectable(label.c_str())) {
            project->setSelectedSceneId(user.sceneId);
            project->setSelectedEntity(user.sceneId, user.entity);
            project->clearInspectedAsset();
        }
    }
    for (const std::string& file : state.usage.closedFiles) {
        if (ImGui::Selectable((std::string(ICON_FA_FILE "  ") + file + " (not open)##post_file_" + file).c_str())) {
            const std::filesystem::path path = project->getProjectPath() / FileUtils::pathFromUtf8(file);
            if (Util::isPrefabFile(file)) getEditorHost().openPrefabAsset(path);
            else project->openScene(path, false);
        }
        ImGui::SetItemTooltip("Opens it");
    }
    if (!state.usage.indexReady) ImGui::TextDisabled("Indexing the project: scenes that are not open are not listed yet.");
}
