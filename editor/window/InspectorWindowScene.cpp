// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "InspectorWindowHelpers.h"

#include "util/TextFit.h"
#include "pool/ShaderPool.h"
#include "InspectorWindow.h"
#include "shader/ShaderGlobals.h"
#include "imgui_internal.h"
#include "util/Util.h"
#include "util/Fnv.h"
#include "util/FileDialogs.h"
#include "util/FileUtils.h"
#include "window/CodeEditor.h"
#include "external/IconsFontAwesome6.h"
#include "command/CommandHandle.h"
#include "command/type/PropertyCmd.h"
#include "render/SSAOViews.h"
#include "command/type/ForkShaderCmd.h"
#include "shader/ShaderManifest.h"
#include "command/type/ScenePropertyCmd.h"
#include "window/ProjectWindow.h"
#include "Backend.h"
#include "Theme.h"
#include "util/NormalMapTilt.h"
#include "Catalog.h"
#include "Project.h"
#include "imgui.h"
#include "registry/TagManager.h"
#include "shader/ShaderUniforms.h"
#include "Input.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using namespace jasperengine;

void editor::InspectorWindow::drawSceneWaterWakes(SceneProject* sceneProject, ImGuiTableFlags tableFlags){
    ImGui::SeparatorText("Water Wakes");
    if (!ImGui::BeginTable("scene_water_wakes_table", 2, tableFlags))
        return;
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Resolution"));
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

    const float comboWidth = ImGui::CalcTextSize("Medium (256)").x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f;
    drawScenePropertyRow<WaterWakeResolution>(sceneProject, "water_wake_resolution", "Resolution", ScenePropertyInputType::Combo, comboWidth, 0.0f, 1.0f,
        "The wakes of Water Wake components live in one map around the main camera, updated on the CPU and sent to the GPU each frame "
        "while a wake shows. Auto: 256 texels a side, 128 on mobile and web.");
    drawScenePropertyRow<float>(sceneProject, "water_wake_area", "Area", ScenePropertyInputType::DragFloat, -1.0f, 8.0f, 1024.0f,
        "Metres the wake map spans around the main camera; wakes farther away are not drawn. A smaller area shows finer wakes.");
    drawScenePropertyRow<float>(sceneProject, "water_wake_fade", "Fade", ScenePropertyInputType::DragFloat, -1.0f, 0.1f, 120.0f,
        "Seconds a wake takes to fade (an eighth of its foam is left by then, as scattered foam).");
    ImGui::EndTable();
}

void editor::InspectorWindow::drawSceneHtmlUi(SceneProject* sceneProject, ImGuiTableFlags tableFlags){
    ImGui::SeparatorText("HTML UI");
    if (!ImGui::BeginTable("scene_html_ui_table", 2, tableFlags))
        return;
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Anti-aliasing (MSAA)"));
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

    const float comboWidth = ImGui::CalcTextSize("Screen Space - Overlay (Above Layers)").x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f;
    drawScenePropertyRow<UIRenderMode>(sceneProject, "html_ui_render_mode", "Render Mode", ScenePropertyInputType::Combo, comboWidth, 0.0f, 2.0f,
        "Where the scene's screen UI Documents draw. Screen Space - Overlay: after post-processing, at the output resolution, "
        "so Render Scale, FXAA, CRT and the other effects leave them sharp. Screen Space - Camera: in the camera's pass, "
        "so Render Scale and post-processing apply to them too. Screen Space - Overlay (Above Layers): as Overlay, after every "
        "scene has drawn, so over the scene layers added after this one (a UI scene's on-screen controls under a pause menu).");
    drawScenePropertyRow<int>(sceneProject, "html_ui_msaa_samples", "Anti-aliasing (MSAA)", ScenePropertyInputType::SampleCount, comboWidth, 0.0f, 8.0f,
        "Multisampling of the scene's screen UI Documents (and of Texture-mode documents set to Scene Default). Project Default: "
        "Project Settings > Graphics > HTML UI MSAA (Auto: 1 sample on phones and the web, 4 on desktop). More samples smooth "
        "rotated and curved edges at more GPU memory; rounded boxes and clips antialias at any count.");
    ImGui::EndTable();
}

std::string editor::InspectorWindow::sceneLayerMaskLabel(uint32_t mask){
    if (mask == LAYER_MASK_NOTHING) return "Nothing";
    if (mask == LAYER_MASK_EVERYTHING) return "Everything";
    for (int layer = 0; layer < MAX_LAYERS; layer++){
        if (mask == (1u << layer)){
            std::string name = TagManager::layerToName(layer);
            if (!name.empty()) return name;
            break;
        }
    }
    return "Mixed...";
}

void editor::InspectorWindow::commitShaderFork(uint32_t sceneId, std::unique_ptr<ForkShaderCmd> forkCmd){
    if (!forkCmd->isValid()) {
        std::string error = forkCmd->getError();
        Backend::getApp().registerAlert("Error", error.empty() ? "Could not prepare the shader fork." : error);
        return;
    }

    std::filesystem::path vert = project->getProjectPath() / (forkCmd->getBase() + ".vert");
    std::filesystem::path frag = project->getProjectPath() / (forkCmd->getBase() + ".frag");
    CommandHandle::get(sceneId)->addCommandNoMerge(forkCmd.release());

    // execute() runs inside addCommandNoMerge; a failed write leaves nothing behind.
    if (!std::filesystem::exists(vert) || !std::filesystem::exists(frag)) {
        Backend::getApp().registerAlert("Error", "The shader files could not be created.");
        return;
    }

    if (CodeEditor* codeEditor = Backend::getApp().getCodeEditor()) {
        codeEditor->openFile(vert.string(), true);
        codeEditor->openFile(frag.string(), true);
    }
    if (ProjectWindow* resources = Backend::getApp().getProjectWindow())
        resources->refreshCurrentDirectory();
}

namespace {

    // A shader as a header names it: a library shader's manifest name (or its id), a fork's
    // file name ("WaterTint" for shaders/WaterTint or shaders/a.vert|shaders/WaterTint.frag)
    std::string shaderHeaderName(const std::string& shader) {
        if (ShaderReference::isLibrary(shader)) {
            const std::shared_ptr<const ShaderManifest> manifest = ShaderManifests::get(shader);
            if (manifest && manifest->present && !manifest->name.empty())
                return manifest->name;
            return shader.substr(shader.find(':') + 1);
        }
        return std::filesystem::path(editor::Util::resolveCustomShaderPaths(shader).frag).stem().string();
    }
}

float editor::InspectorWindow::getShaderPropertiesLabelSize(const std::vector<ShaderUniform>& members, const ShaderManifest* manifest){
    // every row may show a revert arrow
    float width = 0.0f;
    for (const ShaderUniform& uniform : members)
        width = std::max(width, getLabelSize(uniform.name, true));
    if (manifest) {
        for (const ShaderManifestProperty& property : manifest->properties)
            width = std::max(width, getLabelSize(property.label.empty() ? property.member : property.label, true));
        for (const ShaderManifestTexture& texture : manifest->textures)
            width = std::max(width, getLabelSize(texture.label.empty() ? texture.uniform : texture.label, true));
        for (const ShaderManifestFeature& feature : manifest->features)
            width = std::max(width, getLabelSize(feature.label.empty() ? feature.define : feature.label, true));
    }
    return width;
}

uint64_t editor::InspectorWindow::shaderMembersKey(const std::vector<ShaderUniform>& members, const ShaderManifest* manifest){
    uint64_t hash = FNV1A64_SEED;
    for (const ShaderUniform& uniform : members)
        hash = fnv1a64(uniform.name + "\n", hash);
    if (manifest) {
        for (const ShaderManifestProperty& property : manifest->properties)
            hash = fnv1a64(property.member + "\n", hash);
    }
    return hash;
}

void editor::InspectorWindow::drawCustomShaderRow(ComponentType cpType, ShaderType shaderType, SceneProject* sceneProject, std::vector<Entity> entities){
    // The custom shader is per-component. The fork dialog chooses its project-relative
    // destination; engine includes still resolve through the embedded library unless the
    // user creates private copies. Shown only for a single selection.
    if (entities.size() != 1)
        return;

    Entity shaderEntity = entities[0];
    if (!Catalog::getPropertyRef<std::string>(sceneProject->scene, shaderEntity, cpType, "customShader"))
        return;

    // the Shader rows have a table of their own, so long member names never widen it
    ShaderUniformRows uniformRows = resolveShaderUniformRows(cpType, sceneProject, shaderEntity);
    const float labelSize = getLabelSize(cpType == ComponentType::MeshComponent ? "Depth Shader" : "Shader", false);

    beginTable(cpType, labelSize, "custom_shader_table");
    prefabRowProperty = "customShader";
    propertyHeader("Shader");
    drawComponentShaderRow(cpType, shaderType, sceneProject, shaderEntity, "customShader", "custom_shader");
    if (uniformRows.buildFailed) {
        // a failed fork keeps rendering, the runtime falls back to the built-in
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(1);
        ImGui::TextDisabled("Shader failed to build");
    }

    // shadow maps and the depth pre-pass have their own fork, so a mesh fork that displaces
    // vertices or discards can keep its shadows in step
    if (cpType == ComponentType::MeshComponent) {
        prefabRowProperty = "customDepthShader";
        propertyHeader("Depth Shader");
        drawComponentShaderRow(cpType, ShaderType::DEPTH, sceneProject, shaderEntity, "customDepthShader", "custom_depth_shader");
        ImGui::SameLine(); helpMarker("Shader of the shadow maps, and of the depth pre-pass that feeds SSAO and post-process depth while SSR is off (with SSR on they read the G-buffer, which keeps the built-in shader). Fork it when the mesh shader moves vertices or discards fragments, so shadows follow.");
        if (Catalog::isCustomDepthShaderBuildFailed(sceneProject->scene, shaderEntity)) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(1);
            ImGui::TextDisabled("Depth shader failed to build");
        }
    }

    drawComponentStateRows(cpType, sceneProject, entities);

    endTable();

    // the shader's properties under a header naming it: a library shader's labelled rows
    // (parameters in shaderUniforms, textures, features; a mesh keeps those on its materials),
    // else the members of the loaded fork
    const std::string shader = Catalog::getShaderReferenceForProperty(sceneProject->scene, shaderEntity, cpType, "customShader");
    std::shared_ptr<const ShaderManifest> manifest = shader.empty() || cpType == ComponentType::MeshComponent ? nullptr : ShaderManifests::get(shader);
    if (manifest && !manifest->present)
        manifest.reset();
    const bool manifestRows = manifest && (!manifest->properties.empty() || !manifest->textures.empty() ||
                                           !manifest->features.empty() || !manifest->keywords.empty());
    // (block warnings come with the members they are about)
    if (!manifestRows && uniformRows.members.empty())
        return;
    ImGui::SeparatorText((shaderHeaderName(shader) + " Properties").c_str());
    beginTable(cpType, getShaderPropertiesLabelSize(uniformRows.members, manifest.get()), "custom_shader_properties",
               shaderMembersKey(uniformRows.members, manifest.get()));
    if (manifestRows)
        drawShaderManifestRows(cpType, sceneProject, shaderEntity, shader, "shaderUniforms", "shaderTextures", "shaderFeatures", nullptr);
    else
        drawShaderUniformRows(cpType, sceneProject, shaderEntity, uniformRows);
    endTable();
}

void editor::InspectorWindow::drawComponentShaderRow(ComponentType cpType, ShaderType shaderType, SceneProject* sceneProject, Entity entity, const char* propertyName, const std::string& idSuffix){
    const std::string currentShader = *Catalog::getPropertyRef<std::string>(sceneProject->scene, entity, cpType, propertyName);

    auto setShader = [&](const std::string& value) {
        Command* shaderCmd = new PropertyCmd<std::string>(project, sceneProject->id, entity, cpType, propertyName, value);
        CommandHandle::get(sceneProject->id)->addCommand(shaderCmd);
    };
    const uint32_t sceneId = sceneProject->id;
    std::string defaultName = sceneProject->scene->getEntityName(entity);
    if (shaderType == ShaderType::DEPTH)
        defaultName += "_depth";
    auto onFork = [this, sceneId, entity, cpType, shaderType, propertyName, defaultName]() {
        shaderForkDialog.open(project, shaderType, defaultName,
            [this, sceneId, entity, cpType, shaderType, propertyName](const std::filesystem::path& directory,
                                                                     const std::string& name,
                                                                     bool forkIncludes) {
                // The dialog answers frames later, so the scene is resolved again here.
                SceneProject* currentScene = project->getScene(sceneId);
                if (!currentScene || !currentScene->scene) {
                    Backend::getApp().registerAlert("Error", "The scene is no longer available.");
                    return;
                }
                std::string* current = Catalog::getPropertyRef<std::string>(
                    currentScene->scene, entity, cpType, propertyName);
                if (!current || !current->empty()) {
                    Backend::getApp().registerAlert("Error", "The component no longer uses the built-in shader.");
                    return;
                }
                commitShaderFork(sceneId, std::make_unique<ForkShaderCmd>(
                    project, sceneId, entity, cpType, shaderType, directory, name, forkIncludes));
            });
    };

    // the library shaders of this type, or the built-in one (a depth program comes from the
    // library shader's @depth, so the depth row has no picker)
    if (shaderType != ShaderType::DEPTH)
        drawLibraryShaderCombo(currentShader, shaderType, setShader, "Edit Shader Files##" + idSuffix);

    drawShaderRowContents(currentShader, setShader, onFork, idSuffix);
}

void editor::InspectorWindow::drawStochasticRotationWarning(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                                           const std::string& rotationProperty, float rotation, const Texture& normalTexture,
                                                           const std::function<void()>& onValueChanged){
    if (!(rotation > 0.0f) || normalTexture.empty() || normalTexture.isFramebuffer())
        return;
    const std::string path = normalTexture.getPath(0);
    if (path.empty())
        return;
    const std::filesystem::path file = project->resolveAssetPath(editor::FileUtils::pathFromUtf8(path));
    // measured once per file (and modification), off this thread
    const NormalMapTiltResult tilt = NormalMapTilt::request(file);
    if (!tilt.ready || !tilt.valid || tilt.degrees < NormalMapTilt::WARNING_DEGREES)
        return;

    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(1);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.6f, 0.2f, 1.0f));
    ImGui::TextWrapped("%s: rotated tiles will look tilted. Keep Rotation at 0.", NormalMapTilt::describe(file, tilt.degrees).c_str());
    ImGui::PopStyleColor();
    if (ImGui::SmallButton(("Set Rotation to 0##" + rotationProperty).c_str())){
        MultiPropertyCmd* multiCmd = new MultiPropertyCmd();
        for (const Entity& entity : entities){
            multiCmd->addPropertyCmd<float>(project, sceneProject->id, entity, cpType, rotationProperty, 0.0f, onValueChanged);
        }
        CommandHandle::get(sceneProject->id)->addCommand(multiCmd);
    }
}

void editor::InspectorWindow::drawShaderUniformWarnings(const std::vector<std::string>& warnings){
    for (const std::string& warning : warnings) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(1);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.6f, 0.2f, 1.0f));
        ImGui::TextWrapped("%s", warning.c_str());
        ImGui::PopStyleColor();
    }
}

bool editor::InspectorWindow::drawShaderUniformRow(const ShaderUniform& uniform, const ShaderUniformValues& values, const std::string& idPrefix, Vector4& newValue,
                                                   float reserveRight, const UniformChain* chain, bool* revert, const char* revertTooltip){
    const std::string& name = uniform.name;

    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s", name.c_str());
    // an own value the caller can drop (back to the scene's value, or the shader's default)
    const bool ownValue = ShaderUniforms::has(values, name);
    if (revert && revertTooltip && ownValue && !ShaderUniforms::isReserved(name) && ShaderUniforms::isEditable(uniform)) {
        ImGui::SameLine();
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, ImGui::GetStyle().FramePadding.y));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        *revert = ImGui::Button((ICON_FA_ROTATE_LEFT "##revert_" + name).c_str());
        ImGui::SetItemTooltip("%s", revertTooltip);
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(2);
    }
    ImGui::TableSetColumnIndex(1);

    // RenderSystem rewrites these every frame
    if (ShaderUniforms::isReserved(name)){
        ImGui::TextDisabled("Set by the engine");
        ImGui::SameLine();
        helpMarker(name == "resolution"
            ? "Reserved uniform, written every frame with the size of the render target: xy = width and height, zw = 1 / width and 1 / height.\n\nRename it to edit a value of your own here."
            : name == "sceneTime"
            ? "Reserved uniform, written every frame with the scene's game clock: seconds the scene has run, scaled by the time scale, held while the game is paused.\n\nRename it to edit a value of your own here."
            : name.rfind("water", 0) == 0
            ? "Reserved uniform, written every draw with the Water Excluders over the mesh and the scene's Water Wake map (includes/water_interaction_params.glsl)."
            : "Reserved uniform, written every frame with the seconds elapsed since startup.\n\nRename it to edit a value of your own here.");
        return false;
    }

    if (!ShaderUniforms::isEditable(uniform)){
        ImGui::TextDisabled("Not editable");
        ImGui::SameLine();
        helpMarker(uniform.arrayCount > 1
            ? "Array members take no value and stay zero. Declare one scalar or vector member per value instead."
            : "Only float and int scalars and vectors take a value; this member stays zero.");
        return false;
    }

    int components = 0;
    bool isInt = false;
    switch (uniform.type){
        case ShaderUniformType::FLOAT:  components = 1; break;
        case ShaderUniformType::FLOAT2: components = 2; break;
        case ShaderUniformType::FLOAT3: components = 3; break;
        case ShaderUniformType::FLOAT4: components = 4; break;
        case ShaderUniformType::INT:    components = 1; isInt = true; break;
        case ShaderUniformType::INT2:   components = 2; isInt = true; break;
        case ShaderUniformType::INT3:   components = 3; isInt = true; break;
        case ShaderUniformType::INT4:   components = 4; isInt = true; break;
        default: return false;
    }

    UniformSource source = UniformSource::Own;
    Vector4 value = ShaderUniforms::get(values, name);
    if (chain && !ownValue)
        value = ShaderUniforms::resolve(*chain, name, &source);
    float fields[4] = {value.x, value.y, value.z, value.w};
    bool changed = false;
    std::string uniformId = idPrefix + name;
    ImGui::SetNextItemWidth(reserveRight > 0.0f ? -reserveRight : -1.0f);
    if (isInt){
        int intFields[4] = {(int)fields[0], (int)fields[1], (int)fields[2], (int)fields[3]};
        changed = ImGui::DragScalarN(uniformId.c_str(), ImGuiDataType_S32, intFields, components, 1.0f);
        for (int c = 0; c < 4; c++)
            fields[c] = (float)intFields[c];
    }else{
        changed = ImGui::DragScalarN(uniformId.c_str(), ImGuiDataType_Float, fields, components, 0.01f);
    }
    if (source == UniformSource::SceneDefault && ImGui::IsItemHovered() && !ImGui::IsItemActive())
        ImGui::SetTooltip("From the scene's default shader values (Scene > Default Shaders)");

    if (changed)
        newValue = Vector4(fields[0], fields[1], fields[2], fields[3]);

    return changed;
}

void editor::InspectorWindow::drawShaderUniformRows(ComponentType cpType, SceneProject* sceneProject, Entity entity, const ShaderUniformRows& rows){
    if (rows.members.empty())
        return;

    ShaderUniformValues* valuesRef = Catalog::getPropertyRef<ShaderUniformValues>(sceneProject->scene, entity, cpType, "shaderUniforms");
    if (!valuesRef)
        return;
    const ShaderUniformValues values = *valuesRef;
    const uint32_t sceneId = sceneProject->id;
    // what an unset member renders with (the scene's default-shader value, ...), as the engine
    Catalog::UniformChainRefs chain = Catalog::getShaderUniformChain(sceneProject->scene, entity, cpType);
    chain.chain.values = &values;
    // members that follow a global shader value (a mesh keeps them on its materials)
    ShaderGlobalBindings* bindingsRef = cpType == ComponentType::MeshComponent ? nullptr
        : Catalog::getPropertyRef<ShaderGlobalBindings>(sceneProject->scene, entity, cpType, "shaderGlobalBindings");
    const ShaderGlobalBindings bindings = bindingsRef ? *bindingsRef : ShaderGlobalBindings();
    auto setBindings = [&](const ShaderGlobalBindings& value) {
        CommandHandle::get(sceneId)->addCommandNoMerge(
            new PropertyCmd<ShaderGlobalBindings>(project, sceneId, entity, cpType, "shaderGlobalBindings", value));
    };
    const float linkWidth = getGlobalLinkButtonWidth() + ImGui::GetStyle().ItemSpacing.x;

    for (const ShaderUniform& uniform : rows.members) {
        const int components = bindingsRef ? editor::inspectorwindow::uniformComponents(uniform) : 0;
        const std::string bound = components > 0 ? ShaderGlobals::getBinding(bindings, uniform.name) : std::string();
        ImGui::PushID(("uniform_" + uniform.name).c_str());
        if (!bound.empty()) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s", uniform.name.c_str());
            ImGui::TableSetColumnIndex(1);
            drawBoundGlobalValue(bound, components, false, ImGui::GetContentRegionAvail().x - linkWidth);
            drawGlobalLinkButton(uniform.name, components, bindings, setBindings);
            ImGui::PopID();
            continue;
        }
        Vector4 newValue;
        bool revert = false;
        // an own value over the scene's default-shader value can go back to it
        const bool overScene = chain.chain.sceneDefault && ShaderUniforms::has(*chain.chain.sceneDefault, uniform.name);
        const bool changed = drawShaderUniformRow(uniform, values, "##shader_uniform_", newValue, components > 0 ? linkWidth : 0.0f,
                                                  &chain.chain, &revert, overScene ? "Revert to Scene Default" : nullptr);
        if (revert) {
            // back to the scene's value: the own one goes
            ShaderUniformValues newValues = values;
            ShaderUniforms::remove(newValues, uniform.name);
            CommandHandle::get(sceneId)->addCommandNoMerge(
                new PropertyCmd<ShaderUniformValues>(project, sceneId, entity, cpType, "shaderUniforms", newValues));
            ImGui::PopID();
            continue;
        }
        if (changed) {
            ShaderUniformValues newValues = values;
            ShaderUniforms::set(newValues, uniform.name, newValue);

            // dragging merges into one undo step, closed when the widget is released
            cmd = new PropertyCmd<ShaderUniformValues>(project, sceneId, entity, cpType, "shaderUniforms", newValues);
            CommandHandle::get(sceneId)->addCommand(cmd);
        }
        if (ImGui::IsItemDeactivatedAfterEdit() && cmd) {
            cmd->setNoMerge();
            cmd = nullptr;
        }
        if (components > 0)
            drawGlobalLinkButton(uniform.name, components, bindings, setBindings);
        ImGui::PopID();
    }

    drawShaderUniformWarnings(rows.warnings);
}

void editor::InspectorWindow::drawSceneShaderRow(SceneProject* sceneProject, ShaderType shaderType, const char* scenePropertyName, const char* label){
    // Scene default shader: used by every component of this type whose customShader is
    // empty (priority: component shader > scene default > built-in).
    const std::string currentShader = Catalog::getSceneProperty<std::string>(sceneProject->scene, scenePropertyName);

    auto setShader = [&](const std::string& value) {
        Command* shaderCmd = new ScenePropertyCmd<std::string>(project, sceneProject->id, scenePropertyName, value);
        CommandHandle::get(sceneProject->id)->addCommand(shaderCmd);
    };
    const uint32_t sceneId = sceneProject->id;
    const std::string propertyName = scenePropertyName;
    const std::string defaultName = sceneProject->name + " " + label;
    auto onFork = [this, sceneId, shaderType, propertyName, defaultName]() {
        shaderForkDialog.open(project, shaderType, defaultName,
            [this, sceneId, shaderType, propertyName](const std::filesystem::path& directory,
                                                      const std::string& name,
                                                      bool forkIncludes) {
                SceneProject* currentScene = project->getScene(sceneId);
                if (!currentScene || !currentScene->scene) {
                    Backend::getApp().registerAlert("Error", "The scene is no longer available.");
                    return;
                }
                if (!Catalog::getSceneProperty<std::string>(currentScene->scene, propertyName).empty()) {
                    Backend::getApp().registerAlert("Error", "The scene no longer uses the built-in shader for this type.");
                    return;
                }
                commitShaderFork(sceneId, std::make_unique<ForkShaderCmd>(
                    project, currentScene, shaderType, propertyName, directory, name, forkIncludes));
            });
    };

    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::Text("%s", label);
    ImGui::TableSetColumnIndex(1);

    drawLibraryShaderCombo(currentShader, shaderType, setShader, std::string("Edit Shader Files##") + scenePropertyName);
    drawShaderRowContents(currentShader, setShader, onFork, scenePropertyName);
}

void editor::InspectorWindow::drawSceneDefaultShader(SceneProject* sceneProject, ShaderType shaderType, const char* scenePropertyName, const char* label){
    Scene* scene = sceneProject->scene;
    const uint32_t sceneId = sceneProject->id;
    const std::string shader = scene->getDefaultCustomShader(shaderType);
    const ImGuiTableFlags tableFlags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchSame;
    const Catalog::DefaultShaderUse use = shader.empty() ? Catalog::DefaultShaderUse() : Catalog::getDefaultShaderUse(scene, shaderType);

    ImGui::PushID(scenePropertyName);
    if (ImGui::BeginTable("default_shader_table", 2, tableFlags)) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Points").x);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
        drawSceneShaderRow(sceneProject, shaderType, scenePropertyName, label);
        if (!shader.empty()) {
            // who draws with it: a fork that failed everywhere renders the built-in
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(1);
            if (use.users > 0 && use.failed == use.users)
                ImGui::TextDisabled("Shader failed to build");
            else if (use.users == 0)
                ImGui::TextDisabled("Not used by any object");
            else
                ImGui::TextDisabled("Used by %d object%s", use.users, use.users == 1 ? "" : "s");
            drawShaderUniformWarnings(Catalog::getShaderUniformWarnings(use.blocks));
        }
        ImGui::EndTable();
    }
    if (shader.empty()) {
        ImGui::PopID();
        return;
    }

    // the members the objects drawing with it declare (each name once, engine-written first),
    // or the manifest's parameters of a library shader
    std::vector<ShaderUniform> members;
    for (bool reserved : {true, false}) {
        for (const CustomUniformBlock* block : use.blocks) {
            for (const ShaderUniform& uniform : block->members) {
                if (ShaderUniforms::isReserved(uniform.name) != reserved)
                    continue;
                if (std::none_of(members.begin(), members.end(), [&](const ShaderUniform& m) { return m.name == uniform.name; }))
                    members.push_back(uniform);
            }
        }
    }
    std::shared_ptr<const ShaderManifest> manifest = ShaderManifests::get(shader);
    if (manifest && (!manifest->present || manifest->properties.empty()))
        manifest.reset();
    const char* property = Catalog::getDefaultShaderUniformsProperty(shaderType);
    const ShaderUniformValues values = scene->getDefaultShaderUniforms(shaderType);

    ImGui::SeparatorText((shaderHeaderName(shader) + " Properties").c_str());
    if (!manifest && members.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        ImGui::TextWrapped("%s", use.users == 0 ? "Properties show once an object uses this shader"
                                                : "This shader declares no properties (u_vs_customParams / u_fs_customParams)");
        ImGui::PopStyleColor();
        ImGui::PopID();
        return;
    }

    // a discrete change is its own undo step; a drag merges until released
    auto setValues = [&](const ShaderUniformValues& newValues, bool continuous) {
        Command* valuesCmd = new ScenePropertyCmd<ShaderUniformValues>(project, sceneId, property, newValues);
        if (continuous) {
            cmd = valuesCmd;
            CommandHandle::get(sceneId)->addCommand(valuesCmd);
        } else {
            CommandHandle::get(sceneId)->addCommandNoMerge(valuesCmd);
        }
    };
    auto finishDrag = [&]() {
        if (ImGui::IsItemDeactivatedAfterEdit() && cmd) {
            cmd->setNoMerge();
            cmd = nullptr;
        }
    };

    char tableId[48];
    std::snprintf(tableId, sizeof(tableId), "default_shader_properties_%016llx",
                  static_cast<unsigned long long>(shaderMembersKey(members, manifest.get())));
    if (ImGui::BeginTable(tableId, 2, tableFlags)) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getShaderPropertiesLabelSize(members, manifest.get()));
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
        prefabRowProperty.clear();
        if (manifest) {
            for (const ShaderManifestProperty& declared : manifest->properties) {
                ImGui::PushID(("param_" + declared.member).c_str());
                const bool hasValue = ShaderUniforms::has(values, declared.member);
                const Vector4 value = hasValue ? ShaderUniforms::get(values, declared.member) : declared.defaultValue;
                const bool reset = propertyHeader(declared.label.empty() ? declared.member : declared.label, -1, hasValue);
                if (hasValue && ImGui::IsItemHovered())
                    ImGui::SetTooltip("Reset to the shader's default");
                if (reset) {
                    ShaderUniformValues changed = values;
                    ShaderUniforms::remove(changed, declared.member);
                    setValues(changed, false);
                    ImGui::PopID();
                    continue;
                }
                Vector4 edited = value;
                bool continuous = true;
                if (drawShaderPropertyValue(declared, "##scene_param_" + declared.member, value, edited, continuous)) {
                    ShaderUniformValues changed = values;
                    ShaderUniforms::set(changed, declared.member, edited);
                    setValues(changed, continuous);
                }
                finishDrag();
                if (ImGui::IsItemHovered() && !ImGui::IsItemActive())
                    ImGui::SetTooltip("%s\nInherited by every object without a shader of its own", declared.member.c_str());
                ImGui::PopID();
            }
        } else {
            UniformChain chain;
            chain.values = &values;
            for (const ShaderUniform& uniform : members) {
                ImGui::PushID(("uniform_" + uniform.name).c_str());
                Vector4 newValue;
                bool reset = false;
                const bool changed = drawShaderUniformRow(uniform, values, "##scene_uniform_", newValue, 0.0f, &chain, &reset,
                                                          "Reset to the shader's default (zero)");
                if (reset) {
                    ShaderUniformValues next = values;
                    ShaderUniforms::remove(next, uniform.name);
                    setValues(next, false);
                } else if (changed) {
                    ShaderUniformValues next = values;
                    ShaderUniforms::set(next, uniform.name, newValue);
                    setValues(next, true);
                }
                finishDrag();
                ImGui::PopID();
            }
        }

        // values kept from another shader (or set before any object used this one), unused
        ShaderUniformValues used;
        size_t unused = 0;
        for (const auto& value : values) {
            const bool declared = manifest ? manifest->findProperty(value.first) != nullptr
                                           : std::any_of(members.begin(), members.end(), [&](const ShaderUniform& m) { return m.name == value.first; });
            if (declared) used.push_back(value);
            else unused++;
        }
        if (unused > 0 && (manifest || use.users > 0)) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("Unused values (%zu)", unused);
            ImGui::TableSetColumnIndex(1);
            if (ImGui::SmallButton("Remove##unused_values"))
                setValues(used, false);
            ImGui::SetItemTooltip("Values this shader does not declare (kept from another shader)");
        }
        ImGui::EndTable();
    }
    ImGui::PopID();
}

editor::InspectorWindow::PostProcessShader editor::InspectorWindow::resolvePostProcessShader(const PostProcessPass& pass){
    PostProcessShader resolved;

    uint16_t customId = ShaderPool::registerCustomShader(pass.shader);
    resolved.buildFailed = customId != 0 && ShaderPool::isShaderBuildFailed(ShaderType::POSTPROCESS, 0, customId);
    resolved.shader = ShaderPool::get(ShaderType::POSTPROCESS, 0, customId);

    if (!resolved.buildFailed && resolved.shader && resolved.shader->isCreated()){
        resolved.block.resolve(resolved.shader->shaderData, "u_fs_postParams");
    }

    if (!pass.shader.empty()){
        std::shared_ptr<const ShaderManifest> manifest = ShaderManifests::get(pass.shader);
        if (manifest && manifest->present)
            resolved.manifest = manifest;
    }

    return resolved;
}

// widest uniform name the pass declares, so the rows are not truncated to "Shader"
float editor::InspectorWindow::getPostProcessLabelSize(const PostProcessShader& resolved, const PostProcessPass& pass){
    // no reset arrow on these rows, so they only need getLabelSize's half-icon padding
    float width = getLabelSize("Shader", false);
    for (const ShaderUniform& uniform : resolved.block.members){
        const ShaderManifestProperty* property = resolved.manifest ? resolved.manifest->findProperty(uniform.name) : nullptr;
        // a manifest row shows its label and the reset arrow
        if (property && !property->label.empty())
            width = std::max(width, getLabelSize(property->label));
        else
            width = std::max(width, getLabelSize(uniform.name, property != nullptr));
    }
    // the texture slots (drawPostProcessPassFields): the manifest's labels and any set by name
    if (resolved.manifest){
        for (const ShaderManifestTexture& texture : resolved.manifest->textures)
            width = std::max(width, getLabelSize(texture.label.empty() ? texture.uniform : texture.label, false));
    }
    for (const auto& entry : pass.textures)
        width = std::max(width, getLabelSize(entry.first, false));

    return width;
}

void editor::InspectorWindow::drawScenePostProcess(SceneProject* sceneProject){
    const std::vector<PostProcessPass> passes = Catalog::getSceneProperty<std::vector<PostProcessPass>>(sceneProject->scene, "post_process");
    uint32_t sceneId = sceneProject->id;

    // the chain is one scene property, so every edit here commits a modified copy
    auto setPasses = [this, sceneId](const std::vector<PostProcessPass>& value){
        CommandHandle::get(sceneId)->addCommandNoMerge(
            new ScenePropertyCmd<std::vector<PostProcessPass>>(project, sceneId, "post_process", value));
    };

    // resizable: the table's id carries a hash of the pass's members, so a width saved while the
    // shader was still compiling (or before a member was added) never sticks to the new rows
    ImGuiTableFlags tableFlags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchSame;

    for (size_t i = 0; i < passes.size(); i++){
        ImGui::PushID((int)i);

        bool enabled = passes[i].enabled;
        if (ImGui::Checkbox("##pp_enabled", &enabled)){
            std::vector<PostProcessPass> newPasses = passes;
            newPasses[i].enabled = enabled;
            setPasses(newPasses);
        }
        ImGui::SameLine();
        ImGui::Text("Pass %zu", i + 1);

        // same compact icon buttons as the shader row, right aligned on the header
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x / 3.0, ImGui::GetStyle().FramePadding.y / 2.0));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);

        float iconsWidth = ImGui::CalcTextSize(ICON_FA_ARROW_UP).x + ImGui::CalcTextSize(ICON_FA_ARROW_DOWN).x +
                ImGui::CalcTextSize(ICON_FA_TRASH_CAN).x + ImGui::GetStyle().FramePadding.x * 6.0f +
                ImGui::GetStyle().ItemSpacing.x * 2.0f;
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - iconsWidth));

        ImGui::BeginDisabled(i == 0);
        if (ImGui::Button(ICON_FA_ARROW_UP"##pp_up")){
            std::vector<PostProcessPass> newPasses = passes;
            std::swap(newPasses[i], newPasses[i - 1]);
            setPasses(newPasses);
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Move the pass earlier in the chain");

        ImGui::SameLine();
        ImGui::BeginDisabled(i + 1 == passes.size());
        if (ImGui::Button(ICON_FA_ARROW_DOWN"##pp_down")){
            std::vector<PostProcessPass> newPasses = passes;
            std::swap(newPasses[i], newPasses[i + 1]);
            setPasses(newPasses);
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Move the pass later in the chain");

        ImGui::SameLine();
        bool removed = ImGui::Button(ICON_FA_TRASH_CAN"##pp_remove");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Remove the pass");
        if (removed){
            std::vector<PostProcessPass> newPasses = passes;
            newPasses.erase(newPasses.begin() + i);
            setPasses(newPasses);
        }
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar();

        if (removed){
            ImGui::PopID();
            break;
        }

        PostProcessShader resolved = resolvePostProcessShader(passes[i]);

        char passTableId[48];
        std::snprintf(passTableId, sizeof(passTableId), "scene_post_process_pass_table_%016llx",
                      static_cast<unsigned long long>(shaderMembersKey(resolved.block.members, resolved.manifest.get())));
        if (ImGui::BeginTable(passTableId, 2, tableFlags)){
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getPostProcessLabelSize(resolved, passes[i]));
            ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("Shader");
            ImGui::TableSetColumnIndex(1);

            auto setShader = [&](const std::string& value){
                std::vector<PostProcessPass> newPasses = passes;
                newPasses[i].shader = value;
                newPasses[i].uniforms.clear(); // another shader has other members
                // and other textures: keep only the ones the new shader's manifest declares
                // (an old one with a colliding name would be bound silently otherwise)
                std::shared_ptr<const ShaderManifest> manifest = value.empty() ? nullptr : ShaderManifests::get(value);
                auto& textures = newPasses[i].textures;
                textures.erase(std::remove_if(textures.begin(), textures.end(), [&](const std::pair<std::string, Texture>& entry){
                    return !manifest || !manifest->present || !manifest->findTexture(entry.first);
                }), textures.end());
                setPasses(newPasses);
            };
            std::string defaultName = sceneProject->name + " Post " + std::to_string(i + 1);
            auto onFork = [this, sceneId, i, defaultName](){
                shaderForkDialog.open(project, ShaderType::POSTPROCESS, defaultName,
                    [this, sceneId, i](const std::filesystem::path& directory, const std::string& name, bool forkIncludes){
                        SceneProject* currentScene = project->getScene(sceneId);
                        if (!currentScene || !currentScene->scene){
                            Backend::getApp().registerAlert("Error", "The scene is no longer available.");
                            return;
                        }
                        std::vector<PostProcessPass> newPasses = Catalog::getSceneProperty<std::vector<PostProcessPass>>(currentScene->scene, "post_process");
                        if (i >= newPasses.size() || !newPasses[i].shader.empty()){
                            Backend::getApp().registerAlert("Error", "The pass no longer uses the built-in shader.");
                            return;
                        }
                        // the fork writes the files and points the pass at them in one step
                        auto makePropertyCmd = [this, sceneId, i, newPasses](const std::string& forkBase) mutable {
                            newPasses[i].shader = forkBase;
                            return std::make_unique<ScenePropertyCmd<std::vector<PostProcessPass>>>(
                                project, sceneId, "post_process", newPasses);
                        };
                        commitShaderFork(sceneId, std::make_unique<ForkShaderCmd>(
                            project, ShaderType::POSTPROCESS, makePropertyCmd, directory, name, forkIncludes));
                    });
            };

            // the library's post-process shaders (@shader postprocess), a project file, or a fork
            const std::string passId = "post_process_" + std::to_string(i);
            // a fork of the pass's library shader (library:underwater keeps its switch, @role)
            auto onForkLibrary = [this, sceneId, i](const std::string& library){
                std::shared_ptr<const ShaderManifest> manifest = ShaderManifests::get(library);
                const std::string defaultName = (manifest && !manifest->name.empty()) ? manifest->name : ShaderReference::getLibraryName(library);
                shaderForkDialog.open(project, ShaderType::POSTPROCESS, defaultName,
                    [this, sceneId, i, library](const std::filesystem::path& directory, const std::string& name, bool forkIncludes){
                        SceneProject* currentScene = project->getScene(sceneId);
                        if (!currentScene || !currentScene->scene)
                            return;
                        std::vector<PostProcessPass> newPasses = Catalog::getSceneProperty<std::vector<PostProcessPass>>(currentScene->scene, "post_process");
                        if (i >= newPasses.size() || ShaderReference::getBase(newPasses[i].shader) != library)
                            return;
                        // the fork keeps the pass's values (the same members)
                        auto makePropertyCmd = [this, sceneId, i, newPasses](const std::string& forkBase) mutable {
                            newPasses[i].shader = forkBase;
                            return std::make_unique<ScenePropertyCmd<std::vector<PostProcessPass>>>(project, sceneId, "post_process", newPasses);
                        };
                        commitShaderFork(sceneId, std::make_unique<ForkShaderCmd>(project, ShaderType::POSTPROCESS, makePropertyCmd, directory,
                                                                                 name, forkIncludes, library));
                    }, nullptr, library);
            };
            drawLibraryShaderCombo(passes[i].shader, ShaderType::POSTPROCESS, setShader, "Edit Shader Files##" + passId, nullptr, onForkLibrary);
            drawShaderRowContents(passes[i].shader, setShader, onFork, passId);

            drawPostProcessPassFields(sceneProject, passes, i);

            drawPostProcessUniforms(sceneId, passes, i, resolved);

            ImGui::EndTable();
        }

        ImGui::PopID();
    }

    std::string addLabel = ICON_FA_PLUS " Add Pass##scene_post_process";
    if (ImGui::Button(addLabel.c_str(), ImVec2(std::max(0.0f, ImGui::GetContentRegionAvail().x), 0))){
        std::vector<PostProcessPass> newPasses = passes;
        newPasses.push_back(PostProcessPass());
        setPasses(newPasses);
    }
}

void editor::InspectorWindow::drawShaderRowContents(const std::string& currentShader,
                                               const std::function<void(const std::string&)>& setShader,
                                               const std::function<void()>& onFork,
                                               const std::string& idSuffix){
    const std::filesystem::path projectPath = project->getProjectPath();

    // The .vert/.frag entry points either share a base name (stored as "shaders/mesh")
    // or live in separate files (stored as "shaders/mesh.vert|shaders/other.frag").
    // a library shader ("library:<name>") lives in the engine: no project file to open
    const bool library = ShaderReference::isLibrary(currentShader);
    // (project-relative files; an assets-relative fork path resolves under the assets directory)
    const Util::CustomShaderPaths paths = library ? Util::CustomShaderPaths() : project->resolveCustomShaderFiles(currentShader);
    const bool hasCustom = !currentShader.empty();
    const bool separate = !library && Util::isSeparateCustomShader(currentShader);
    const bool vertExists = hasCustom && !library && std::filesystem::exists(projectPath / paths.vert);
    const bool fragExists = hasCustom && !library && std::filesystem::exists(projectPath / paths.frag);
    const std::string popupName = "Edit Shader Files##" + idSuffix;

    auto openRelative = [&](const std::string& rel) {
        if (CodeEditor* codeEditor = Backend::getApp().getCodeEditor())
            codeEditor->openFile((projectPath / rel).string(), true);
    };
    // Both .vert and .frag (sharing a base name) are required; store the base path.
    auto useExistingBase = [&](const std::string& base) {
        bool hasVert = std::filesystem::exists(projectPath / (base + ".vert"));
        bool hasFrag = std::filesystem::exists(projectPath / (base + ".frag"));
        if (!hasVert || !hasFrag) {
            Backend::getApp().registerAlert("Error", "A custom shader needs both a .vert and a .frag file with the same base name.");
            return;
        }
        setShader(base);
    };

    if (!hasCustom)
        ImGui::TextDisabled("Built-in");
    else if (library){
        std::shared_ptr<const ShaderManifest> manifest = ShaderManifests::get(currentShader);
        if (manifest && !manifest->name.empty())
            ImGui::TextWrapped("%s (%s)", manifest->name.c_str(), currentShader.c_str());
        else
            ImGui::TextWrapped("%s", currentShader.c_str());
        if (manifest && !manifest->description.empty() && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", manifest->description.c_str());
    }else if (separate)
        ImGui::TextWrapped("%s, %s", paths.vert.c_str(), paths.frag.c_str());
    else
        ImGui::TextWrapped("%s", currentShader.c_str());

    // Icon row mirrors the ScriptComponent open-file buttons: fork, edit files,
    // open .vert, open .frag, reset to built-in.
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x / 3.0, ImGui::GetStyle().FramePadding.y / 2.0));

    ImGui::BeginDisabled(hasCustom);
    if (ImGui::Button((std::string(ICON_FA_CODE_FORK "##fork_") + idSuffix).c_str()) && onFork)
        onFork();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Fork the built-in shader into this project");
    ImGui::EndDisabled();

    ImGui::SameLine();
    if (ImGui::Button((std::string(ICON_FA_PEN_TO_SQUARE "##edit_") + idSuffix).c_str()))
        ImGui::OpenPopup(popupName.c_str());
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Pick the .vert and .frag files (they can have different names)");

    ImGui::SameLine();
    ImGui::BeginDisabled(!vertExists);
    if (ImGui::Button((std::string(ICON_FA_FILE_CODE "##open_vert_") + idSuffix).c_str()))
        openRelative(paths.vert);
    if (ImGui::IsItemHovered()) {
        if (vertExists)
            ImGui::SetTooltip("Open %s", paths.vert.c_str());
        else if (library)
            ImGui::SetTooltip("A library shader is part of the engine");
        else if (hasCustom)
            ImGui::SetTooltip("Vertex shader file not found");
        else
            ImGui::SetTooltip("Open vertex shader");
    }
    ImGui::EndDisabled();

    ImGui::SameLine();
    ImGui::BeginDisabled(!fragExists);
    if (ImGui::Button((std::string(ICON_FA_FILE_LINES "##open_frag_") + idSuffix).c_str()))
        openRelative(paths.frag);
    if (ImGui::IsItemHovered()) {
        if (fragExists)
            ImGui::SetTooltip("Open %s", paths.frag.c_str());
        else if (library)
            ImGui::SetTooltip("A library shader is part of the engine");
        else if (hasCustom)
            ImGui::SetTooltip("Fragment shader file not found");
        else
            ImGui::SetTooltip("Open fragment shader");
    }
    ImGui::EndDisabled();

    ImGui::SameLine();
    ImGui::BeginDisabled(!hasCustom);
    if (ImGui::Button((std::string(ICON_FA_XMARK "##reset_") + idSuffix).c_str()))
        setShader("");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Reset to the built-in shader");
    ImGui::EndDisabled();

    ImGui::PopStyleVar();

    drawShaderFilesPopup(popupName, setShader, paths.vert, paths.frag);

    // Drag-drop an existing .vert/.frag from the resources window.
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files")) {
            std::vector<std::string> receivedStrings = editor::Util::getStringsFromPayload(payload);
            if (!receivedStrings.empty() && Util::isShaderFile(receivedStrings[0])) {
                std::error_code ec;
                std::filesystem::path relPath = std::filesystem::relative(receivedStrings[0], projectPath, ec);
                // store the base path without the .vert/.frag extension
                if (!ec && !relPath.empty() && *relPath.begin() != "..") {
                    useExistingBase((relPath.parent_path() / relPath.stem()).generic_string());
                }
            }
        }
        ImGui::EndDragDropTarget();
    }
}

// Popup that lets the user pick the .vert and .frag entry points independently (so they
// can use differently-named files). Applying stores the result via Util::makeCustomShader,
// collapsing to the shared-base shorthand when both files share a <base>.vert/.frag.
// popupName must be unique within the window (several shader rows can share it).
void editor::InspectorWindow::drawShaderFilesPopup(const std::string& popupName, const std::function<void(const std::string&)>& setShader, const std::string& currentVert, const std::string& currentFrag){
    const std::filesystem::path projectPath = project->getProjectPath();

    ImGui::SetNextWindowSizeConstraints(ImVec2(25 * ImGui::GetFontSize(), 0), ImVec2(FLT_MAX, FLT_MAX));
    if (!ImGui::BeginPopup(popupName.c_str()))
        return;

    static std::string vertEdit;
    static std::string fragEdit;
    if (ImGui::IsWindowAppearing()) {
        vertEdit = currentVert;
        fragEdit = currentFrag;
    }

    ImGui::Text("Edit Shader Files");
    ImGui::Separator();

    float secondColSize = 18 * ImGui::GetFontSize();
    float openBtnWidth = ImGui::CalcTextSize(ICON_FA_FOLDER_OPEN).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    float clearBtnWidth = ImGui::CalcTextSize(ICON_FA_XMARK).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    float btnSpacing = ImGui::GetStyle().ItemSpacing.x;

    bool changed = false;

    // Picks a shader file of the required extension into the given slot.
    auto pickSlot = [&](std::string& slotRel, const char* requiredExt) {
        std::filesystem::path startDir = projectPath;
        const std::string nearby = !slotRel.empty() ? slotRel
                                  : (!currentVert.empty() ? currentVert : currentFrag);
        if (!nearby.empty()) {
            const std::filesystem::path parent = (projectPath / nearby).parent_path();
            if (std::filesystem::is_directory(parent))
                startDir = parent;
        }
        std::string selected = FileDialogs::openFileDialog(startDir.string(), FILE_DIALOG_SHADER);
        if (selected.empty())
            return;

        std::string ext = std::filesystem::path(selected).extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
        if (ext != requiredExt) {
            Backend::getApp().registerAlert("Error", std::string("Select a ") + requiredExt + " file.");
            return;
        }
        std::error_code ec;
        std::filesystem::path rel = std::filesystem::relative(selected, projectPath, ec);
        if (ec || rel.empty() || *rel.begin() == "..") {
            Backend::getApp().registerAlert("Error", "Shader file must be inside the project directory.");
            return;
        }
        slotRel = rel.generic_string();
        changed = true;
    };

    auto slotRow = [&](const char* label, std::string& slotRel, const char* requiredExt, const char* idSuffix) {
        propertyHeader(label, secondColSize);
        ImGui::SetNextItemWidth(secondColSize - openBtnWidth - clearBtnWidth - btnSpacing * 2.0f);

        char buffer[256];
        strncpy(buffer, slotRel.c_str(), sizeof(buffer) - 1);
        buffer[sizeof(buffer) - 1] = '\0';
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        ImGui::InputText((std::string("##shader_slot_") + idSuffix).c_str(), buffer, sizeof(buffer), ImGuiInputTextFlags_ReadOnly);
        ImGui::PopStyleColor();
        if (!slotRel.empty() && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", slotRel.c_str());

        ImGui::SameLine();
        if (ImGui::Button((std::string(ICON_FA_FOLDER_OPEN "##pick_") + idSuffix).c_str()))
            pickSlot(slotRel, requiredExt);
        ImGui::SameLine();
        ImGui::BeginDisabled(slotRel.empty());
        if (ImGui::Button((std::string(ICON_FA_XMARK "##clear_") + idSuffix).c_str())) {
            slotRel.clear();
            changed = true;
        }
        ImGui::EndDisabled();
    };

    // the popup is its own window, so a fixed table name cannot collide
    ImGui::PushItemWidth(-1);
    ImGui::BeginTable("table_edit_shader_files", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV);
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Fragment File"));
    ImGui::TableSetupColumn("Value");
    slotRow("Vertex File", vertEdit, ".vert", "vert");
    slotRow("Fragment File", fragEdit, ".frag", "frag");
    endTable();

    bool bothEmpty = vertEdit.empty() && fragEdit.empty();
    bool bothSet = !vertEdit.empty() && !fragEdit.empty();
    if (!bothEmpty && !bothSet)
        ImGui::TextDisabled("Set both a vertex and a fragment file.");

    // A shader needs both entry points, so a half-filled pair waits for the other slot.
    if (changed && (bothEmpty || bothSet)) {
        std::string newValue = bothEmpty ? std::string() : Util::makeCustomShader(vertEdit, fragEdit);
        std::string currentValue = (currentVert.empty() || currentFrag.empty()) ? std::string() : Util::makeCustomShader(currentVert, currentFrag);
        if (newValue != currentValue) {
            setShader(newValue);
        }
    }

    ImGui::EndPopup();
}

void editor::InspectorWindow::drawSceneSSAO(SceneProject* sceneProject, ImGuiTableFlags tableFlags) {
    // The tab still belongs to the scene that started Play. The Inspector can
    // point at either that scene or the replacement selected in the Hierarchy.
    const uint32_t playing = project->getPlaySessionSceneId();
    if (playing != NULL_PROJECT_SCENE && sceneProject->id != playing && project->getReplacingMainScene(playing) == sceneProject) {
        sceneProject = project->getScene(playing);
        if (!sceneProject) return;
    }
    const auto& rendered = SSAOViews::source(*project, *sceneProject);
    if (!rendered.scene || (rendered.sceneType != SceneType::SCENE_3D && rendered.scene->getLightState() == LightState::OFF)) return;
    const char* heading = "Screen Space Ambient Occlusion (SSAO)";
    if (ImGui::CalcTextSize(heading).x + ImGui::GetStyle().SeparatorTextPadding.x * 2.0f > ImGui::GetContentRegionAvail().x) {
        ImGui::Separator();
        ImGui::TextWrapped("%s", heading);
    } else {
        ImGui::SeparatorText(heading);
    }
    if (&rendered != sceneProject) {
        ImGui::TextWrapped("Playing %s (read-only). Stop Play and open that scene to edit AO.", rendered.name.c_str());
        drawSceneSSAOPreview(*sceneProject, rendered);
        return;
    }
    Scene* scene = sceneProject->scene;
    if (!ImGui::BeginTable("scene_ssao_settings_table", 2, tableFlags)) return;
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Debug View") + ImGui::GetStyle().FramePadding.x * 2.0f);
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
    using Input = ScenePropertyInputType;
    drawScenePropertyRow<bool>(sceneProject, "ssao_enabled", "Enabled", Input::Checkbox, -1, 0, 1,
        "Darken contacts on Lit surfaces from the geometry visible to the camera. Off skips the screen AO passes.");
    if (!scene->isSSAOEnabled()) {
        ImGui::EndTable();
        editor::inspectorwindow::inspectorBakedAOButton();
        return;
    }

    // Keep out-of-range Classic values intact until the artist chooses to change them.
    const bool canSwitch = scene->getSSAOMethod() == SSAOMethod::CORTAO ||
        (std::isfinite(scene->getSSAORadius()) && scene->getSSAORadius() > 0.0f &&
         std::isfinite(scene->getSSAOIntensity()) && scene->getSSAOIntensity() > 0.0f);
    ImGui::BeginDisabled(!canSwitch);
    drawScenePropertyRow<SSAOMethod>(sceneProject, "ssao_method", "Method", Input::Combo, -1, 0, 1,
        "Classic preserves the original shading. Try CORTAO for thin geometry and angled contacts. Switching keeps each method's settings.");
    ImGui::EndDisabled();
    drawScenePropertyRow<float>(sceneProject, "ssao_radius", "Radius", Input::SliderFloat, -1, 0.05f, 2.0f,
        "Reach in world units. Larger values include more distant geometry. Double-click to enter an exact distance.");
    drawScenePropertyRow<float>(sceneProject, "ssao_intensity", "Intensity", Input::SliderFloat, -1, 0.1f, 4.0f,
        "Strength of contact shading. Raise it for darker creases.");
    const bool cortao = scene->getSSAOMethod() == SSAOMethod::CORTAO;
    if (cortao) {
        drawScenePropertyRow<SSAOQuality>(sceneProject, "ssao_quality", "Quality", Input::Combo, -1, 0, 1,
            "Low, Medium and High take 8, 12 and 16 geometry samples per pixel. Higher settings can reduce noise and cost more GPU time.");
    } else {
        drawScenePropertyRow<float>(sceneProject, "ssao_bias", "Bias", Input::SliderFloat, -1, 0, 0.1f,
            "Increase to reduce self-shadowing on flat surfaces. Too much can erase fine contacts.");
    }
    drawScenePropertyRow<SSAOCombine>(sceneProject, "ssao_combine", "Combine", Input::Combo, -1, 0, 1,
        "Multiply layers screen AO over material and vertex AO. Minimum keeps the darker visibility where they overlap.");
    drawScenePropertyRow<bool>(sceneProject, "ssao_debug", "Debug View", Input::Checkbox, -1, 0, 1,
        "Show filtered screen AO on receiving Lit surfaces. This unsaved setting records undo. Use Inspect AO to see the full buffer without editing the scene.");
    ImGui::EndTable();
    if (!canSwitch) textfit::wrappedColored(Theme::Colors::WarningText, "Set Radius and Intensity above zero to use CORTAO.");

    if (cortao && ImGui::TreeNodeEx("Advanced##ssao_advanced", ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_NoTreePushOnOpen)
        && ImGui::BeginTable("scene_ssao_advanced", 2, tableFlags)) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Temporal Filtering") + ImGui::GetStyle().FramePadding.x * 2.0f);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
        drawScenePropertyRow<bool>(sceneProject, "ssao_bent_normals", "Bent Normals", Input::Checkbox, -1, 0, 1,
            "Steer diffuse environment lighting toward open directions. Storing those directions uses more memory.");
        drawScenePropertyRow<bool>(sceneProject, "ssao_temporal", "Temporal Filtering", Input::Checkbox, -1, 0, 1,
            "Reuse earlier frames during camera motion to reduce shimmer. Check moving edges for trails.");
        drawScenePropertyRow<bool>(sceneProject, "ssao_half_resolution", "Half Resolution", Input::Checkbox, -1, 0, 1,
            "Estimate AO at half width and height, then resolve at full size. Fine contacts may soften.");
        drawScenePropertyRow<bool>(sceneProject, "ssao_depth_pyramid", "Depth Pyramid", Input::Checkbox, -1, 0, 1,
            "Build smaller depth images for distant samples. Extra passes may outweigh the savings at small radii.");
        ImGui::EndTable();
    }

    drawSceneSSAOPreview(*sceneProject, rendered);
    editor::inspectorwindow::inspectorBakedAOButton();
}

// the rows InspectorShadows.cpp draws
template void editor::InspectorWindow::drawScenePropertyRow<float>(SceneProject*, const std::string&, const char*, ScenePropertyInputType, float, float, float, const std::string&);

template void editor::InspectorWindow::drawScenePropertyRow<bool>(SceneProject*, const std::string&, const char*, ScenePropertyInputType, float, float, float, const std::string&);

template void editor::InspectorWindow::drawScenePropertyRow<ShadowQuality>(SceneProject*, const std::string&, const char*, ScenePropertyInputType, float, float, float, const std::string&);
