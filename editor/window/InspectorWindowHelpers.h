// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Helpers and member templates shared by the InspectorWindow translation units.

#ifndef INSPECTORWINDOWHELPERS_H
#define INSPECTORWINDOWHELPERS_H

#include "InspectorWindow.h"

#include "util/TextFit.h"
#include "shortcuts/CommandCatalog.h"
#include "pixelart/PixelArtAssign.h"
#include "component/SpriteComponent.h"
#include "component/TilemapComponent.h"
#include "reflect/Reflect.h"
#include "reflect/Enums.h"
#include "widget/ColorPickerWindow.h"
#include "imgui_internal.h"
#include "util/UIUtils.h"
#include "external/IconsFontAwesome6.h"
#include "command/CommandHandle.h"
#include "command/type/PropertyCmd.h"
#include "command/type/MultiPropertyCmd.h"
#include "command/type/ScenePropertyCmd.h"
#include "Catalog.h"
#include "Project.h"
#include "imgui.h"
#include "SceneSettings.h"
#include "shader/ShaderUniforms.h"
#include "sprite/PivotPreset.h"
#include "registry/TagManager.h"
#include "texture/Texture.h"
#include "render/Render.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <type_traits>
#include <vector>

namespace jasperengine::editor::inspectorwindow {

// Assets are stored relative to the assets root. A file outside it still previews from
// its absolute path, but the drop is refused on delivery.
static inline std::string droppedAssetPath(editor::Project* project, const std::string& path, bool insideAssets) {
    return insideAssets ? project->normalizeToAssetsRelative(path).generic_string()
                        : std::filesystem::path(path).generic_string();
}

inline std::vector<editor::EnumEntry>& entriesAtmosphereQualityOverride = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kAtmosphereQualityOverride);

inline std::vector<editor::EnumEntry>& entriesTextureFilter = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kTextureFilter, editor::reflect::enums::bit((int)TextureFilter::NEAREST) | editor::reflect::enums::bit((int)TextureFilter::LINEAR));

inline std::vector<editor::EnumEntry>& entriesEaseType = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kEaseType);

// S42 R7: an image assigned in the Inspector starts with its import's Filter Mode, and a Sprite or
// Tilemap takes the import's Pixels Per Unit in the same undo step
inline editor::Command* textureAssignmentCmd(editor::Project* project, editor::SceneProject* sceneProject, Entity entity, ComponentType cpType,
                              const std::string& id, Texture texture, std::function<void()> onValueChanged = nullptr) {
    editor::pixelart::applyAssignmentFilters(*project, texture);
    const editor::pixelart::AssignmentDefaults defaults = editor::pixelart::assignmentDefaults(*project, texture.getPath());
    const bool spriteTexture = cpType == ComponentType::MeshComponent && id == "submeshes[0].material.baseColorTexture";
    const bool sprite = spriteTexture && sceneProject->scene->findComponent<SpriteComponent>(entity);
    const bool tilemap = spriteTexture && sceneProject->scene->findComponent<TilemapComponent>(entity);
    // #1006: a Sprite's first image, its size and pivot never set, makes it native and From Frame
    const editor::pixelart::FirstSpriteImage first = sprite ? editor::pixelart::firstSpriteImage(sceneProject->scene, entity, texture.getPath())
                                                            : editor::pixelart::FirstSpriteImage();
    if ((!defaults.pixelsPerUnit || (!sprite && !tilemap)) && !first.native)
        return new editor::PropertyCmd<Texture>(project, sceneProject->id, entity, cpType, id, texture, onValueChanged);
    auto* multi = new editor::MultiPropertyCmd();
    multi->addPropertyCmd<Texture>(project, sceneProject->id, entity, cpType, id, texture, onValueChanged);
    if (defaults.pixelsPerUnit && (sprite || tilemap))
        multi->addPropertyCmd<float>(project, sceneProject->id, entity, sprite ? ComponentType::SpriteComponent : ComponentType::TilemapComponent,
                                     "pixelsPerUnit", (float)*defaults.pixelsPerUnit);
    if (first.native) {
        multi->addPropertyCmd<unsigned int>(project, sceneProject->id, entity, ComponentType::SpriteComponent, "width", 0u);
        multi->addPropertyCmd<unsigned int>(project, sceneProject->id, entity, ComponentType::SpriteComponent, "height", 0u);
    }
    if (first.framePivot)
        multi->addPropertyCmd<PivotPreset>(project, sceneProject->id, entity, ComponentType::SpriteComponent, "pivotPreset", PivotPreset::FRAME);
    return multi;
}

    // a value that fills its column leaves room for the row's trailing "(?)" marker, which ran past
    // the Inspector's edge otherwise
    inline float valueWidthBesideHelp(const editor::RowSettings& settings) {
        if (settings.help.empty() || settings.secondColSize > 0.0f) return settings.secondColSize;
        return -(ImGui::CalcTextSize("(?)").x + ImGui::GetStyle().ItemSpacing.x);
    }

    // Numeric fields of a row (S23 R25-R26): its unit and the selection size for the
    // expression hook, and a multi-edit expression that differs per object (+=, L(), R())
    // applied to each object from the value it had when the field was activated
    inline std::map<ImGuiID, std::vector<double>>& multiEditBases() {
        static std::map<ImGuiID, std::vector<double>> bases;
        return bases;
    }

    // the components a value member of a custom block has (0: not a value a global can feed)
    inline int uniformComponents(const ShaderUniform& uniform){
        if (uniform.arrayCount > 1 || ShaderUniforms::isReserved(uniform.name) || !ShaderUniforms::isEditable(uniform))
            return 0;
        switch (uniform.type){
            case ShaderUniformType::FLOAT: case ShaderUniformType::INT: return 1;
            case ShaderUniformType::FLOAT2: case ShaderUniformType::INT2: return 2;
            case ShaderUniformType::FLOAT3: case ShaderUniformType::INT3: return 3;
            case ShaderUniformType::FLOAT4: case ShaderUniformType::INT4: return 4;
            default: return 0;
        }
    }

    inline void inspectorBakedAOButton(){
        const auto* command = editor::CommandCatalog::editor().find("lighting.bakedAO");
        if (!command || !command->run) return;
        if (ImGui::Button(command->name.c_str())) command->run({});
        ImGui::SetItemTooltip("Open Lighting to bake AO into vertex colors or a texture. Baked AO remains visible with SSAO off.");
    }
}

// member templates more than one Inspector source instantiates
namespace jasperengine {

template<typename T>
void editor::InspectorWindow::drawScenePropertyRow(SceneProject* sceneProject, const std::string& propertyName, const char* label, ScenePropertyInputType inputType, float inputWidth, float minValue, float maxValue, const std::string& help) {
    T value = Catalog::getSceneProperty<T>(sceneProject->scene, propertyName);
    bool changed = false;

    Command* cmd = nullptr;

    // Detect whether the value differs from the factory default so we can show the
    // "reset to default" arrow next to the label (like component property rows).
    T defaultValue = Catalog::getScenePropertyDefault<T>(propertyName);
    bool defChanged = false;
    if constexpr (std::is_same_v<T, float>) {
        defChanged = std::fabs(value - defaultValue) > 1e-4f;
    } else if constexpr (std::is_same_v<T, Vector2>) {
        defChanged = std::fabs(value.x - defaultValue.x) > 1e-4f || std::fabs(value.y - defaultValue.y) > 1e-4f;
    } else if constexpr (std::is_same_v<T, Vector3>) {
        defChanged = std::fabs(value.x - defaultValue.x) > 1e-4f || std::fabs(value.y - defaultValue.y) > 1e-4f
            || std::fabs(value.z - defaultValue.z) > 1e-4f;
    } else if constexpr (std::is_same_v<T, Vector4>) {
        defChanged = std::fabs(value.x - defaultValue.x) > 1e-4f || std::fabs(value.y - defaultValue.y) > 1e-4f
            || std::fabs(value.z - defaultValue.z) > 1e-4f || std::fabs(value.w - defaultValue.w) > 1e-4f;
    } else {
        defChanged = (value != defaultValue);
    }

    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::Text("%s", label);

    // Reset-to-default arrow, only shown when the value differs from the default.
    if (defChanged) {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2, ImGui::GetStyle().ItemSpacing.y));
        ImGui::SameLine();
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, ImGui::GetStyle().FramePadding.y));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        if (ImGui::Button((ICON_FA_ROTATE_LEFT"##reset_" + propertyName).c_str())) {
            Command* resetCmd = new ScenePropertyCmd<T>(project, sceneProject->id, propertyName, defaultValue);
            CommandHandle::get(sceneProject->id)->addCommandNoMerge(resetCmd);
        }
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(3);
    }

    ImGui::TableSetColumnIndex(1);

    if (inputWidth > 0.0f) {
        if (!help.empty()) {
            const float reservedHelpWidth = ImGui::CalcTextSize("(?)").x + ImGui::GetStyle().ItemSpacing.x;
            const float availableInputWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x - reservedHelpWidth);
            ImGui::SetNextItemWidth(std::min(inputWidth, availableInputWidth));
        } else {
            ImGui::SetNextItemWidth(inputWidth);
        }
    } else if (!help.empty()){
        // leave room in the value column for the trailing "(?)" marker
        ImGui::SetNextItemWidth(-(ImGui::CalcTextSize("(?)").x + ImGui::GetStyle().ItemSpacing.x));
    }

    switch (inputType) {
        case ScenePropertyInputType::Checkbox:
            if constexpr (std::is_same_v<T, bool>) {
                changed = ImGui::Checkbox(("##" + propertyName).c_str(), &value);
            }
            break;
        case ScenePropertyInputType::DragFloat:
            if constexpr (std::is_same_v<T, float>) {
                changed = ImGui::DragFloat(("##" + propertyName).c_str(), &value, 0.01f);
            } else if constexpr (std::is_same_v<T, Vector2>) {
                changed = ImGui::DragFloat2(("##" + propertyName).c_str(), (float*)&value.x);
            } else if constexpr (std::is_same_v<T, Vector3>) {
                changed = ImGui::DragFloat3(("##" + propertyName).c_str(), (float*)&value.x);
            } else if constexpr (std::is_same_v<T, Vector4>) {
                changed = ImGui::DragFloat4(("##" + propertyName).c_str(), (float*)&value.x);
            }
            break;
        case ScenePropertyInputType::DragInt:
            if constexpr (std::is_same_v<T, int>) {
                // Light Steps' 0 is Off
                const char* format = (propertyName == "light_2d_steps" && value == 0) ? "Off" : "%d";
                changed = ImGui::DragInt(("##" + propertyName).c_str(), &value, 1.0f, (int)minValue, (int)maxValue, format);
            }
            break;
        case ScenePropertyInputType::SliderFloat:
            if constexpr (std::is_same_v<T, float>) {
                // Slider that can be double-clicked to type an exact value (also allows values above the max).
                if (help.empty()) ImGui::SetNextItemWidth(-1);
                changed = UIUtils::sliderFloatInput(("##" + propertyName).c_str(), &value, minValue, maxValue);
                if (changed && (propertyName == "ssao_radius" || propertyName == "ssao_intensity" || propertyName == "ssao_bias")) {
                    if (!std::isfinite(value) || (value <= 0.0f && sceneProject->scene->getSSAOMethod() == SSAOMethod::CORTAO)) {
                        changed = false;
                        ImGui::SetTooltip("%s must be %s.", label, !std::isfinite(value) ? "finite" : "greater than zero for CORTAO");
                    }
                }
            }
            break;
        case ScenePropertyInputType::ColorRGB:
        case ScenePropertyInputType::ColorRGBA:
            if constexpr (std::is_same_v<T, Vector3> || std::is_same_v<T, Vector4>) {
                // a scene colour is stored as shown (S27 R1: the UI tints keep sRGB storage)
                ui::ColorFieldOptions options;
                options.alpha = std::is_same_v<T, Vector4>;
                options.linearStorage = false;
                options.label = label;
                const ui::EditPhase phase = ui::colorField(("##" + propertyName).c_str(), value, options);
                if (phase == ui::EditPhase::Begin) ui::ColorPickerWindow::beginEdit(CommandHandle::get(sceneProject->id), label);
                changed = phase == ui::EditPhase::Changing;
            }
            break;
        case ScenePropertyInputType::Combo:
            if constexpr (std::is_same_v<T, SSAOMethod> || std::is_same_v<T, SSAOQuality> || std::is_same_v<T, SSAOCombine>) {
                int current = static_cast<int>(value);
                const auto choose = [&](const auto& options){
                    return textfit::combo(("##" + propertyName).c_str(), &current, options, IM_ARRAYSIZE(options));
                };
                if constexpr (std::is_same_v<T, SSAOMethod>) {
                    const char* methods[] = {"Classic", "CORTAO"};
                    changed = choose(methods);
                } else if constexpr (std::is_same_v<T, SSAOQuality>) {
                    const char* qualities[] = {"Low", "Medium", "High"};
                    changed = choose(qualities);
                } else {
                    const char* combinations[] = {"Multiply", "Minimum"};
                    changed = choose(combinations);
                }
                if (changed) value = static_cast<T>(current);
            }
            if constexpr (std::is_same_v<T, LightState>) {
                const char* lightStateNames[] = { "Off", "On", "Auto" };
                int currentItem = static_cast<int>(value);
                changed = ImGui::Combo(("##" + propertyName).c_str(), &currentItem, lightStateNames, IM_ARRAYSIZE(lightStateNames));
                if (changed) {
                    value = static_cast<LightState>(currentItem);
                }
            }
            if constexpr (std::is_same_v<T, ShadowQuality>) {
                if (propertyName == "shadows_quality") {
                    // the 3D quality tiers, in Unity's order
                    static const ShadowQuality qualityValues[] = { ShadowQuality::AUTO, ShadowQuality::NONE, ShadowQuality::LOW,
                                                                   ShadowQuality::MEDIUM, ShadowQuality::HIGH, ShadowQuality::ULTRA };
                    const char* qualityNames[] = { "Auto", "Hard Only", "Low", "Medium", "High", "Ultra" };
                    int currentItem = 0;
                    for (int q = 0; q < IM_ARRAYSIZE(qualityValues); q++) {
                        if (qualityValues[q] == value) currentItem = q;
                    }
                    changed = ImGui::Combo(("##" + propertyName).c_str(), &currentItem, qualityNames, IM_ARRAYSIZE(qualityNames));
                    if (changed) {
                        value = qualityValues[currentItem];
                    }
                } else {
                    const char* qualityNames[] = { "None", "Low", "Medium", "High" };
                    int currentItem = std::clamp(static_cast<int>(value), 0, 3);
                    changed = ImGui::Combo(("##" + propertyName).c_str(), &currentItem, qualityNames, IM_ARRAYSIZE(qualityNames));
                    if (changed) {
                        value = static_cast<ShadowQuality>(currentItem);
                    }
                }
            }
            if constexpr (std::is_same_v<T, AmbientMode>) {
                const char* sourceNames[] = { "Color", "Gradient" };
                int currentItem = std::clamp(static_cast<int>(value), 0, 1);
                changed = ImGui::Combo(("##" + propertyName).c_str(), &currentItem, sourceNames, IM_ARRAYSIZE(sourceNames));
                if (changed) {
                    value = static_cast<AmbientMode>(currentItem);
                }
            }
            if constexpr (std::is_same_v<T, LitQuality>) {
                const char* qualityNames[] = { "Standard", "High" };
                int currentItem = static_cast<int>(value);
                changed = ImGui::Combo(("##" + propertyName).c_str(), &currentItem, qualityNames, IM_ARRAYSIZE(qualityNames));
                if (changed) {
                    value = static_cast<LitQuality>(currentItem);
                }
            }
            if constexpr (std::is_same_v<T, PlanarReflectionResolution>) {
                const char* resolutionNames[] = { "Off", "Quarter", "Half", "Full" };
                int currentItem = std::clamp(static_cast<int>(value), 0, 3);
                changed = ImGui::Combo(("##" + propertyName).c_str(), &currentItem, resolutionNames, IM_ARRAYSIZE(resolutionNames));
                if (changed) {
                    value = static_cast<PlanarReflectionResolution>(currentItem);
                }
            }
            if constexpr (std::is_same_v<T, WaterWakeResolution>) {
                const char* resolutionNames[] = { "Auto", "Low (128)", "Medium (256)", "High (512)" };
                int currentItem = std::clamp(static_cast<int>(value), 0, 3);
                changed = ImGui::Combo(("##" + propertyName).c_str(), &currentItem, resolutionNames, IM_ARRAYSIZE(resolutionNames));
                if (changed) {
                    value = static_cast<WaterWakeResolution>(currentItem);
                }
            }
            if constexpr (std::is_same_v<T, UIRenderMode>) {
                const char* modeNames[] = { "Screen Space - Overlay", "Screen Space - Camera", "Screen Space - Overlay (Above Layers)" };
                int currentItem = std::clamp(static_cast<int>(value), 0, 2);
                // a narrow Inspector shows the longest mode cut with an ellipsis, whole in the tooltip and the list
                changed = textfit::combo(("##" + propertyName).c_str(), &currentItem, modeNames, IM_ARRAYSIZE(modeNames));
                if (changed) {
                    value = static_cast<UIRenderMode>(currentItem);
                }
            }
            if constexpr (std::is_same_v<T, SceneColorScale>) {
                const char* scaleNames[] = { "Full", "Half" };
                int currentItem = static_cast<int>(value);
                changed = ImGui::Combo(("##" + propertyName).c_str(), &currentItem, scaleNames, IM_ARRAYSIZE(scaleNames));
                if (changed) {
                    value = static_cast<SceneColorScale>(currentItem);
                }
            }
            if constexpr (std::is_same_v<T, TextureFilter>) {
                const char* filterNames[] = { "Nearest", "Linear" };
                int currentItem = (value == TextureFilter::LINEAR) ? 1 : 0;
                changed = ImGui::Combo(("##" + propertyName).c_str(), &currentItem, filterNames, IM_ARRAYSIZE(filterNames));
                if (changed) {
                    value = (currentItem == 1) ? TextureFilter::LINEAR : TextureFilter::NEAREST;
                }
            }
            break;
        case ScenePropertyInputType::LayerMask:
            if constexpr (std::is_same_v<T, uint32_t>) {
                // Unity's mask field: toggles keep the list open, Nothing and Everything set every bit
                if (ImGui::BeginCombo(("##" + propertyName).c_str(), sceneLayerMaskLabel(value).c_str())) {
                    ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
                    uint32_t namedMask = 0;
                    for (int layer = 0; layer < MAX_LAYERS; layer++) {
                        if (!TagManager::layerToName(layer).empty()) namedMask |= (1u << layer);
                    }
                    if (ImGui::MenuItem("Nothing", nullptr, value == LAYER_MASK_NOTHING)) {
                        value = LAYER_MASK_NOTHING;
                        changed = true;
                    }
                    if (ImGui::MenuItem("Everything", nullptr, value == LAYER_MASK_EVERYTHING)) {
                        value = LAYER_MASK_EVERYTHING;
                        changed = true;
                    }
                    for (int layer = 0; layer < MAX_LAYERS; layer++) {
                        const std::string name = TagManager::layerToName(layer);
                        if (name.empty()) continue;
                        const uint32_t bit = 1u << layer;
                        if (ImGui::MenuItem((std::to_string(layer) + ": " + name).c_str(), nullptr, (value & bit) != 0)) {
                            value = (value & bit) ? (value & ~bit) : (value | bit);
                            // every named layer on reads as Everything, as Unity stores it
                            if ((value & namedMask) == namedMask) value = LAYER_MASK_EVERYTHING;
                            changed = true;
                        }
                    }
                    ImGui::PopItemFlag();
                    ImGui::EndCombo();
                }
                if (changed) {
                    // one undo step per toggle
                    Command* maskCmd = new ScenePropertyCmd<T>(project, sceneProject->id, propertyName, value);
                    CommandHandle::get(sceneProject->id)->addCommandNoMerge(maskCmd);
                    changed = false;
                }
            }
            break;
        case ScenePropertyInputType::SampleCount:
            if constexpr (std::is_same_v<T, int>) {
                const char* countNames[] = { "Project Default", "Disabled", "2x", "4x", "8x" };
                const int countValues[] = { 0, 1, 2, 4, 8 };
                int currentItem = 0;
                for (int c = 0; c < IM_ARRAYSIZE(countValues); c++) {
                    if (countValues[c] == value) currentItem = c;
                }
                changed = ImGui::Combo(("##" + propertyName).c_str(), &currentItem, countNames, IM_ARRAYSIZE(countNames));
                if (changed) {
                    value = countValues[currentItem];
                }
            }
            break;
    }

    if (changed) {
        cmd = new ScenePropertyCmd<T>(project, sceneProject->id, propertyName, value);
        if (propertyName.compare(0, 5, "ssao_") == 0 && inputType != ScenePropertyInputType::SliderFloat) {
            CommandHandle::get(sceneProject->id)->addCommandNoMerge(cmd);
            cmd = nullptr;
        } else {
            CommandHandle::get(sceneProject->id)->addCommand(cmd);
        }
    }

    if (ImGui::IsItemDeactivatedAfterEdit()) {
        if (cmd) {
            cmd->setNoMerge();
            cmd = nullptr;
        }
    }

    // after IsItemDeactivatedAfterEdit so that check still refers to the widget
    if (!help.empty()){
        ImGui::SameLine(); helpMarker(help);
    }
}

}

#endif /* INSPECTORWINDOWHELPERS_H */
