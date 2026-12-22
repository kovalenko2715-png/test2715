// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "Log.h"
#include "animation/ModelWear.h"
#include "animation/ModelWearEdit.h"
#include "component/AnimatorComponent.h"
#include "util/CppIdentifier.h"
#include "util/TextFit.h"
#include "TerrainQualityPanel.h"
#include "lighting/ExtractSun.h"
#include "lighting/LightModeRules.h"
#include "shortcuts/CommandCatalog.h"
#include "Engine.h"
#include "mcp/TerrainMaterialInfo.h"
#include "animation/BoneOverlay.h"
#include "pixelart/PixelArtAssign.h"
#include "window/BitmapFontInspector.h"
#include "recorder/InputRecordingInspector.h"
#include "pixelart/PixelPerfectEditor.h"
#include "animation/AnimatorEditorHooks.h"
#include "graph/GraphEditorHooks.h"
#include "component/RectTransformComponent.h"
#include "component/CameraComponent.h"
#include "component/ShadowCaster2DComponent.h"
#include "component/Transform.h"
#include "pool/ShaderPool.h"
#include "subsystem/UISystem.h"
#include "subsystem/RenderSystem.h"
#include "component/CanvasGroupComponent.h"
#include "component/SpriteComponent.h"
#include "component/TilemapComponent.h"
#include "component/InputFieldComponent.h"
#include "component/LayoutGroupComponent.h"
#include "component/TextEffectComponent.h"
#include "component/TitleArtRendererComponent.h"
#include "EditorModal.h"
#include "window/TerrainEditWindow.h"
#include "terrainworld/TerrainWorldPanel.h"
#include "component/TerrainWorldComponent.h"
#include "window/dialog/RagdollWizardDialog.h"
#include "InspectorWindow.h"
#include "component/MeshComponent.h"
#include "component/TerrainComponent.h"

#include "audio/SoundDrop.h"
#include "window/SoundBrowserWindow.h"
#include "reflect/Reflect.h"
#include "reflect/Enums.h"
#include "util/EditorScripts.h"
#include "widget/ColorPickerWindow.h"
#include "widget/CurveField.h"
#include "widget/GradientField.h"
#include "util/NumericExpression.h"
#include "profiler/Profile.h"
#include "command/PlayChangeReview.h"
#include "command/type/RemovePreservedComponentCmd.h"
#include "command/type/SceneStringTablesCmd.h"
#include "StreamPreserved.h"
#include "DocumentFile.h"
#include "window/CanvasScalerFields.h"
#include "shader/ShaderGlobals.h"
#include "SceneWindow.h"
#include "script/ScriptRuntime.h"

#include "imgui_internal.h"

#include "util/Util.h"
#include "util/Fnv.h"
#include "util/UIUtils.h"
#include "util/FileDialogs.h"
#include "asset/MeshAssetFiles.h"
#include "script/ScriptScheduler.h"
#include "util/FileUtils.h"
#include "window/CodeEditor.h"
#include "window/ScriptValueEditor.h"
#include "subsystem/UIDocumentSystem.h"
#include "subsystem/RenderSystem.h"
#include "component/ButtonComponent.h"
#include "htmlui/HtmlUiImportPanel.h"
#include "util/EntityPayload.h"
#include "util/CameraTextureLink.h"
#include "util/FluidTextureLink.h"
#include "util/VideoTextureLink.h"
#include "component/VideoPlayerComponent.h"
#include "util/FluidEditorTools.h"
#include "util/UIProbe.h"
#include "procmat/ProceduralBake.h"
#include "util/ScriptAttach.h"
#include "util/ScriptFieldInfo.h"
#include "scenetool/ReferencePickTool.h"
#include "window/InspectorReferencedBy.h"
#include "component/ScriptComponent.h"
#include "util/ProjectChecks.h"
#include "search/SearchScorer.h"
#include "component/FluidSimulationComponent.h"
#include "external/IconsFontAwesome6.h"
#include "command/CommandHandle.h"
#include "command/type/PropertyCmd.h"
#include "command/type/MultiPropertyCmd.h"
#include "command/type/CreateEntityCmd.h"
#include "lattice/LatticeEditorOps.h"
#include "lattice/LatticeSolver.h"
#include "command/type/UnlinkMaterialCmd.h"
#include "command/type/LinkMaterialCmd.h"
#include "command/type/EntityNameCmd.h"
#include "command/type/EntityStateCmd.h"
#include "command/type/SceneNameCmd.h"
#include "command/type/MeshChangeCmd.h"
#include "command/type/ModelClearCmd.h"
#include "command/type/ModelLoadCmd.h"
#include "command/type/SetMainCameraCmd.h"
#include "command/type/AddComponentCmd.h"
#include "command/type/AudioSourceSlotCmd.h"
#include "component/AudioSourceComponent.h"
#include "object/sound/AudioSourceSlots.h"
#include "command/type/RemoveComponentCmd.h"
#include "command/type/ComponentToPrefabSharedCmd.h"
#include "command/type/ComponentValuesCmd.h"
#include "command/type/AtmospherePresetCmd.h"
#include "command/type/LinkFogProfileCmd.h"
#include "render/AtmosphereDiagnostics.h"
#include "render/AtmospherePresets.h"
#include "render/FogProfile.h"
#include "render/RenderUtil.h"
#include "render/SSAOFrameStats.h"
#include "render/SSAOViews.h"
#include "render/SystemRender.h"
#include "device/QualityResolver.h"
#include "window/profiler/FrameDebuggerWindow.h"
#include "util/EntityClipboard.h"
#include "command/type/ForkShaderCmd.h"
#include "shader/ShaderManifest.h"
#include "command/type/ScenePropertyCmd.h"
#include "util/Color.h"
#include "util/LightPhotometry.h"
#include "render/SceneRender2D.h"
#include "render/CapsuleShadows.h"
#include "component/CapsuleShadowCasterComponent.h"
#include "window/ProjectWindow.h"
#include "window/HierarchyWindow.h"
#include "App.h"
#include "Backend.h"
#include "Theme.h"
#include "Platform.h"
#include "Screen.h"
#include "window/DeviceProfiles.h"
#include "Widgets.h"
#include "audio/AudioMixer.h"
#include "pool/SoundPool.h"
#include "component/ActionComponent.h"
#include "component/AudioSnapshotComponent.h"
#include "component/AlphaTweenComponent.h"
#include "component/AnimationComponent.h"
#include "component/BoneComponent.h"
#include "component/InstancedMeshComponent.h"
#include "component/ColorTweenComponent.h"
#include "component/KeyframeTracksComponent.h"
#include "component/PositionTweenComponent.h"
#include "component/RotateTracksComponent.h"
#include "component/RotationTweenComponent.h"
#include "component/ScaleTweenComponent.h"
#include "component/ScaleTracksComponent.h"
#include "component/TweenComponent.h"
#include "component/TranslateTracksComponent.h"
#include "component/MorphTracksComponent.h"
#include "component/ParticleSystemComponent.h"
#include "component/LineRendererComponent.h"
#include "component/PointsComponent.h"
#include "component/PolygonComponent.h"
#include "component/MeshPolygonComponent.h"
#include "component/PanelComponent.h"
#include "util/SHA1.h"
#include "util/ProjectUtils.h"
#include "util/NormalMapTilt.h"
#include "Stream.h"
#include "Out.h"
#include "subsystem/ActionSystem.h"
#include "subsystem/PhysicsSystem.h"
#include "audio/AudioCapture.h"
#include "subsystem/AudioSystem.h"
#include "pose/PoseAnimatorRuntime.h"
#include "pose/PoseInspectorHooks.h"
#include "window/InspectorVatBake.h"
#include "window/SpriteNormalsEntry.h"
#include "pose/PoseEditSession.h"
#include "animation/PreviewOwner.h"
#include "animation/ClipRecordHooks.h"
#include "animation/PropertyBindings.h"
#include "command/type/MorphWeightsCmd.h"
#include "window/InspectorWindowClips.h"
#include "component/AnimationPlayerComponent.h"
#include "action/Action.h"
#include "pool/TexturePool.h"
#include "pixelart/aseprite/AsepriteEditorHooks.h"
#include "pixelart/aseprite/AsepriteSpriteSetup.h"
#include "sprite/SpriteSheetPool.h"
#include "subsystem/MeshSystem.h"
#include "sprite/SpriteSheetSources.h"
#include "window/SpriteAtlasInspector.h"
#include "command/CommandHistory.h"
#include "yaml-cpp/yaml.h"
#include "soloud.h"
#include "soloud_wav.h"

#include <cstddef>
#include <optional>
#include <cmath>
#include <string_view>
#include <map>
#include <type_traits>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <cctype>
#include <cfloat>
#include "util/EntityLabels.h"
#include "util/TextureLabels.h"

#include <algorithm>
#include <unordered_set>
#include <memory>

#include "Catalog.h"
#include "Project.h"
#include "command/type/DeleteEntityCmd.h"
#include "component/GridComponent.h"
#include "component/TilemapLayerComponent.h"
#include "subsystem/TilemapSystem.h"
#include "tilemap/CreateTilemap.h"
#include "tilemap/TilemapMeshAccess.h"
#include "tilemap/TilemapBrush.h"
#include "tilemap/TilemapCellsCmd.h"
#include "tilemap/TilemapConvert.h"
#include "tilemap/TilemapSceneTools.h"
#include "tilemap/TilesetPool.h"
#include "tilemap/import/LevelImportApply.h"
#include "tilemap/import/TilemapImportApply.h"
#include "imgui.h"
#include <set>
#include <string>
#include <vector>

#include "InspectorWindowHelpers.h"

using namespace jasperengine;

// Redraws the component a dropped texture belongs to, used when a preview is undone.
static void markTextureUpdate(Scene* scene, Entity entity, editor::ComponentType componentType, const std::string& property) {
    // the row's own update flags redraw any component (a Button's state textures included)
    const editor::PropertyData prop = editor::Catalog::findProperty(scene, entity, componentType, property);
    if (prop.ref && prop.updateFlags) {
        editor::Catalog::updateEntity(scene, entity, prop.updateFlags & ~(uint64_t)editor::UpdateFlags_SceneWide);
    }
    if (componentType == editor::ComponentType::MeshComponent) {
        MeshComponent& mesh = scene->getComponent<MeshComponent>(entity);
        for (unsigned int i = 0; i < mesh.numSubmeshes; i++) {
            mesh.submeshes[i].needUpdateTexture = true;
        }
    }
    if (componentType == editor::ComponentType::UIComponent) {
        scene->getComponent<UIComponent>(entity).needUpdateTexture = true;
    }
    if (componentType == editor::ComponentType::SkyboxComponent) {
        scene->getComponent<SkyboxComponent>(entity).needUpdateTexture = true;
    }
}

// the dropdowns of the component enums: their reflection tables' labels and Inspector order
// (editor/reflect/Enums.cpp)
static std::vector<editor::EnumEntry>& entriesPrimitiveType = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kPrimitiveType);
static std::vector<editor::EnumEntry>& entriesMaterialAlphaMode = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kMaterialAlphaMode);
static std::vector<editor::EnumEntry>& entriesMaterialEmissionGI = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kMaterialEmissionGI);
static std::vector<editor::EnumEntry>& entriesLightProbeUsage = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kLightProbeUsage);
static std::vector<editor::EnumEntry>& entriesPivotPreset = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kPivotPreset);
static std::vector<editor::EnumEntry>& entriesSpriteDrawMode = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kSpriteDrawMode);
static std::vector<editor::EnumEntry>& entriesCullingMode = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kCullingMode);
static std::vector<editor::EnumEntry>& entriesLodFadeMode = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kLodFadeMode);
static std::vector<editor::EnumEntry>& entriesFogType = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kFogType);
static std::vector<editor::EnumEntry>& entriesFogColorMode = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kFogColorMode);
static std::vector<editor::EnumEntry>& entriesReflectionProbeMode = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kReflectionProbeMode);
static std::vector<editor::EnumEntry>& entriesReflectionProbeUpdateMode = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kReflectionProbeUpdateMode);
static std::vector<editor::EnumEntry>& entriesCameraType = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kCameraType);
static std::vector<editor::EnumEntry>& entriesTransparencyMode = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kTransparencyMode);
static std::vector<editor::EnumEntry>& entriesCapsuleCastShadows = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kCapsuleCastShadows);
static std::vector<editor::EnumEntry>& entriesCapsuleDirection = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kCapsuleDirection);
// render-target framebuffers have no mipmaps, so only the non-mipmap filters apply
static std::vector<editor::EnumEntry>& entriesCameraUpdateMode = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kCameraUpdateMode);
static std::vector<editor::EnumEntry>& entriesAudioAttenuation = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kAudioSourceAttenuation);
static std::vector<editor::EnumEntry>& entriesUIDocumentRenderMode = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kUIDocumentRenderMode);
static std::vector<editor::EnumEntry>& entriesUIDocumentUpdateMode = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kUIDocumentUpdateMode);
static std::vector<editor::EnumEntry>& entriesAudioState = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kAudioSourceState);

// the AudioSource Load Type row (audio-mixer; drawAudioComponent)
static std::vector<editor::EnumEntry> entriesAudioLoadType = {
    { (int)AudioLoadType::Auto, "Auto" },
    { (int)AudioLoadType::DecompressOnLoad, "Decompress On Load" },
    { (int)AudioLoadType::CompressedInMemory, "Compressed In Memory" },
    { (int)AudioLoadType::Streaming, "Streaming" }
};
static std::vector<int> cascadeValues = { 1, 2, 3, 4, 5, 6 };
// reflection probe captures are clamped to [16, 1024] in RenderSystem
static std::vector<int> probeResolutionValues = { 16, 32, 64, 128, 256, 512, 1024 };

std::vector<editor::InspectorWindow::DirtyMaterialEntry> editor::InspectorWindow::dirtyMaterials;

bool editor::InspectorWindow::lastHeaderRowClicked() {
    ImVec2 min = ImGui::GetItemRectMin();
    ImVec2 max = ImGui::GetItemRectMax();
    max.x = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;

    return ImGui::IsMouseHoveringRect(min, max) && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
}

void editor::InspectorWindow::markMaterialDirty(unsigned int sceneId, Entity entity, int submeshIndex, const std::string& relativePath) {
    for (auto& entry : dirtyMaterials) {
        if (entry.sceneId == sceneId && entry.entity == entity && entry.submeshIndex == submeshIndex) {
            entry.timer = 0.0f;
            entry.relativePath = relativePath;
            return;
        }
    }

    dirtyMaterials.push_back({sceneId, entity, submeshIndex, relativePath, 0.0f});
}

void editor::InspectorWindow::writeDirtyMaterial(const DirtyMaterialEntry& entry) {
    SceneProject* sp = project->getScene(entry.sceneId);
    if (!sp || !sp->scene) {
        return;
    }

    MeshComponent* mesh = sp->scene->findComponent<MeshComponent>(entry.entity);
    if (!mesh || entry.submeshIndex >= mesh->numSubmeshes) {
        return;
    }

    Material& material = mesh->submeshes[entry.submeshIndex].material;
    std::filesystem::path absolutePath = project->getProjectPath() / entry.relativePath;

    try {
        std::string error;
        const SaveResult saved = project->writeMaterialFile(entry.relativePath, material, DegradedSavePolicy::Refuse, &error);
        if (saved == SaveResult::RefusedDegraded) {
            // the editor's lossy-save modal decides (Save Anyway writes it)
            DegradedSaveRequest request;
            request.documentName = absolutePath.filename().string();
            request.path = entry.relativePath;
            const LoadReport report = DocumentFiles::materialFileReport(absolutePath);
            for (const LoadIssue& issue : report.issues) {
                if (issue.fate == LoadIssueFate::Dropped) request.dropped.push_back(issue);
            }
            Project* owner = project;
            const std::filesystem::path relativePath = entry.relativePath;
            const Material copy = material;
            request.saveAnyway = [owner, relativePath, copy]() {
                owner->writeMaterialFile(relativePath, copy, DegradedSavePolicy::SaveAnyway);
            };
            editor::getEditorHost().confirmDegradedSave(request);
        }
        if (saved == SaveResult::Saved) {

            // the other submeshes linked to the file follow through the hot reload (the
            // save is the editor's own write, delivered to it: S05 R10)
            project->linkMaterialFile(entry.sceneId, entry.entity, entry.submeshIndex, entry.relativePath);

            if (ProjectWindow* projectWindow = Backend::getApp().getProjectWindow()) {
                projectWindow->notifyResourceFileChanged(absolutePath);
            }
        } else {
            Out::error("Failed to write linked material file '%s'", absolutePath.string().c_str());
        }
    } catch (const std::exception& e) {
        Out::error("Error saving linked material file '%s': %s", absolutePath.string().c_str(), e.what());
    }
}

void editor::InspectorWindow::flushDirtyMaterials(float deltaTime) {
    if (dirtyMaterials.empty()) {
        return;
    }

    auto it = dirtyMaterials.begin();
    while (it != dirtyMaterials.end()) {
        it->timer += deltaTime;
        if (it->timer < materialWriteDelaySec) {
            ++it;
            continue;
        }

        writeDirtyMaterial(*it);

        it = dirtyMaterials.erase(it);
    }
}

// The scene is about to go away, so write its pending edits without waiting out the debounce
void editor::InspectorWindow::flushDirtyMaterialsForScene(uint32_t sceneId) {
    auto it = dirtyMaterials.begin();
    while (it != dirtyMaterials.end()) {
        if (it->sceneId != sceneId) {
            ++it;
            continue;
        }

        writeDirtyMaterial(*it);

        it = dirtyMaterials.erase(it);
    }
}

std::string editor::InspectorWindow::formatPropertyLabelValue(const PropertyData& prop) {
    if (!prop.ref) {
        return "-";
    }

    char buffer[64];
    switch (prop.type) {
        case PropertyType::Bool:
            return (*static_cast<bool*>(prop.ref)) ? "true" : "false";
        case PropertyType::Float:
            snprintf(buffer, sizeof(buffer), "%.3f", *static_cast<float*>(prop.ref));
            return buffer;
        case PropertyType::Double:
            snprintf(buffer, sizeof(buffer), "%.3f", *static_cast<double*>(prop.ref));
            return buffer;
        case PropertyType::Int:
            return std::to_string(*static_cast<int*>(prop.ref));
        case PropertyType::UInt:
            return std::to_string(*static_cast<unsigned int*>(prop.ref));
        case PropertyType::Entity:
        case PropertyType::EntityReference:
            return std::to_string(*static_cast<Entity*>(prop.ref));
        case PropertyType::String:
            return *static_cast<std::string*>(prop.ref);
        case PropertyType::Asset:
            return static_cast<AssetRef*>(prop.ref)->path;
        case PropertyType::Shader:
            return static_cast<ShaderRef*>(prop.ref)->path;
        case PropertyType::Font:
            return static_cast<FontArray*>(prop.ref)->front();
        case PropertyType::Ease: {
            EaseType type = static_cast<Ease*>(prop.ref)->getType();
            for (const auto& entry : editor::inspectorwindow::entriesEaseType) {
                if (entry.value == static_cast<int>(type)) {
                    return entry.name;
                }
            }
            return "Ease";
        }
        default:
            return "-";
    }
}

editor::InspectorWindow::InspectorWindow(Project* project){
    this->project = project;
    this->sceneWindow = nullptr;
    this->cmd = nullptr;

    this->windowOpen = true;
    this->focusRequested = false;
    this->finishProperty = false;
}

void editor::InspectorWindow::setSceneWindow(SceneWindow* sceneWindow){
    this->sceneWindow = sceneWindow;
}

void editor::InspectorWindow::setOpen(bool open){
    if (open){
        if (!windowOpen){
            focusRequested = true;
        }
        windowOpen = true;
        return;
    }

    if (windowOpen) {
        stopTransientPreviews();
    }

    windowOpen = false;
    focusRequested = false;
    nameFocusFrames = 0;
}

// F2: edit the name of what the window shows — a single entity, or the main scene
void editor::InspectorWindow::focusNameInput(){
    uint32_t sceneId = project->getSelectedSceneForProperties();
    if (!project->getScene(sceneId)) sceneId = project->getSelectedSceneId();
    if (!project->getScene(sceneId)) return;

    const size_t selected = project->getSelectedEntities(sceneId).size();
    const bool mainScene = (sceneId == project->getSelectedSceneId());
    if (selected != 1 && !(selected == 0 && mainScene)) return;

    setOpen(true);
    focusRequested = true;
    nameFocusFrames = 3; // the field activates a frame after SetKeyboardFocusHere
}

void editor::InspectorWindow::requestFocus(){
    setOpen(true);
    focusRequested = true;
}

void editor::InspectorWindow::requestAddComponent(){
    setOpen(true);
    focusRequested = true;
    addComponentRequested = true;
}

void editor::InspectorWindow::stopTransientPreviews() {
    stopSSAOCompare();
    stopSoundPreview();
    stopActionPreviewIfActive();
    // the fluid previews and the Paint Dye brush (play starts, a save, the window closes)
    FluidEditorTools::stopAll(project);
    // the Vertex Animator preview (InspectorWindowVat.cpp)
    stopVertexAnimatorPreview();
    // a sprite material's Pixel FX Preview (InspectorSpriteFx.cpp)
    stopSpriteFxPreview();
}

void editor::InspectorWindow::clearSceneState(uint32_t sceneId) {
    if (ssaoCompare.sceneId == sceneId) ssaoCompare = {};
    FluidEditorTools::forgetScene(sceneId);
    forgetSpriteFxScene(sceneId);
    // a Vertex Animator previewing in the closed scene: nothing to put back (its scene is gone)
    clearVertexAnimatorPreviewScene(sceneId);

    if (actionPreviewing && actionPreviewSceneId == sceneId) {
        // The scene is already deleted, drop the snapshots instead of restoring them
        actionPreviewSnapshot.clear();
        releaseActionPreviewOwners();
        actionPreviewing = false;
        actionPreviewPlaying = false;
        actionPreviewEntity = NULL_ENTITY;
        actionPreviewSceneId = 0;
    }

    if (soundPreviewRuntime.sceneId == sceneId) {
        stopSoundPreview(true);
    }

    // Pending writes would otherwise be flushed against whatever scene takes the id
    dirtyMaterials.erase(
        std::remove_if(dirtyMaterials.begin(), dirtyMaterials.end(),
            [sceneId](const DirtyMaterialEntry& entry){ return entry.sceneId == sceneId; }),
        dirtyMaterials.end());
}

bool editor::InspectorWindow::isOpen() const{
    return windowOpen;
}

editor::RowPropertyType editor::InspectorWindow::scriptPropertyTypeToRowPropertyType(ScriptPropertyType scriptType){
    switch (scriptType) {
        case jasperengine::ScriptPropertyType::Bool: return RowPropertyType::Bool;
        case jasperengine::ScriptPropertyType::Int: return RowPropertyType::Int;
        case jasperengine::ScriptPropertyType::Float: return RowPropertyType::Float;
        case jasperengine::ScriptPropertyType::String: return RowPropertyType::String;
        case jasperengine::ScriptPropertyType::Vector2: return RowPropertyType::Vector2;
        case jasperengine::ScriptPropertyType::Vector3: return RowPropertyType::Vector3;
        case jasperengine::ScriptPropertyType::Vector4: return RowPropertyType::Vector4;
        case jasperengine::ScriptPropertyType::Color3: return RowPropertyType::Color3L;
        case jasperengine::ScriptPropertyType::Color4: return RowPropertyType::Color4L;
        case jasperengine::ScriptPropertyType::EntityReference: return RowPropertyType::ExternalEntity;
        default: return RowPropertyType::Custom;
    }
}

Vector3 editor::InspectorWindow::roundZero(const Vector3& val, const float threshold) const{
    return Vector3(
        (fabs(val.x) < threshold) ? 0.0f : val.x,
        (fabs(val.y) < threshold) ? 0.0f : val.y,
        (fabs(val.z) < threshold) ? 0.0f : val.z
    );
}

float editor::InspectorWindow::snapDisplayedAngle(float angle, float threshold) const{
    float rounded = std::round(angle);
    return (std::fabs(angle - rounded) <= threshold) ? rounded : angle;
}

Vector3 editor::InspectorWindow::getDisplayedEulerAngles(const Quaternion& value, const RotationOrder& order, float zeroThreshold) const{
    constexpr float displaySnapThreshold = 0.05f;

    Vector3 euler = roundZero(Quaternion(value).normalize().getEulerAngles(order), zeroThreshold);
    euler.x = snapDisplayedAngle(euler.x, displaySnapThreshold);
    euler.y = snapDisplayedAngle(euler.y, displaySnapThreshold);
    euler.z = snapDisplayedAngle(euler.z, displaySnapThreshold);

    return euler;
}

bool editor::InspectorWindow::compareVectorFloat(const float* a, const float* b, size_t elements, const float threshold){
    for (size_t i = 0; i < elements; ++i) {
        if (fabs(a[i] - b[i]) > threshold) {
            return true;
        }
    }
    return false;
}

float editor::InspectorWindow::getLabelSize(std::string label, bool addRotateIconSpace){
    float iconSize = ImGui::CalcTextSize(ICON_FA_ROTATE_LEFT).x;
    float labelSize = ImGui::CalcTextSize(label.c_str()).x;
    return labelSize + (addRotateIconSpace ? iconSize : iconSize / 2.0f);
}

void editor::InspectorWindow::helpMarker(std::string desc) {
    ImGui::TextDisabled("(?)");
    if (ImGui::BeginItemTooltip())
    {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 35.0f);
        ImGui::TextUnformatted(desc.c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}


namespace {

using namespace jasperengine::editor;

}

void editor::InspectorWindow::dragDropResourcesTexture(ComponentType cpType, std::string id, SceneProject* sceneProject, std::vector<Entity> entities){
    // Block DnD while playing for non-script components
    if (sceneProject && sceneProject->playState != ScenePlayState::STOPPED) {
        return;
    }

    if (ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_Disabled) {
        return;
    }

    if (ImGui::BeginDragDropTarget()){

        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files", ImGuiDragDropFlags_AcceptBeforeDelivery)) {
            std::vector<std::string> receivedStrings = editor::Util::getStringsFromPayload(payload);
            if (receivedStrings.size() > 0){
                const bool insideAssets = project->isInsideAssetsPath(receivedStrings[0]);
                const std::string droppedRelativePath = editor::inspectorwindow::droppedAssetPath(project, receivedStrings[0], insideAssets);

                if (Util::isImageFile(droppedRelativePath)) {
                    if (!hasTextureDrag.count(id)){
                        hasTextureDrag.insert(id);
                        for (Entity& entity : entities){
                            Texture* valueRef = Catalog::getPropertyRef<Texture>(sceneProject->scene, entity, cpType, id);
                            originalTex[id][entity] = Texture(*valueRef);
                            if (*valueRef != Texture(droppedRelativePath)){
                                *valueRef = Texture(droppedRelativePath);
                                markTextureUpdate(sceneProject->scene, entity, cpType, id);
                            }
                        }
                    }
                    if (payload->IsDelivery()){
                        Texture texture(droppedRelativePath);
                        for (Entity& entity : entities){
                            Texture* valueRef = Catalog::getPropertyRef<Texture>(sceneProject->scene, entity, cpType, id);
                            *valueRef = originalTex[id][entity];
                            if (!insideAssets){
                                markTextureUpdate(sceneProject->scene, entity, cpType, id);
                                continue;
                            }
                            cmd = editor::inspectorwindow::textureAssignmentCmd(project, sceneProject, entity, cpType, id, texture);
                            CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
                            if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)){
                                finishProperty = true;
                            }
                        }

                        if (!insideAssets){
                            Backend::getApp().registerOutsideAssetsAlert(receivedStrings[0]);
                        }

                        ImGui::SetWindowFocus(InspectorWindow::WINDOW_NAME);
                        hasTextureDrag.erase(id);
                        originalTex.erase(id);
                    }
                }
            }
        }

        // camera entity dragged from the structure window (render to texture)
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("entity")) {
            const EntityPayload* entityPayload = reinterpret_cast<const EntityPayload*>(payload->Data);
            bool sameScene = sameSceneDropProblem(*project, *entityPayload, sceneProject->id).empty();
            if (sameScene && sceneProject->scene->findComponent<CameraComponent>(entityPayload->entity)) {
                applyCameraTexture(entityPayload->entity, cpType, id, sceneProject, entities, nullptr);
                finishProperty = true;
                ImGui::SetWindowFocus(InspectorWindow::WINDOW_NAME);
            }
        }
        ImGui::EndDragDropTarget();
    }else{
        if (hasTextureDrag.count(id)){
            for (Entity& entity : entities){
                Texture* valueRef = Catalog::getPropertyRef<Texture>(sceneProject->scene, entity, cpType, id);
                if (*valueRef != originalTex[id][entity]){
                    *valueRef = originalTex[id][entity];
                    markTextureUpdate(sceneProject->scene, entity, cpType, id);
                }
            }

            hasTextureDrag.erase(id);
            originalTex.erase(id);
        }
    }
}

void editor::InspectorWindow::dragDropResourcesTextureCube(ComponentType cpType, const std::string& id, const ImVec2& rectMin, const ImVec2& rectMax, SceneProject* sceneProject, const std::vector<Entity>& entities, int faceIndex){
    // Block DnD while playing for non-script components
    if (sceneProject && sceneProject->playState != ScenePlayState::STOPPED) {
        return;
    }

    const std::string dragId = faceIndex < 0 ? id + "##cube_single" : id + "##cube_face_" + std::to_string(faceIndex);

    const ImRect rect(rectMin, rectMax);
    if (ImGui::BeginDragDropTargetCustom(rect, ImGui::GetID(dragId.c_str()))){
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files", ImGuiDragDropFlags_AcceptBeforeDelivery)) {
            std::vector<std::string> receivedStrings = editor::Util::getStringsFromPayload(payload);
            if (!receivedStrings.empty()){
                const bool insideAssets = project->isInsideAssetsPath(receivedStrings[0]);
                const std::string droppedRelativePath = editor::inspectorwindow::droppedAssetPath(project, receivedStrings[0], insideAssets);

                if (Util::isImageFile(droppedRelativePath)) {
                    if (!hasTextureDrag.count(dragId)){
                        hasTextureDrag.insert(dragId);
                        for (const Entity& entity : entities){
                            Texture* valueRef = Catalog::getPropertyRef<Texture>(sceneProject->scene, entity, cpType, id);
                            originalTex[dragId][entity] = Texture(*valueRef);

                            Texture updated = Texture(*valueRef);
                            if (faceIndex < 0){
                                updated.setCubeMap(droppedRelativePath);
                            }else{
                                updated.setCubePath(faceIndex, droppedRelativePath);
                            }
                            if (*valueRef != updated){
                                *valueRef = updated;
                                markTextureUpdate(sceneProject->scene, entity, cpType, id);
                            }
                        }
                    }

                    if (payload->IsDelivery()){
                        for (const Entity& entity : entities){
                            Texture* valueRef = Catalog::getPropertyRef<Texture>(sceneProject->scene, entity, cpType, id);
                            *valueRef = originalTex[dragId][entity];
                            if (!insideAssets){
                                markTextureUpdate(sceneProject->scene, entity, cpType, id);
                                continue;
                            }

                            Texture updated = Texture(*valueRef);
                            if (faceIndex < 0){
                                updated.setCubeMap(droppedRelativePath);
                            }else{
                                updated.setCubePath(faceIndex, droppedRelativePath);
                            }
                            cmd = new PropertyCmd<Texture>(project, sceneProject->id, entity, cpType, id, updated);
                            CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
                            if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)){
                                finishProperty = true;
                            }
                        }

                        if (!insideAssets){
                            Backend::getApp().registerOutsideAssetsAlert(receivedStrings[0]);
                        }

                        ImGui::SetWindowFocus(InspectorWindow::WINDOW_NAME);
                        hasTextureDrag.erase(dragId);
                        originalTex.erase(dragId);
                    }
                }
            }
        }
        ImGui::EndDragDropTarget();
    }else{
        if (hasTextureDrag.count(dragId)){
            for (const Entity& entity : entities){
                Texture* valueRef = Catalog::getPropertyRef<Texture>(sceneProject->scene, entity, cpType, id);
                if (*valueRef != originalTex[dragId][entity]){
                    *valueRef = originalTex[dragId][entity];
                    markTextureUpdate(sceneProject->scene, entity, cpType, id);
                }
            }

            hasTextureDrag.erase(dragId);
            originalTex.erase(dragId);
        }
    }
}

void editor::InspectorWindow::handleComponentMenu(const char* popupId, SceneProject* sceneProject, std::vector<Entity> entities, ComponentType cpType, bool isPrefab, bool& headerOpen, bool readOnly) {
    if (ImGui::BeginPopup(popupId)) {
        // Paste reflects what another editor instance copied
        if (ImGui::IsWindowAppearing()) {
            EntityClipboard::refresh();
        }
        ImGui::TextDisabled("%s", Catalog::getComponentDisplayName(cpType).c_str());
        ImGui::Separator();

        ImGui::BeginDisabled(readOnly); // disable all actions while playing

        auto addMenuCommand = [this](Command* command) {
            if (command) {
                CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(command);
            }
        };
        auto reasonTooltip = [](bool enabled, const std::string& reason) {
            if (!enabled && !reason.empty()) {
                ImGui::SetItemTooltip("%s", reason.c_str());
            }
        };

        std::string reason;
        const bool canReset = ComponentValuesCmd::canReset(project, sceneProject->id, entities, cpType, &reason);
        if (ImGui::MenuItem("Reset", nullptr, false, canReset)) {
            addMenuCommand(ComponentValuesCmd::buildReset(project, sceneProject->id, entities, cpType));
        }
        reasonTooltip(canReset, reason);
        if (cpType == ComponentType::ModelComponent) {
            // Wear on Skeleton (R12): the other selected models put on the selected character
            Entity character = NULL_ENTITY;
            std::vector<Entity> wearers;
            std::string wearReason;
            const bool canWear = !readOnly && modelwear::planWear(sceneProject->scene, project->getSelectedEntities(sceneProject->id), character,
                                                                  wearers, wearReason);
            if (ImGui::MenuItem(ICON_FA_SHIRT " Wear on Selected Character", nullptr, false, canWear)) {
                if (Command* wear = modelwear::wearCommand(project, sceneProject->id, sceneProject->scene, character, wearers)) addMenuCommand(wear);
            }
            UIProbe::item("model.wear.menu");
            if (canWear) ImGui::SetItemTooltip("The other selected models wear %s's skeleton", sceneProject->scene->getEntityName(character).c_str());
            else reasonTooltip(false, wearReason);
        }
        if (cpType == ComponentType::ModelComponent && entities.size() == 1) {
            // a model root: the Ragdoll wizard over its bones
            if (ImGui::MenuItem(ICON_FA_PERSON_FALLING " Create Ragdoll...")) {
                RagdollWizardDialog::instance().open(project, sceneProject->id, entities[0]);
            }
        }
        if (cpType == ComponentType::MeshComponent && entities.size() == 1) {
            // S98 F1: the geometry to a .mesh the Mesh field then shows (Unity's Save Mesh As Asset)
            reason.clear();
            const bool canSave = MeshAssetFiles::ownsGeometry(sceneProject->scene, entities[0], &reason);
            if (ImGui::MenuItem("Save Mesh As Asset...", nullptr, false, canSave)) {
                const std::string name = sceneProject->scene->getEntityName(entities[0]);
                const std::string chosen = FileDialogs::saveFileDialog(project->getAssetsPath().string(), (name.empty() ? "New Mesh" : name) + ".mesh",
                                                                       "Mesh assets", "mesh");
                if (!chosen.empty()) {
                    std::string path = FileUtils::pathToGenericUtf8(project->normalizeToProjectRelative(FileUtils::pathFromUtf8(chosen)));
                    if (!Util::isMeshAssetFile(path)) path += ".mesh";
                    std::string written, error;
                    Command* save = MeshAssetFiles::saveAs(*project, sceneProject->id, entities[0], sceneProject->scene->getComponent<MeshComponent>(entities[0]),
                                                           path, written, &error);
                    if (save) {
                        addMenuCommand(save);
                    } else {
                        Out::error("Save Mesh As Asset: %s", error.c_str());
                    }
                }
            }
            reasonTooltip(canSave, reason);
        }
        ImGui::Separator();

        // a further Audio Source of its GameObject (S97 REQ-26): removed with its entity, reordered
        // among the GameObject's slots
        const bool audioSlot = cpType == ComponentType::AudioSourceComponent && entities.size() == 1 &&
                               AudioSourceSlots::isSlot(sceneProject->scene, entities[0]);
        bool canRemove = !(cpType == ComponentType::Transform && isPrefab);
        if (ImGui::MenuItem("Remove Component", nullptr, false, canRemove)) {
            if (audioSlot){
                addMenuCommand(new RemoveAudioSourceSlotCmd(project, sceneProject->id, entities[0]));
            }else{
                for (Entity& entity : entities){
                    cmd = new RemoveComponentCmd(project, sceneProject->id, entity, cpType);
                    CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
                }
                cmd->setNoMerge();
            }

            headerOpen = false;
        }
        if (audioSlot){
            for (int direction : {-1, 1}){
                Command* move = buildMoveAudioSourceSlot(project, sceneProject->id, entities[0], direction);
                if (ImGui::MenuItem(direction < 0 ? "Move Up" : "Move Down", nullptr, false, move != nullptr)){
                    addMenuCommand(move);
                }else{
                    delete move;
                }
            }
        }

        ImGui::EndDisabled();

        // S29: the component against the version control baseline
        drawVcsComponentMenuItems(sceneProject, entities, cpType, readOnly);

        // S17: a hot reload patches an .html document in place; this one loads it again as before
        if (cpType == ComponentType::UIDocumentComponent && !entities.empty()) {
            std::shared_ptr<UIDocumentSystem> documents = sceneProject->scene->getSystem<UIDocumentSystem>();
            const bool loaded = documents && documents->isDocumentLoaded(entities.front());
            if (ImGui::MenuItem("Reload (Rebuild)", nullptr, false, loaded)) {
                for (Entity entity : entities)
                    documents->reloadDocument(entity, true, UIReloadMode::REBUILD);
                sceneProject->needUpdateRender = true;
            }
            ImGui::SetItemTooltip("Load the document again: new elements, scripts run again, onUnload and onLoad (Reload patches it in place)");
            ImGui::Separator();
        }
        // the project's editor scripts: CONTEXT/<Component>/... items (S23)
        {
            EditorMenuRunContext scriptContext;
            scriptContext.sceneId = sceneProject->id;
            for (Entity entity : entities) scriptContext.selection.push_back(entity);
            // the component as CONTEXT/<name>/ names it: Mesh, MeshComponent or its display name
            std::vector<std::string> names;
            for (const std::string& name : {Catalog::getComponentName(cpType, true), Catalog::getComponentName(cpType),
                                            Catalog::getComponentDisplayName(cpType)}) {
                if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
            }
            for (const std::string& name : names) EditorScripts::get().drawContextItems("component", name, scriptContext);
        }

        // Copying only reads, so a running scene's values can be copied to paste after Stop
        const bool canCopy = cpType != ComponentType::PrefabComponent && !entities.empty();
        if (ImGui::MenuItem("Copy Component", nullptr, false, canCopy)) {
            EntityClipboard::copyComponent(project, sceneProject->id, entities.front(), cpType);
        }

        // Play Mode Changes: the values a script gives the component are offered at Stop
        const bool playing = sceneProject->playState == ScenePlayState::PLAYING || sceneProject->playState == ScenePlayState::PAUSED;
        if (playing && !project->isPlayRuntimeScene(sceneProject->id) && !entities.empty()) {
            const bool marked = PlayChangeReview::get().isMarked(sceneProject->id, entities.front(), cpType);
            if (ImGui::MenuItem("Keep Component Values After Play", nullptr, marked, !marked)) {
                for (Entity entity : entities) {
                    PlayChangeReview::get().markComponent(sceneProject->id, entity, cpType);
                }
            }
            ImGui::SetItemTooltip("At Stop, Play Mode Changes offers to keep this component's values as they are then");
        }

        ImGui::BeginDisabled(readOnly);

        std::shared_ptr<const ComponentClip> copied = EntityClipboard::peekComponent(project);
        reason.clear();
        const bool canPasteNew = ComponentValuesCmd::canPasteAsNew(project, sceneProject->id, entities, copied.get(), &reason);
        if (ImGui::MenuItem("Paste Component As New", nullptr, false, canPasteNew)) {
            if (std::shared_ptr<const ComponentClip> clip = EntityClipboard::readComponent(project)) {
                addMenuCommand(ComponentValuesCmd::buildPasteAsNew(project, sceneProject->id, entities, clip));
            }
        }
        if (canPasteNew) {
            ImGui::SetItemTooltip("Adds the copied %s", Catalog::getComponentDisplayName(copied->type).c_str());
        }
        reasonTooltip(canPasteNew, reason);

        reason.clear();
        const bool canPasteValues = ComponentValuesCmd::canPasteValues(project, sceneProject->id, entities, cpType, copied.get(), &reason);
        if (ImGui::MenuItem("Paste Component Values", nullptr, false, canPasteValues)) {
            if (std::shared_ptr<const ComponentClip> clip = EntityClipboard::readComponent(project)) {
                addMenuCommand(ComponentValuesCmd::buildPasteValues(project, sceneProject->id, entities, cpType, clip));
            }
        }
        reasonTooltip(canPasteValues, reason);

        ImGui::EndDisabled();

        // Unity's "Modified Component" / "Added Component" entries: Apply to the prefab(s), Revert
        if (isPrefab){
            drawPrefabApplyRevertItems(sceneProject, entities, cpType, std::string(), 0, readOnly);
        }

        ImGui::EndPopup();
    }
}

void editor::InspectorWindow::addComponents(SceneProject* sceneProject, const std::vector<Entity>& entities, ComponentType cpType) {
    // an Audio Source on a GameObject that has one is a further one, a slot (S97 REQ-26): one step
    if (cpType == ComponentType::AudioSourceComponent &&
        std::any_of(entities.begin(), entities.end(), [sceneProject](Entity entity) {
            return sceneProject->scene->findComponent<AudioSourceComponent>(entity) != nullptr;
        })) {
        auto* multi = new MultiPropertyCmd();
        for (Entity entity : entities) {
            if (sceneProject->scene->findComponent<AudioSourceComponent>(entity)) {
                multi->addCommand(std::make_unique<AddAudioSourceSlotCmd>(project, sceneProject->id, entity));
            } else {
                auto add = std::make_unique<AddComponentCmd>(project, sceneProject->id, entity, cpType);
                add->setApplyDefaultPresets(true);
                multi->addCommand(std::move(add));
            }
        }
        CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(multi);
        return;
    }
    // Add component to all selected entities
    Command* last = nullptr;
    for (const Entity& entity : entities) {
        // the Preset Manager's default preset (scene-check-presets-build-content R11)
        auto* add = new AddComponentCmd(project, sceneProject->id, entity, cpType);
        add->setApplyDefaultPresets(true);
        cmd = add;
        last = cmd;
        CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
    }
    if (last) last->setNoMerge();

    // Mark scene as modified
    sceneProject->isModified = true;
}

bool editor::InspectorWindow::canAddComponentToSelection(ComponentType type) {
    SceneProject* sceneProject = project->getSelectedScene();
    if (!sceneProject || !sceneProject->scene || project->isAnyScenePlaying()) return false;
    const std::vector<Entity>& entities = project->getSelectedEntities(sceneProject->id);
    if (entities.empty()) return false;
    for (Entity entity : entities) {
        if (!canAddComponent(sceneProject, entity, type)) return false;
    }
    return true;
}

bool editor::InspectorWindow::addComponentToSelection(ComponentType type, std::string* why) {
    if (!canAddComponentToSelection(type)) {
        if (why) *why = "Select GameObjects that do not have a " + Catalog::getComponentDisplayName(type) + " yet (not while playing).";
        return false;
    }
    SceneProject* sceneProject = project->getSelectedScene();
    addComponents(sceneProject, project->getSelectedEntities(sceneProject->id), type);
    return true;
}

bool editor::InspectorWindow::canAddComponent(SceneProject* sceneProject, Entity entity, ComponentType cpType) {
    // a GameObject takes several Audio Sources (S97 REQ-26)
    if (cpType == ComponentType::AudioSourceComponent)
        return AddAudioSourceSlotCmd::refusal(sceneProject->scene, entity).empty();
    // Check if entity already has this component
    std::vector<ComponentType> existingComponents = Catalog::findComponents(sceneProject->scene, entity);
    if (std::find(existingComponents.begin(), existingComponents.end(), cpType) != existingComponents.end())
        return false;
    // a character controller and a rigidbody of its dimension never share a GameObject
    return Catalog::getComponentConflict(sceneProject->scene, entity, cpType).empty();
}

// Prefab (prefab) text color, as in the Hierarchy
static const ImVec4 prefabTextColor = ImVec4(0.4f, 0.7f, 1.0f, 1.0f);

// Unity draws component names bold; a second pass one pixel over thickens the regular font
static void addBoldText(ImDrawList* drawList, const ImVec2& pos, ImU32 color, const char* text){
    drawList->AddText(pos, color, text);
    drawList->AddText(ImVec2(pos.x + 1.0f, pos.y), color, text);
}

static std::string layerDisplayName(int layer){
    std::string name = TagManager::layerToName(layer);
    return name.empty() ? "Layer " + std::to_string(layer) : name;
}

void editor::InspectorWindow::drawScenePlanarReflections(SceneProject* sceneProject, ImGuiTableFlags tableFlags){
    ImGui::SeparatorText("Planar Reflections");
    if (!ImGui::BeginTable("scene_planar_reflection_table", 2, tableFlags))
        return;
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Clip Plane Offset"));
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

    const float comboWidth = ImGui::CalcTextSize("Quarter").x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f;
    drawScenePropertyRow<PlanarReflectionResolution>(sceneProject, "planar_reflection_resolution", "Resolution", ScenePropertyInputType::Combo, comboWidth, 0.0f, 1.0f,
        "Water with Planar Reflection shows the scene mirrored in it: each camera draws the scene again, mirrored, once for every water height it sees. "
        "This is the size of that pass, per side of the camera's view: Half (default) draws a quarter of the pixels, Quarter a sixteenth (mobile). "
        "Off draws none: such water shows the sky or reflection probe reflection instead.");
    if (jasperengine::editor::Catalog::getSceneProperty<PlanarReflectionResolution>(sceneProject->scene, "planar_reflection_resolution") != PlanarReflectionResolution::OFF) {
        drawScenePropertyRow<uint32_t>(sceneProject, "planar_reflection_layers", "Layers", ScenePropertyInputType::LayerMask, -1.0f, 0.0f, 1.0f,
            "The layers the reflection draws (with the camera's Culling Mask): leave out small or far objects to save draws.");
        drawScenePropertyRow<bool>(sceneProject, "planar_reflection_shadows", "Shadows", ScenePropertyInputType::Checkbox, -1.0f, 0.0f, 1.0f,
            "The reflection samples the camera's shadow maps (no shadow map is drawn for it). Off: the reflected scene is lit unshadowed, cheaper on mobile.");
        drawScenePropertyRow<float>(sceneProject, "planar_reflection_far_clip", "Far Clip Plane", ScenePropertyInputType::DragFloat, -1.0f, 0.0f, 100000.0f,
            "How far the reflection draws (metres; 0: as far as the camera). A shorter distance culls more objects.");
        drawScenePropertyRow<float>(sceneProject, "planar_reflection_clip_offset", "Clip Plane Offset", ScenePropertyInputType::DragFloat, -1.0f, -10.0f, 10.0f,
            "The reflection leaves out what is within this distance above the water's rest level (Unity's Clip Plane Offset), so objects crossing the surface do not show their wet parts mirrored.");
        drawScenePropertyRow<int>(sceneProject, "max_planar_reflections", "Max Planes", ScenePropertyInputType::DragInt, -1.0f, 1.0f, 4.0f,
            "The most water heights a camera reflects (the nearest ones); water at other heights shows the sky or reflection probe reflection.");
    }

    // what the last frame drew for them
    const RenderSystem::PlanarReflectionStats stats = sceneProject->scene->getSystem<RenderSystem>()->getPlanarReflectionStats();
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextUnformatted("In Use");
    ImGui::TableSetColumnIndex(1);
    if (stats.passes > 0) {
        ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_GAUGE_HIGH " %u pass%s, %u x %u", stats.passes, stats.passes == 1 ? "" : "es", stats.width, stats.height);
    } else {
        ImGui::TextDisabled("None");
    }
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
        if (stats.passes > 0 || stats.fallbacks > 0)
            ImGui::Text("Last frame: %u water height%s seen, %u reflection pass%s drawn, %u over Max Planes (showing the sky reflection).",
                        stats.planes, stats.planes == 1 ? "" : "s", stats.passes, stats.passes == 1 ? "" : "es", stats.fallbacks);
        else
            ImGui::TextUnformatted("Last frame drew no planar reflection: no visible water with Planar Reflection, so they cost nothing.");
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    ImGui::EndTable();
}

// Scene Settings > Localization > String Tables (content-bundles R48): the tables the scene's texts
// come from, so the bundle holding the scene carries them and no others. Every change is one step of
// the scene's history.
static void drawSceneStringTablesRows(editor::Project* project, editor::SceneProject* sceneProject, ImGuiTableFlags tableFlags){
    ImGui::SeparatorText("Localization");
    if (!ImGui::BeginTable("scene_string_tables_table", 2, tableFlags))
        return;
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("String Tables").x + ImGui::GetStyle().CellPadding.x * 2.0f);
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("String Tables");
    ImGui::SetItemTooltip("The String Tables this scene's texts come from. A content bundle holding the scene carries these tables "
                          "(and those its UI documents, Text components and scripts name), not the other scenes' tables.");
    ImGui::TableSetColumnIndex(1);

    const uint32_t sceneId = sceneProject->id;
    std::vector<AssetRef> tables = sceneProject->stringTables;
    bool changed = false;
    ImGui::BeginDisabled(sceneProject->playState != editor::ScenePlayState::STOPPED);
    int removed = -1;
    for (size_t i = 0; i < tables.size(); i++){
        ImGui::PushID(static_cast<int>(i));
        const bool missing = project->getAssetDatabase().getPath(tables[i].guid).empty();
        if (ImGui::SmallButton("Remove")) removed = static_cast<int>(i);
        ImGui::SameLine();
        if (missing) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.0f, 1.0f), "%s (missing)", tables[i].path.c_str());
        else ImGui::TextUnformatted(tables[i].path.c_str());
        ImGui::PopID();
    }
    if (removed >= 0){
        tables.erase(tables.begin() + removed);
        changed = true;
    }

    // Add: the project's tables not listed yet, or one dropped from the Project window
    std::vector<AssetRef> candidates;
    project->getAssetDatabase().forEachAsset([&](const editor::AssetDatabase::AssetInfo& info){
        if (info.type != AssetType::StringTable) return;
        if (std::none_of(tables.begin(), tables.end(), [&info](const AssetRef& listed){ return listed.guid == info.guid; }))
            candidates.emplace_back(info.path, info.guid);
    });
    std::sort(candidates.begin(), candidates.end());
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##AddStringTable", candidates.empty() ? "No other String Tables" : "Add String Table...")){
        for (const AssetRef& candidate : candidates){
            if (ImGui::Selectable(candidate.path.c_str())){
                tables.push_back(candidate);
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    if (ImGui::BeginDragDropTarget()){
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files")){
            for (const std::string& dropped : editor::Util::getStringsFromPayload(payload)){
                AssetRef table;
                std::string why;
                const std::string relative = editor::FileUtils::pathToGenericUtf8(project->normalizeToProjectRelative(editor::FileUtils::pathFromUtf8(dropped)));
                if (!editor::SceneStringTablesCmd::tableRef(*project, relative, table, why)) continue;
                if (std::none_of(tables.begin(), tables.end(), [&table](const AssetRef& listed){ return listed.guid == table.guid; })){
                    tables.push_back(table);
                    changed = true;
                }
            }
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::EndDisabled();
    ImGui::EndTable();
    if (changed) editor::CommandHandle::get(sceneId)->addCommandNoMerge(new editor::SceneStringTablesCmd(project, sceneId, std::move(tables)));
}

void editor::InspectorWindow::drawGameObjectHeader(SceneProject* sceneProject, const std::vector<Entity>& entities, const std::string& names, bool readOnly){
    Scene* scene = sceneProject->scene;
    const ImGuiStyle& style = ImGui::GetStyle();
    const bool single = entities.size() == 1;

    bool active = scene->isEntityActive(entities[0]);
    bool activeMixed = false;
    for (Entity entity : entities){
        if (scene->isEntityActive(entity) != active){
            activeMixed = true;
        }
    }
    const bool isPrefab = !project->findPrefabPathFor(sceneProject->id, entities[0]).empty();

    // Unity: an overridden name, active state, tag or layer shows bold, with the blue bar
    auto stateOverridden = [&](uint8_t bit){
        for (Entity entity : entities){
            if (project->getPrefabObjectOverrides(sceneProject->id, entity).state & bit){
                return true;
            }
        }
        return false;
    };
    const bool nameOverridden = stateOverridden(PrefabObjectOverrides::StateName);
    const bool tagOverridden = stateOverridden(PrefabObjectOverrides::StateTag);
    const bool layerOverridden = stateOverridden(PrefabObjectOverrides::StateLayer);

    ImGui::PushID("gameobject_header");

    // Row 1: active checkbox, GameObject icon and name
    ImGui::BeginDisabled(readOnly);
    bool activeValue = active && !activeMixed;
    if (activeMixed) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
    const bool activeClicked = ImGui::Checkbox("##active", &activeValue);
    UIProbe::item("inspector.active");
    if (activeClicked && recordPropertyToggle(sceneProject, entities, ComponentType::Transform, ClipRecordHooks::activeProperty(),
                                              activeMixed ? true : activeValue)){
        // Record keyed it (gameobject.active, anim-properties): no scene step
    }else if (activeClicked){
        // after this frame's drawing: in Play it runs onEnable / onDisable (deferredCommands)
        const uint32_t commandSceneId = project->getSelectedSceneId();
        const uint32_t stateSceneId = sceneProject->id;
        const std::vector<Entity> targets = entities;
        const bool value = activeMixed ? true : activeValue;
        deferredCommands.push_back([this, commandSceneId, stateSceneId, targets, value]() {
            if (!project->getScene(stateSceneId)) return;
            CommandHandle::get(commandSceneId)->addCommandNoMerge(EntityStateCmd::active(project, stateSceneId, targets, value));
        });
    }
    if (activeMixed) ImGui::PopItemFlag();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Active: an inactive GameObject and its children are not rendered, simulated or updated");
    const float headerRowTop = ImGui::GetItemRectMin().y;
    const float headerRowBottom = ImGui::GetItemRectMax().y;
    prefabStateContext(sceneProject, entities, PrefabObjectOverrides::StateActive, readOnly, headerRowTop, headerRowBottom);

    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    ImGui::AlignTextToFramePadding();
    ImVec4 iconColor = isPrefab ? prefabTextColor : style.Colors[ImGuiCol_Text];
    if (!activeValue && !activeMixed) iconColor.w *= 0.5f;
    ImGui::TextColored(iconColor, ICON_FA_CUBE);
    if (isPrefab) ImGui::SetItemTooltip("Prefab instance");

    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    ImGui::SetNextItemWidth(-1);
    static char nameBuffer[128];
    strncpy(nameBuffer, single ? names.c_str() : "-", sizeof(nameBuffer) - 1);
    nameBuffer[sizeof(nameBuffer) - 1] = '\0';
    ImGui::BeginDisabled(!single || readOnly);
    if (nameFocusFrames > 0 && single) ImGui::SetKeyboardFocusHere();
    if (nameOverridden) ImGui::PushFont(App::getBoldFont(), 0.0f);
    // an object a script made without a name: "GameObject <id>" as the hint (the name stays empty)
    const std::string nameHint = single ? entityDisplayName(std::string(), entities[0]) : std::string();
    ImGui::InputTextWithHint("##input_name", nameHint.c_str(), nameBuffer, IM_ARRAYSIZE(nameBuffer));
    if (nameOverridden) ImGui::PopFont();
    if (ImGui::IsItemActive()) nameFocusFrames = 0;
    ImGui::EndDisabled();
    prefabStateContext(sceneProject, entities, PrefabObjectOverrides::StateName, readOnly, headerRowTop, headerRowBottom);
    if (ImGui::IsItemDeactivatedAfterEdit() && single) {
        if (nameBuffer[0] != '\0' && strcmp(nameBuffer, scene->getEntityName(entities[0]).c_str()) != 0) {
            CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(new EntityNameCmd(project, sceneProject->id, entities[0], nameBuffer));
        }
    }
    if (!single){
        ImGui::SetItemTooltip("%zu GameObjects selected: %s", entities.size(), names.c_str());
    }

    // Row 2: Tag and Layer side by side
    const float tagLabelWidth = ImGui::CalcTextSize("Tag").x;
    const float layerLabelWidth = ImGui::CalcTextSize("Layer").x;
    const float gap = style.ItemSpacing.x * 2.0f;
    const float comboWidth = std::max(Theme::dpi(40.0f),
        (ImGui::GetContentRegionAvail().x - tagLabelWidth - layerLabelWidth - style.ItemInnerSpacing.x * 2.0f - gap) * 0.5f);

    ImGui::AlignTextToFramePadding();
    if (tagOverridden) ImGui::PushFont(App::getBoldFont(), 0.0f);
    ImGui::TextUnformatted("Tag");
    if (tagOverridden) ImGui::PopFont();
    const float tagRowTop = ImGui::GetItemRectMin().y;
    const float tagRowBottom = tagRowTop + ImGui::GetFrameHeight();
    prefabStateContext(sceneProject, entities, PrefabObjectOverrides::StateTag, readOnly, tagRowTop, tagRowBottom);
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    drawTagCombo(sceneProject, entities, readOnly, comboWidth);
    prefabStateContext(sceneProject, entities, PrefabObjectOverrides::StateTag, readOnly, tagRowTop, tagRowBottom);
    ImGui::SameLine(0.0f, gap);
    ImGui::AlignTextToFramePadding();
    if (layerOverridden) ImGui::PushFont(App::getBoldFont(), 0.0f);
    ImGui::TextUnformatted("Layer");
    if (layerOverridden) ImGui::PopFont();
    prefabStateContext(sceneProject, entities, PrefabObjectOverrides::StateLayer, readOnly, tagRowTop, tagRowBottom);
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    drawLayerCombo(sceneProject, entities, readOnly, -1.0f);
    prefabStateContext(sceneProject, entities, PrefabObjectOverrides::StateLayer, readOnly, tagRowTop, tagRowBottom);

    // Row 3: Unity's Prefab bar, for the outermost instance holding each selected GameObject
    drawPrefabBar(sceneProject, entities, readOnly, gap);

    ImGui::PopID();
}

void editor::InspectorWindow::drawTagCombo(SceneProject* sceneProject, const std::vector<Entity>& entities, bool readOnly, float width){
    Scene* scene = sceneProject->scene;

    std::string tag = scene->getEntityTag(entities[0]);
    bool mixed = false;
    for (Entity entity : entities){
        if (scene->getEntityTag(entity) != tag){
            mixed = true;
        }
    }

    auto applyTag = [&](const std::string& newTag){
        CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(
            EntityStateCmd::tag(project, sceneProject->id, entities, newTag));
    };

    ImGui::SetNextItemWidth(width);
    ImGui::BeginDisabled(readOnly);
    if (ImGui::BeginCombo("##tag", mixed ? "-" : tag.c_str())){
        // the project's tags (built-in first); a GameObject may still hold a removed one,
        // which only shows as its current value, as in Unity
        for (const std::string& option : TagManager::getAllTags()){
            bool selected = !mixed && option == tag;
            if (ImGui::Selectable(option.c_str(), selected) && !selected){
                applyTag(option);
            }
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::Separator();
        // Unity opens the Tags and Layers settings to add one
        if (ImGui::Selectable("Add Tag...")){
            tagsAndLayersRequested = true;
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (!mixed && !TagManager::isTagDefined(tag)){
        ImGui::SetItemTooltip("Tag \"%s\" is not in Project Settings > Tags and Layers", tag.c_str());
    }
}

bool editor::InspectorWindow::consumeTagsAndLayersRequest(){
    bool requested = tagsAndLayersRequested;
    tagsAndLayersRequested = false;
    return requested;
}

bool editor::InspectorWindow::consumeShaderGlobalsRequest(){
    bool requested = shaderGlobalsRequested;
    shaderGlobalsRequested = false;
    return requested;
}

// The entities and every Transform descendant, each once
static std::vector<Entity> withDescendants(Scene* scene, const std::vector<Entity>& entities){
    std::vector<Entity> all = entities;
    auto transforms = scene->getComponentArray<Transform>();
    for (Entity entity : entities){
        if (!scene->findComponent<Transform>(entity)) continue;
        size_t index = transforms->getIndex(entity);
        size_t branchEnd = scene->findBranchLastIndex(entity);
        for (size_t i = index + 1; i <= branchEnd; i++){
            Entity descendant = transforms->getEntity(i);
            if (std::find(all.begin(), all.end(), descendant) == all.end()){
                all.push_back(descendant);
            }
        }
    }
    return all;
}

static bool hasTransformChildren(Scene* scene, const std::vector<Entity>& entities){
    auto transforms = scene->getComponentArray<Transform>();
    for (Entity entity : entities){
        if (scene->findComponent<Transform>(entity) && scene->findBranchLastIndex(entity) > transforms->getIndex(entity)){
            return true;
        }
    }
    return false;
}

void editor::InspectorWindow::drawLayerCombo(SceneProject* sceneProject, const std::vector<Entity>& entities, bool readOnly, float width){
    Scene* scene = sceneProject->scene;

    int layer = scene->getEntityLayer(entities[0]);
    bool mixed = false;
    for (Entity entity : entities){
        if (scene->getEntityLayer(entity) != layer){
            mixed = true;
        }
    }

    auto applyLayer = [&](const std::vector<Entity>& targets, int newLayer){
        CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(
            EntityStateCmd::layer(project, sceneProject->id, targets, newLayer));
    };

    int chosenLayer = -1;
    ImGui::SetNextItemWidth(width);
    ImGui::BeginDisabled(readOnly);
    if (ImGui::BeginCombo("##layer", mixed ? "-" : layerDisplayName(layer).c_str())){
        // Unity lists the named layers as "N: Name"
        for (int option = 0; option < MAX_LAYERS; option++){
            std::string name = TagManager::layerToName(option);
            if (name.empty()) continue;
            bool selected = !mixed && option == layer;
            if (ImGui::Selectable((std::to_string(option) + ": " + name).c_str(), selected) && !selected){
                chosenLayer = option;
            }
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::Separator();
        if (ImGui::Selectable("Add Layer...")){
            tagsAndLayersRequested = true;
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();

    if (chosenLayer >= 0){
        if (hasTransformChildren(scene, entities)){
            // Unity asks whether the children follow
            pendingLayerSceneId = sceneProject->id;
            pendingLayerEntities = entities;
            pendingLayer = chosenLayer;
            ImGui::OpenPopup("Change Layer##change_layer_children");
        }else{
            applyLayer(entities, chosenLayer);
        }
    }

    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (EditorModal::begin("Change Layer##change_layer_children", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)){
        const std::string layerName = TagManager::layerToName(pendingLayer);
        ImGui::Text("Do you want to set layer to %s for all child objects as well?",
            layerName.empty() ? std::to_string(pendingLayer).c_str() : layerName.c_str());
        EditorModal::message("Do you want to set layer to " + (layerName.empty() ? std::to_string(pendingLayer) : layerName) +
                             " for all child objects as well?");
        ImGui::Spacing();

        int choice = 0; // 1 children, 2 this object only, 3 cancel
        if (EditorModal::button("Yes, change children", "yes")) choice = 1;
        ImGui::SameLine();
        if (EditorModal::button("No, this object only", "no")) choice = 2;
        ImGui::SameLine();
        if (EditorModal::button("Cancel", "cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) choice = 3;

        if (choice != 0){
            // the selection may have changed scene or lost entities while the dialog was open
            if (choice != 3 && pendingLayerSceneId == sceneProject->id){
                std::vector<Entity> targets;
                for (Entity entity : pendingLayerEntities){
                    if (scene->isEntityCreated(entity)) targets.push_back(entity);
                }
                if (!targets.empty()){
                    applyLayer(choice == 1 ? withDescendants(scene, targets) : targets, pendingLayer);
                }
            }
            pendingLayerEntities.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

bool editor::InspectorWindow::drawComponentHeader(SceneProject* sceneProject, const std::vector<Entity>& entities, ComponentType cpType, bool isPrefab, bool readOnly){
    Scene* scene = sceneProject->scene;
    const ImGuiStyle& style = ImGui::GetStyle();
    const std::string displayName = Catalog::getComponentDisplayName(cpType);

    // Unity: a component with overridden values gets the blue margin bar, one the instance
    // added a "+" badge too
    bool prefabOverridden = false;
    bool prefabAdded = false;
    if (isPrefab){
        for (Entity entity : entities){
            const Prefab::ObjectOverrides overrides = project->getPrefabObjectOverrides(sceneProject->id, entity);
            prefabOverridden = prefabOverridden || overrides.hasComponent(cpType);
            prefabAdded = prefabAdded || overrides.addedComponents.count(cpType) != 0;
        }
    }

    // component checkbox over the selection, mixed when the entities disagree
    bool hasEnabled = false;
    bool enabled = true;
    bool enabledMixed = false;
    if (Catalog::hasEnabledProperty(cpType)){
        for (Entity entity : entities){
            PropertyData prop = Catalog::findProperty(scene, entity, cpType, "enabled");
            if (!prop.ref) continue;
            bool value = *static_cast<bool*>(prop.ref);
            if (!hasEnabled){
                enabled = value;
                hasEnabled = true;
            }else if (value != enabled){
                enabledMixed = true;
            }
        }
    }

    ImGui::PushID(static_cast<int>(cpType));

    ImGui::SetNextItemOpen(true, ImGuiCond_Once);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(style.FramePadding.x, Theme::dpi(3.0f)));
    Theme::pushFoldoutHeaderColors();
    bool open = ImGui::CollapsingHeader("##component_header", ImGuiTreeNodeFlags_AllowOverlap);
    Theme::popFoldoutHeaderColors();
    ImGui::PopStyleVar();
    const ImVec2 headerMin = ImGui::GetItemRectMin();
    const ImVec2 headerMax = ImGui::GetItemRectMax();
    const bool headerHovered = ImGui::IsItemHovered();
    const bool rightClicked = ImGui::IsItemClicked(ImGuiMouseButton_Right);
    const ImVec2 afterHeader = ImGui::GetCursorScreenPos();

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    // Unity separates components with a dark line over each header
    drawList->AddLine(headerMin, ImVec2(headerMax.x, headerMin.y), ImGui::GetColorU32(ImGuiCol_Border), Theme::dpi(1.0f));

    const float height = headerMax.y - headerMin.y;
    const float fontSize = ImGui::GetFontSize();
    const float textY = headerMin.y + (height - fontSize) * 0.5f;
    // past the foldout arrow CollapsingHeader draws at the frame padding
    float x = headerMin.x + style.FramePadding.x + fontSize + style.ItemInnerSpacing.x;

    const ImU32 textColor = ImGui::GetColorU32(ImGuiCol_Text);

    if (prefabOverridden || prefabAdded){
        drawPrefabOverrideBar(headerMin.y, headerMax.y);
    }

    const char* icon = Catalog::getComponentIcon(cpType);
    const float iconBox = fontSize * 1.25f;
    drawList->AddText(ImVec2(x + (iconBox - ImGui::CalcTextSize(icon).x) * 0.5f, textY), textColor, icon);
    if (prefabAdded){
        // Unity's "+" badge over the icon of an added component
        const float badge = fontSize * 0.55f;
        const ImVec2 center(x + iconBox - badge * 0.35f, textY + fontSize - badge * 0.35f);
        drawList->AddCircleFilled(center, badge * 0.62f, IM_COL32(40, 40, 40, 255));
        drawList->AddCircleFilled(center, badge * 0.5f, IM_COL32(60, 160, 255, 255));
        const float arm = badge * 0.3f;
        drawList->AddLine(ImVec2(center.x - arm, center.y), ImVec2(center.x + arm, center.y), IM_COL32(255, 255, 255, 255), Theme::dpi(1.5f));
        drawList->AddLine(ImVec2(center.x, center.y - arm), ImVec2(center.x, center.y + arm), IM_COL32(255, 255, 255, 255), Theme::dpi(1.5f));
    }
    x += iconBox + style.ItemInnerSpacing.x;

    if (hasEnabled){
        const float boxPadding = Theme::dpi(1.0f);
        const float boxSize = fontSize + boxPadding * 2.0f;
        ImGui::SetCursorScreenPos(ImVec2(x, headerMin.y + (height - boxSize) * 0.5f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(boxPadding, boxPadding));
        bool value = enabled && !enabledMixed;
        ImGui::BeginDisabled(readOnly);
        if (enabledMixed) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
        ClipPropertyKey enabledKey;
        ClipRecordHooks::propertyOf(cpType, "enabled", enabledKey);
        if (ImGui::Checkbox("##enabled", &value) &&
            !recordPropertyToggle(sceneProject, entities, cpType, enabledKey, enabledMixed ? true : value)){
            const bool newValue = enabledMixed ? true : value;
            MultiPropertyCmd* multiCmd = new MultiPropertyCmd();
            for (Entity entity : entities){
                multiCmd->addPropertyCmd<bool>(project, sceneProject->id, entity, cpType, "enabled", newValue);
            }
            multiCmd->setNoMerge();
            CommandHandle::get(project->getSelectedSceneId())->addCommand(multiCmd);
        }
        if (enabledMixed) ImGui::PopItemFlag();
        ImGui::EndDisabled();
        ImGui::PopStyleVar();
        ImGui::SetItemTooltip("Enabled: a disabled %s is skipped at runtime", displayName.c_str());
        x = ImGui::GetItemRectMax().x + style.ItemInnerSpacing.x;
    }

    addBoldText(drawList, ImVec2(x, textY), textColor, displayName.c_str());

    // kebab button at the right edge, same menu as a right click on the header
    const char* popupId = "component_menu";
    const float buttonWidth = fontSize + style.FramePadding.x;

    // Unity's Presets button, left of the kebab (scene-check-presets-build-content R24)
    const char* presetsPopupId = "component_presets";
    ImGui::SetCursorScreenPos(ImVec2(headerMax.x - buttonWidth * 2.0f - style.FramePadding.x * 0.5f - style.ItemInnerSpacing.x, headerMin.y));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, style.Colors[ImGuiCol_TextDisabled]);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, (height - fontSize) * 0.5f));
    const bool presetsClicked = ImGui::Button(ICON_FA_SLIDERS "##component_presets_button", ImVec2(buttonWidth, height));
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    if (UIProbe::enabled()) UIProbe::item("component.presets." + Catalog::getComponentName(cpType, true));
    ImGui::SetItemTooltip("Presets: apply a saved preset of this %s, or save its values as one", displayName.c_str());
    if (presetsClicked) ImGui::OpenPopup(presetsPopupId);
    drawComponentPresetsPopup(presetsPopupId, sceneProject, entities, cpType, readOnly);

    ImGui::SetCursorScreenPos(ImVec2(headerMax.x - buttonWidth - style.FramePadding.x * 0.5f, headerMin.y));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, style.Colors[ImGuiCol_TextDisabled]);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, (height - fontSize) * 0.5f));
    bool menuClicked = ImGui::Button(ICON_FA_ELLIPSIS_VERTICAL "##component_menu_button", ImVec2(buttonWidth, height));
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    ImGui::SetItemTooltip("Component options");

    if (menuClicked || rightClicked){
        ImGui::OpenPopup(popupId);
    }
    handleComponentMenu(popupId, sceneProject, entities, cpType, isPrefab, open, readOnly);

    if ((prefabOverridden || prefabAdded) && headerHovered && !ImGui::IsPopupOpen(popupId)){
        ImGui::SetTooltip("%s", prefabAdded ? "Added Component: this Prefab instance added it. Right click to apply or revert." :
            "Modified Component: this Prefab instance overrides some of its values (bold). Right click to apply or revert.");
    }

    ImGui::SetCursorScreenPos(afterHeader);
    ImGui::PopID();

    return open;
}

void editor::InspectorWindow::drawAudioSourceSlots(SceneProject* sceneProject, Entity owner, bool readOnly){
    Scene* scene = sceneProject->scene;
    for (Entity slot : AudioSourceSlots::getSlots(scene, owner)) {
        const std::vector<Entity> slotEntities = {slot};
        PrefabObjectRef ref;
        const bool isPrefab = project->findPrefabObject(sceneProject->id, slot, ref);
        ImGui::PushID("audio_source_slot");
        ImGui::PushID(static_cast<int>(slot));
        // (its rows are not in the Inspector layout: that names one component of a type)
        if (drawComponentHeader(sceneProject, slotEntities, ComponentType::AudioSourceComponent, isPrefab, readOnly)) {
            beginPrefabComponent(sceneProject, slotEntities, ComponentType::AudioSourceComponent, readOnly);
            if (readOnly) ImGui::BeginDisabled(true);
            drawAudioComponent(ComponentType::AudioSourceComponent, sceneProject, slotEntities);
            if (readOnly) ImGui::EndDisabled();
            endPrefabComponent();
        }
        ImGui::PopID();
        ImGui::PopID();
    }
}

void editor::InspectorWindow::drawAddComponentButton(SceneProject* sceneProject, const std::vector<Entity>& entities, bool readOnly, bool forceOpen){
    const ImGuiStyle& style = ImGui::GetStyle();

    // Components this editor does not know, kept in the file (docs/data-safety.md)
    if (entities.size() == 1 && sceneProject && sceneProject->scene) {
        if (const PreservedStore* store = findPreservedStore(sceneProject->scene)) {
            for (const std::string& name : store->preservedComponentNames(entities[0])) {
                ImGui::PushID(name.c_str());
                ImGui::Dummy(ImVec2(0.0f, style.ItemSpacing.y));
                ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION " %s", name.c_str());
                ImGui::SameLine();
                ImGui::TextDisabled("not loaded: this editor does not know it; kept in the file");
                ImGui::SameLine();
                ImGui::BeginDisabled(readOnly);
                if (ImGui::SmallButton("Remove")) {
                    CommandHandle::get(sceneProject->id)->addCommandNoMerge(
                        new RemovePreservedComponentCmd(project, sceneProject->id, entities[0], name));
                }
                ImGui::EndDisabled();
                ImGui::SetItemTooltip("Remove it from the GameObject: the next save leaves it out");
                ImGui::PopID();
            }
        }
    }

    ImGui::Dummy(ImVec2(0.0f, style.ItemSpacing.y));
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0.0f, style.ItemSpacing.y));

    const float avail = ImGui::GetContentRegionAvail().x;
    const float width = std::min(avail, Theme::dpi(230.0f));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail - width) * 0.5f);

    ImGui::BeginDisabled(readOnly);
    if (ImGui::Button("Add Component", ImVec2(width, ImGui::GetFrameHeight() + Theme::dpi(4.0f))) || (forceOpen && !readOnly)) {
        componentAddDialog.open(
            [this, sceneProject, entities](ComponentType cpType) {
                addComponents(sceneProject, entities, cpType);
            },
            [this, sceneProject, entities](ComponentType cpType) {
                // Check if component can be added to all selected entities
                for (const Entity& entity : entities) {
                    if (!canAddComponent(sceneProject, entity, cpType)) {
                        return false;
                    }
                }
                return true;
            },
            [](){},
            [this, sceneProject, entities](){
                openNewScriptDialog(sceneProject, entities, false);
            },
            ImGui::GetItemRectMin(),
            ImGui::GetItemRectMax()
        );
        if (!project->isAnyScenePlaying()) {
            // the scripts the selection can take and does not all have already
            std::vector<ScriptCandidate> scripts;
            for (ScriptCandidate& candidate : ScriptAttach::findProjectScripts(project)) {
                const bool fits = entities.empty() || ScriptAttach::fitsEntity(candidate, sceneProject, entities[0]);
                if (fits && !scriptOnAll(sceneProject, entities, candidate)) scripts.push_back(std::move(candidate));
            }
            componentAddDialog.setScripts(std::move(scripts), [this, sceneProject, entities](const ScriptCandidate& script) {
                attachScriptFile(sceneProject, entities, script.file);
            });
        }
        componentAddDialog.setAudioFilters([this](const std::string& effect) {
            std::string why;
            if (!addAudioEffectToSelection(effect, &why)) Out::warning("Add Component: %s", why.c_str());
        });
    }
    ImGui::EndDisabled();

    ImGui::Dummy(ImVec2(0.0f, style.ItemSpacing.y * 2.0f));

    // the popup opens below the button
    componentAddDialog.show();

    // Unity: a script dropped on the Inspector goes on the selected GameObjects (where nothing
    // smaller takes the drop: ImGui prefers the smallest target)
    if (!readOnly && !project->isAnyScenePlaying()) {
        ImGuiWindow* window = ImGui::GetCurrentWindow();
        if (ImGui::BeginDragDropTargetCustom(window->InnerRect, ImGui::GetID("##inspector_script_drop"))) {
            const ImGuiPayload* peek = ImGui::GetDragDropPayload();
            std::vector<std::string> dropped;
            if (peek && peek->IsDataType("resource_files")) dropped = Util::getStringsFromPayload(peek);
            if (!dropped.empty() && ScriptAttach::isScriptFile(dropped[0])) {
                if (ImGui::AcceptDragDropPayload("resource_files")) {
                    attachScriptFile(sceneProject, entities, dropped[0]);
                    ImGui::SetWindowFocus(InspectorWindow::WINDOW_NAME);
                }
            }
            ImGui::EndDragDropTarget();
        }
    }
}

void editor::InspectorWindow::openNewScriptDialog(SceneProject* sceneProject, const std::vector<Entity>& entities, bool existing){
    Entity firstEntity = entities.empty() ? NULL_ENTITY : entities[0];
    std::string defaultName = "NewScript";
    if (firstEntity != NULL_ENTITY) {
        std::string entityName = sceneProject->scene->getEntityName(firstEntity);
        if (!entityName.empty())
            defaultName = entityName + "Script";
    }
    const uint32_t sceneId = sceneProject->id;
    scriptCreateDialog.open(
        sceneProject->scene,
        firstEntity,
        project->getProjectPath(),
        project->getLuaPath(),
        defaultName,
        [this, sceneId, entities](const std::filesystem::path& headerPath,
                                  const std::filesystem::path& sourcePath,
                                  const std::string& name,
                                  ScriptType type) {
            SceneProject* sceneProject = project->getScene(sceneId);
            if (!sceneProject) return;

            ScriptEntry entry;
            entry.type = type;
            entry.enabled = true;
            if (type == ScriptType::CPP) {
                entry.headerPath = FileUtils::pathToGenericUtf8(headerPath);
                entry.path = FileUtils::pathToGenericUtf8(sourcePath);
                entry.className = name;
            } else if (type == ScriptType::LUA) {
                entry.headerPath.clear();
                entry.path = FileUtils::pathToGenericUtf8(sourcePath);
                entry.className = name; // module (file base) name
            }

            std::vector<Entity> skipped;
            std::string error;
            if (!ScriptAttach::attach(project, sceneProject, entities, entry, -1, skipped, error, nullptr, project->getSelectedSceneId())) {
                Out::warning("%s", error.c_str());
            }
        },
        [](){},
        existing
    );
}

void editor::InspectorWindow::attachScriptFile(SceneProject* sceneProject, const std::vector<Entity>& entities, const std::filesystem::path& file){
    ScriptAttach::attachFile(project, sceneProject, entities, file, project->getSelectedSceneId());
}

bool editor::InspectorWindow::scriptOnAll(SceneProject* sceneProject, const std::vector<Entity>& entities, const ScriptCandidate& candidate) const{
    const fs::path file = candidate.type == ScriptType::LUA ? candidate.file : candidate.source;
    for (Entity entity : entities) {
        const ScriptComponent* component = sceneProject->scene->findComponent<ScriptComponent>(entity);
        if (!component) return false;
        const bool has = std::any_of(component->scripts.begin(), component->scripts.end(), [&](const ScriptEntry& entry) {
            return entry.type == candidate.type && project->scriptSourceFile(entry) == file;
        });
        if (!has) return false;
    }
    return !entities.empty();
}

void editor::InspectorWindow::drawAddScriptPopup(SceneProject* sceneProject, const std::vector<Entity>& entities){
    if (!ImGui::BeginPopup("script_add_menu")) return;

    if (ImGui::IsWindowAppearing()) {
        addScriptCandidates = ScriptAttach::findProjectScripts(project);
        addScriptSearch[0] = '\0';
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(Theme::dpi(240.0f));
    ImGui::InputTextWithHint("##script_search", ICON_FA_MAGNIFYING_GLASS " Search scripts", addScriptSearch, sizeof(addScriptSearch));
    UIProbe::item("inspector.addScript.search");
    const std::string query = search::normalize(addScriptSearch);

    // rows and the message line, inside the child's padding
    const float listHeight = ImGui::GetTextLineHeightWithSpacing() * (addScriptCandidates.size() + 1.0f) + ImGui::GetStyle().WindowPadding.y * 2.0f;
    ImGui::BeginChild("##script_list", ImVec2(Theme::dpi(320.0f), std::min(Theme::dpi(260.0f), listHeight)), false);
    size_t shown = 0;
    for (const ScriptCandidate& candidate : addScriptCandidates) {
        if (!query.empty() && search::normalize(candidate.name).find(query) == std::string::npos) continue;
        shown++;
        const bool attached = scriptOnAll(sceneProject, entities, candidate);
        const bool fits = entities.empty() || ScriptAttach::fitsEntity(candidate, sceneProject, entities[0]);
        const std::string label = std::string(ICON_FA_FILE_CODE " ") + candidate.name + (candidate.type == ScriptType::LUA ? "  [Lua]" : "  [C++]") +
                                  "##" + candidate.file.string();
        ImGui::BeginDisabled(attached || !fits);
        if (ImGui::Selectable(label.c_str(), false)) {
            attachScriptFile(sceneProject, entities, candidate.file);
            ImGui::CloseCurrentPopup();
        }
        UIProbe::item("inspector.addScript.row." + candidate.name);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            std::string tip = ProjectChecks::projectRelative(project->getProjectPath(), candidate.file);
            if (attached) tip += "\nAlready attached";
            else if (!fits) tip += "\nA subclass of " + candidate.baseClass + ": for GameObjects of that class";
            ImGui::SetTooltip("%s", tip.c_str());
        }
    }
    if (shown == 0) {
        ImGui::TextDisabled(addScriptCandidates.empty() ? "No scripts in the project yet" : "No script matches");
    }
    ImGui::EndChild();

    ImGui::Separator();
    if (ImGui::Selectable(ICON_FA_PLUS " New Script...")) {
        openNewScriptDialog(sceneProject, entities, false);
        ImGui::CloseCurrentPopup();
    }
    UIProbe::item("inspector.addScript.new");
    if (ImGui::Selectable(ICON_FA_FOLDER_OPEN " Browse...")) {
        openNewScriptDialog(sceneProject, entities, true);
        ImGui::CloseCurrentPopup();
    }
    UIProbe::item("inspector.addScript.browse");
    ImGui::EndPopup();
}

void editor::InspectorWindow::updateShapePreview(const PrimitiveParameters& shapeParams){
    ImVec4 frameBgColor = ImGui::GetStyle().Colors[ImGuiCol_FrameBg];
    std::shared_ptr<jasperengine::MeshSystem> meshSys = shapePreviewRender.getScene()->getSystem<MeshSystem>();

    MeshComponent meshComp;

    updateMeshShape(meshComp, meshSys.get(), shapeParams);

    shapePreviewRender.applyMesh(Stream::encodeMeshComponent(meshComp), true, true);
    shapePreviewRender.setBackground(Vector4(frameBgColor.x, frameBgColor.y, frameBgColor.z, frameBgColor.w));

    Engine::executeSceneOnce(shapePreviewRender.getScene());
}

void editor::InspectorWindow::updateMeshShape(MeshComponent& meshComp, MeshSystem* meshSys, const PrimitiveParameters& shapeParams){
    switch (shapeParams.geometryType) {
        case 0: // Plane
            meshSys->createPlane(meshComp, shapeParams.planeWidth, shapeParams.planeDepth, shapeParams.planeTiles);
            break;
        case 1: // Box
            meshSys->createBox(meshComp, shapeParams.boxWidth, shapeParams.boxHeight, shapeParams.boxDepth, shapeParams.boxTiles);
            break;
        case 2: // Sphere
            meshSys->createSphere(meshComp, shapeParams.sphereRadius, shapeParams.sphereSlices, shapeParams.sphereStacks);
            break;
        case 3: // Cylinder
            meshSys->createCylinder(meshComp, shapeParams.cylinderBaseRadius, shapeParams.cylinderTopRadius, shapeParams.cylinderHeight, shapeParams.cylinderSlices, shapeParams.cylinderStacks);
            break;
        case 4: // Capsule
            meshSys->createCapsule(meshComp, shapeParams.capsuleBaseRadius, shapeParams.capsuleTopRadius, shapeParams.capsuleHeight, shapeParams.capsuleSlices, shapeParams.capsuleStacks);
            break;
        case 5: // Torus
            meshSys->createTorus(meshComp, shapeParams.torusRadius, shapeParams.torusRingRadius, shapeParams.torusSides, shapeParams.torusRings);
            break;
        case 6: // Wall
            meshSys->createWall(meshComp, shapeParams.wallWidth, shapeParams.wallHeight, shapeParams.wallTiles);
            break;
    }
}

void editor::InspectorWindow::applyPrimitive(SceneProject* sceneProject, const std::vector<Entity>& entities, const PrimitiveParameters& shapeParams){
    MeshSystem* meshSys = sceneProject->scene->getSystem<MeshSystem>().get();
    auto* steps = new MultiPropertyCmd();
    for (Entity entity : entities) {
        // each GameObject's own mesh (its materials and flags) with the primitive's geometry
        MeshComponent meshComp = sceneProject->scene->getComponent<MeshComponent>(entity);
        updateMeshShape(meshComp, meshSys, shapeParams);
        steps->addCommand(std::make_unique<MeshChangeCmd>(project, sceneProject->id, entity, meshComp));
    }
    CommandHandle::get(sceneProject->id)->addCommandNoMerge(steps);
}

void editor::InspectorWindow::syncSubSelection(SceneProject* sceneProject, Entity entity, int tileIndex, int instanceIndex) {
    if (!sceneProject) {
        return;
    }

    project->setSelectedSceneForProperties(sceneProject->id);
    project->setSelectedEntity(sceneProject->id, entity);

    if (!sceneProject->sceneRender) {
        return;
    }

    sceneProject->sceneRender->clearTileSelection();
    sceneProject->sceneRender->clearInstanceSelection();

    if (tileIndex >= 0) {
        sceneProject->sceneRender->selectTile(entity, tileIndex);
    }
    if (instanceIndex >= 0) {
        sceneProject->sceneRender->selectInstance(entity, instanceIndex);
    }

    project->updateSceneRender(sceneProject->id);
}


void editor::InspectorWindow::beginTable(ComponentType cpType, float firstColSize, std::string nameAddon, uint64_t widthKey){
    ImGui::PushItemWidth(-1);
    if (!nameAddon.empty()){
        nameAddon = "_"+nameAddon;
    }
    if (widthKey != 0){
        char key[24];
        std::snprintf(key, sizeof(key), "_%016llx", static_cast<unsigned long long>(widthKey));
        nameAddon += key;
    }
    // Unity keeps one label width (about 40% of the Inspector) so values line up across
    // components; a longer label widens its own table up to half the Inspector, and past that
    // ends with an ellipsis (drawPrefabPropertyLabel), so a narrow Inspector keeps room for values
    const float available = ImGui::GetContentRegionAvail().x;
    const float unityLabelWidth = available * 0.4f;
    firstColSize = std::min(std::max(firstColSize, std::min(unityLabelWidth, Theme::dpi(180.0f))), std::max(unityLabelWidth, available * 0.5f));
    // compact rows, no column divider (the column stays resizable at its edge)
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(ImGui::GetStyle().CellPadding.x, Theme::dpi(1.0f)));
    ImGui::BeginTable(("table_"+Catalog::getComponentName(cpType)+nameAddon).c_str(), 2, ImGuiTableFlags_Resizable);
    ImGui::PopStyleVar();
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, firstColSize);
    ImGui::TableSetupColumn("Value");

}

void editor::InspectorWindow::endTable(){
    ImGui::EndTable();
}

bool editor::InspectorWindow::drawSummaryAddButton(const std::string& label, float trailingReservedWidth, bool enabled, const char* disabledTooltip) {
    ImGui::SameLine();
    float buttonWidth = std::max(0.0f, ImGui::GetContentRegionAvail().x - trailingReservedWidth);

    if (!enabled) {
        ImGui::BeginDisabled();
    }

    // a narrow Inspector cuts the label to the button (whole in a tooltip) instead of the button
    // growing past the panel
    bool clicked = textfit::button(label.c_str(), ImVec2(std::max(buttonWidth, ImGui::GetFrameHeight()), 0));

    if (!enabled && disabledTooltip && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", disabledTooltip);
    }

    if (!enabled) {
        ImGui::EndDisabled();
    }

    return clicked;
}

editor::InspectorWindow::EntityPickerResult editor::InspectorWindow::drawEntityPickerPopup(
        const std::string& popupId, const Signature& filter,
        SceneProject* owningScene, bool includeRelatedScenes,
        Entity currentValue, uint32_t currentValueSceneId,
        const std::vector<Entity>& excludeEntities) {

    EntityPickerResult result;
    if (!ImGui::BeginPopup(popupId.c_str())) return result;

    ImGui::Text("Select GameObject");
    ImGui::Separator();
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputText("##ep_search", entityPickerSearchBuffer, sizeof(entityPickerSearchBuffer));

    if (ImGui::BeginChild("##ep_list", Theme::dpi(ImVec2(300.0f, 220.0f)), true)) {
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ImGui::GetStyle().ItemSpacing.y);

        std::string searchStr = entityPickerSearchBuffer;
        for (char& c : searchStr) c = (char)tolower((unsigned char)c);

        // Build list of (SceneProject*, storedSceneId) to display: storedSceneId = 0 for the owning
        // scene's GameObjects, the scene's id for those of the scenes loaded with it (its parents,
        // children and siblings: Project::getRelatedScenes), which the runtime resolves together
        std::vector<std::pair<SceneProject*, uint32_t>> scenesToShow;
        scenesToShow.emplace_back(owningScene, (uint32_t)0);
        std::vector<std::string> notOpen;

        if (includeRelatedScenes) {
            for (uint32_t sid : project->getRelatedScenes(owningScene->id)) {
                if (sid == owningScene->id) continue;
                SceneProject* related = project->getScene(sid);
                if (!related) continue;
                if (related->scene) {
                    scenesToShow.emplace_back(related, sid);
                } else {
                    notOpen.push_back(related->name);
                }
            }
        }
        const std::vector<uint32_t> ownChildren = project->getChildScenes(owningScene->id);
        auto relation = [&](uint32_t sid) -> const char* {
            if (std::find(ownChildren.begin(), ownChildren.end(), sid) != ownChildren.end()) return "child";
            const std::vector<uint32_t> itsChildren = project->getChildScenes(sid);
            if (std::find(itsChildren.begin(), itsChildren.end(), owningScene->id) != itsChildren.end()) return "parent";
            return "related";
        };

        bool anyVisible = false;
        for (auto& [sp, storedSceneId] : scenesToShow) {
            if (storedSceneId != 0) {
                ImGui::SeparatorText((std::string(ICON_FA_LAYER_GROUP "  ") + sp->name + " (" + relation(storedSceneId) + ")").c_str());
            }
            bool sceneMatches = false;
            if (!searchStr.empty() && storedSceneId != 0) {
                std::string slow = sp->name;
                for (char& c : slow) c = (char)tolower((unsigned char)c);
                sceneMatches = slow.find(searchStr) != std::string::npos;
            }

            for (Entity e : sp->entities) {
                if (!sp->scene->isEntityCreated(e)) continue;
                if (filter.any() && (sp->scene->getSignature(e) & filter) != filter) continue;
                if (storedSceneId == 0 &&
                    std::find(excludeEntities.begin(), excludeEntities.end(), e) != excludeEntities.end()) continue;

                std::string ename = sp->scene->getEntityName(e);
                if (ename.empty()) ename = "GameObject " + std::to_string(e);

                if (!searchStr.empty() && !sceneMatches) {
                    std::string elow = ename;
                    for (char& c : elow) c = (char)tolower((unsigned char)c);
                    if (elow.find(searchStr) == std::string::npos) continue;
                }

                anyVisible = true;
                bool isSelected = (e == currentValue && storedSceneId == currentValueSceneId);
                std::string eicon = HierarchyWindow::getObjectIcon(sp->scene->getSignature(e), sp->scene);
                std::string selId = "##ep_ent_" + std::to_string(storedSceneId) + "_" + std::to_string(e);

                if (ImGui::Selectable(selId.c_str(), isSelected)) {
                    result.chosen = true;
                    result.entity = e;
                    result.sceneId = storedSceneId;
                    ImGui::CloseCurrentPopup();
                }
                UIProbe::item("entityPicker." + std::to_string(sp->id) + "." + std::to_string(e));
                ImGui::SameLine();
                if (storedSceneId != 0)
                    ImGui::Text("%s  %s  [%s]  (%u)", eicon.c_str(), ename.c_str(), sp->name.c_str(), static_cast<unsigned int>(e));
                else
                    ImGui::Text("%s  %s  (%u)", eicon.c_str(), ename.c_str(), static_cast<unsigned int>(e));
            }
        }

        if (!anyVisible) ImGui::TextDisabled("No GameObjects found");
        for (const std::string& name : notOpen) {
            ImGui::TextDisabled("%s  %s (not open)", ICON_FA_LAYER_GROUP, name.c_str());
        }
    }
    ImGui::EndChild();
    ImGui::EndPopup();

    return result;
}

bool editor::InspectorWindow::propertyHeader(std::string label, float secondColSize, bool defChanged, bool child, bool indent){
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2, ImGui::GetStyle().ItemSpacing.y));
    ImGui::TableNextRow();
    if (child){
        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ImGui::ColorConvertFloat4ToU32(ImGui::GetStyle().Colors[ImGuiCol_PopupBg]));
    }
    ImGui::TableNextColumn();
    const float indentWidth = ImGui::GetFontSize();
    if (indent){
        ImGui::Indent(indentWidth);
    }
    if (propertyLabelPrefix){
        const std::function<void()> prefix = std::move(propertyLabelPrefix);
        propertyLabelPrefix = nullptr;
        prefix();
        ImGui::SameLine();
    }
    const ImVec2 labelMin = ImGui::GetCursorScreenPos();
    const ImVec2 labelMax(labelMin.x + ImGui::GetContentRegionAvail().x, labelMin.y + ImGui::GetFrameHeight());
    drawPrefabPropertyLabel(label);
    if (!propertyLabelTooltip.empty()){
        if (ImGui::IsMouseHoveringRect(labelMin, labelMax) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenDisabled)){
            ImGui::SetTooltip("%s", propertyLabelTooltip.c_str());
        }
        propertyLabelTooltip.clear();
    }
    ImGui::SameLine();

    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, ImGui::GetStyle().FramePadding.y));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    bool button = false;
    if (defChanged){
        button = ImGui::Button((ICON_FA_ROTATE_LEFT"##"+label).c_str());
    }

    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);

    if (indent){
        ImGui::Unindent(indentWidth);
    }

    ImGui::TableNextColumn();
    ImGui::SetNextItemWidth(secondColSize);

    return button;
}

namespace {

    using editor::NumericUnit;
    using editor::NumericFieldScope;
    using editor::NumericExpression;
    using editor::NumericContext;

}

bool editor::InspectorWindow::propertyRow(RowPropertyType type, ComponentType cpType, std::string id, std::string label, SceneProject* sceneProject, std::vector<Entity> entities, RowSettings settings){
    bool result = true;

    // The label shows whether the selection's prefab instances override it (propertyHeader);
    // a row that draws none leaves nothing for the next one
    prefabRowProperty = id;
    struct PrefabRowPropertyReset{
        std::string& property;
        ~PrefabRowPropertyReset(){ property.clear(); }
    } prefabRowPropertyReset{prefabRowProperty};

    // Script properties and submesh fields are per entity, a selection may not share all of them
    entities.erase(std::remove_if(entities.begin(), entities.end(), [&](Entity entity){
        return !Catalog::findProperty(sceneProject->scene, entity, cpType, id).ref;
    }), entities.end());
    if (entities.empty()){
        return false;
    }
    recordLayoutRow(type, cpType, id, label, sceneProject, entities);

    // Record (anim-properties spec 10): a row of an animatable property is a record source;
    // Unity tints the fields Record keys (animated ones stronger)
    bool rowRecorded = false;
    bool rowAnimated = false;
    if (cpType != ComponentType::Transform && ClipRecordHooks::hasRecordListeners()){
        for (Entity entity : entities){
            const ClipPropertyKey key = rowPropertyKey(sceneProject, entity, cpType, id);
            if (key.empty() || !ClipRecordHooks::claimsProperty(sceneProject->id, entity, key)) continue;
            rowRecorded = true;
            rowAnimated = rowAnimated || ClipRecordHooks::animatesProperty(sceneProject->id, entity, key);
        }
    }
    struct RowTint{
        bool pushed;
        ~RowTint(){ if (pushed) ImGui::PopStyleColor(); }
    } rowTint{rowRecorded};
    if (rowRecorded) ImGui::PushStyleColor(ImGuiCol_FrameBg, ImLerp(Theme::Colors::ErrorText, ImVec4(0, 0, 0, 1), rowAnimated ? 0.55f : 0.78f));

    // S106 R80: what a linked map owns (a Level's or an object's place, the fields' script
    // properties) is read-only here; MCP refuses it with locked_linked
    const bool mapOwned = (cpType == ComponentType::Transform || cpType == ComponentType::LevelComponent || cpType == ComponentType::ScriptComponent) &&
        std::any_of(entities.begin(), entities.end(), [&](Entity entity){ return tilemapimport::fileOwned(project, sceneProject, entity, cpType, id); });
    struct MapOwnedRow{
        bool locked;
        ~MapOwnedRow(){ if (locked) ImGui::EndDisabled(); }
    } mapOwnedRow{mapOwned};
    if (mapOwned) ImGui::BeginDisabled(true);

    constexpr float compThreshold = 1e-4;
    constexpr float zeroThreshold = 1e-4;

    if (type == RowPropertyType::Label){
        std::string displayValue;
        bool different = false;

        for (Entity& entity : entities){
            PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
            std::string value = formatPropertyLabelValue(prop);
            if (displayValue.empty()) {
                displayValue = value;
            } else if (displayValue != value) {
                different = true;
            }
        }

        propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), false, settings.child, settings.indent);
        if (different) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
            ImGui::TextUnformatted("---");
            ImGui::PopStyleColor();
        } else {
            ImGui::TextUnformatted(displayValue.c_str());
        }

    }else if (type == RowPropertyType::Vector2){
        propertyRowVector2(cpType, id, label, sceneProject, entities, settings, compThreshold);
    }else if (type == RowPropertyType::Vector3 || type == RowPropertyType::Direction){
        propertyRowVector3(type, cpType, id, label, sceneProject, entities, settings, compThreshold);
    }else if (type == RowPropertyType::Vector4){
        propertyRowVector4(cpType, id, label, sceneProject, entities, settings, compThreshold);
    }else if (type == RowPropertyType::Quat){
        propertyRowQuat(cpType, id, label, sceneProject, entities, settings, compThreshold, zeroThreshold);
    }else if (type == RowPropertyType::Asset){
        propertyRowAsset(cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::String || type == RowPropertyType::MultilineString){
        propertyRowString(type, cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::StringSet && settings.stringChoices){
        propertyRowStringSet(cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::Bool){
        propertyRowBool(cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::Float || type == RowPropertyType::FloatPositive || type == RowPropertyType::Float_0_1 || type == RowPropertyType::HalfCone){
        propertyRowFloat(type, cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::Double || type == RowPropertyType::DoublePositive){
        propertyRowDouble(type, cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::LayerMask){
        propertyRowLayerMask(cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::UInt){
        propertyRowUInt(cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::Int){
        propertyRowInt(cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::Color3L){
        propertyRowColor3L(cpType, id, label, sceneProject, entities, settings, compThreshold);
    }else if (type == RowPropertyType::Curve){
        propertyRowCurve(cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::Color4L){
        propertyRowColor4L(cpType, id, label, sceneProject, entities, settings, compThreshold);
    }else if ((type == RowPropertyType::IntSlider || type == RowPropertyType::UIntSlider) && settings.sliderValues){
        propertyRowIntSlider(type, cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::Enum && settings.enumEntries) {
        propertyRowEnum(cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::Ease) {
        propertyRowEase(cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::Gradient){
        propertyRowGradient(cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::Font){
        propertyRowFont(cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::Texture){
        propertyRowTexture(cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::TextureCube){
        propertyRowTextureCube(cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::Material){
        Material* value = nullptr;
        std::map<Entity, Material> eValue;
        bool dif = false;
        Material* defArr = nullptr;
        for (Entity& entity : entities){
            PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
            defArr = static_cast<Material*>(prop.def);
            eValue[entity] = *static_cast<Material*>(prop.ref);
            if (value){
                if (*value != eValue[entity])
                    dif = true;
            }
            value = &eValue[entity];
        }
        Material newValue = *value;

        bool defChanged = false;
        if (defArr){
            defChanged = (newValue != *defArr);
        }
        if (propertyHeader(label, editor::inspectorwindow::valueWidthBesideHelp(settings), defChanged, settings.child, settings.indent)){
            for (Entity& entity : entities){
                cmd = new PropertyCmd<Material>(project, sceneProject->id, entity, cpType, id, *defArr, settings.onValueChanged);
                submitRowCommand(sceneProject, cpType, id);
                finishProperty = true;
            }
        }

        ImGui::BeginGroup();

        bool receiveIBL = true;
        std::string meshShader;
        if (cpType == ComponentType::MeshComponent && !entities.empty()) {
            const MeshComponent& previewMesh = sceneProject->scene->getComponent<MeshComponent>(entities[0]);
            receiveIBL = previewMesh.receiveIBL;
            // a material without its own shader draws with the mesh's, else the scene's
            meshShader = previewMesh.customShader.empty() ? sceneProject->scene->getDefaultCustomShader(ShaderType::MESH)
                                                          : previewMesh.customShader.path;
        }

        Texture texRender = getMaterialPreview(newValue, id, receiveIBL, meshShader);
        float thumbSize = ImGui::GetFrameHeight() * 3;
        Widgets::image(Backend::getImGuiTexture(texRender.getRender()), ImVec2(thumbSize, thumbSize));
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
            materialButtonGroups[id] = !materialButtonGroups[id];
        }

        unsigned int materialSubmeshIndex = 0;
        bool hasMaterialSubmeshIndex = false;
        auto submeshPos = id.find('[');
        auto submeshEnd = id.find(']');
        if (submeshPos != std::string::npos && submeshEnd != std::string::npos) {
            try {
                materialSubmeshIndex = std::stoul(id.substr(submeshPos + 1, submeshEnd - submeshPos - 1));
                hasMaterialSubmeshIndex = true;
            } catch (const std::exception&) {
                materialSubmeshIndex = 0;
            }
        }

        bool hasLinkedMaterial = false;
        if (sceneProject && hasMaterialSubmeshIndex) {
            for (Entity& entity : entities) {
                if (project->isMaterialFileLinked(sceneProject->id, entity, materialSubmeshIndex)) {
                    hasLinkedMaterial = true;
                    break;
                }
            }
        }

        ImGui::PushStyleColor(ImGuiCol_ChildBg, Theme::Colors::filenameLabel);

        ImVec2 arrowButtonSize = ImGui::CalcItemSize(ImVec2(0, 0), ImGui::GetFrameHeight(), ImGui::GetFrameHeight());
        ImVec2 unlinkButtonSize = arrowButtonSize;
        float frameWidth = -arrowButtonSize.x - unlinkButtonSize.x - ImGui::GetStyle().ItemSpacing.x * 2;
        ImGui::BeginChild("textureframe", ImVec2(frameWidth, ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.y * 2),
            false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

        std::string matName = newValue.name;
        if (!matName.empty()) {
            std::filesystem::path matPath = std::filesystem::path(matName);
            if (!matPath.is_absolute()) {
                matPath = project->getProjectPath() / matPath;
            }
            if (std::filesystem::exists(matPath)) {
                matName = std::filesystem::path(newValue.name).filename().string();
            }
        }
        if (matName.empty()) {
            matName = "< Not defined >";
        }

        float textWidth = ImGui::CalcTextSize(matName.c_str()).x;
        float availWidth = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(availWidth - textWidth - 2);
        ImGui::SetCursorPosY(ImGui::GetStyle().FramePadding.y);
        if (dif)
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        ImGui::Text("%s", matName.c_str());
        if (dif)
            ImGui::PopStyleColor();

        ImGui::EndChild();
        if (!newValue.name.empty()){
            ImGui::SetItemTooltip("%s", newValue.name.c_str());
        }
        ImGui::PopStyleColor();

        ImGui::SameLine();

        if (ImGui::ArrowButton("##toggle_mesh", materialButtonGroups[id] ? ImGuiDir_Up : ImGuiDir_Down)){
            materialButtonGroups[id] = !materialButtonGroups[id];
        }
        UIProbe::item("inspector.materialToggle." + id);

        ImGui::SameLine();

        ImGui::BeginDisabled(!hasLinkedMaterial);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, ImGui::GetStyle().FramePadding.y));

        float currentScale = ImGui::GetFont()->Scale;
        ImGui::SetWindowFontScale(currentScale * 0.75f);

        if (ImGui::Button(ICON_FA_LINK_SLASH "##unlink_material", unlinkButtonSize)){
            if (sceneProject && hasMaterialSubmeshIndex) {
                auto* unlinkCmd = new UnlinkMaterialCmd(project, sceneProject->id, cpType, id, materialSubmeshIndex, entities, settings.onValueChanged);
                CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(unlinkCmd);
                finishProperty = true;
            }
        }

        ImGui::SetWindowFontScale(currentScale);
        ImGui::PopStyleVar();
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip(hasLinkedMaterial ? "Unlink material file" : "Material is not linked to a file");
        }

        ImGui::EndGroup();

        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            std::string materialStr = YAML::Dump(Stream::encodeMaterial(newValue));

            std::vector<char> materialPayload;
            MaterialPayload header{0x4D54524C, NULL_PROJECT_SCENE, NULL_ENTITY, 0};

            if (cpType == ComponentType::MeshComponent && !entities.empty()) {
                header.sceneId = sceneProject->id;
                header.entity = entities[0];

                auto p = id.find('[');
                auto e = id.find(']');
                if (p != std::string::npos && e != std::string::npos) {
                    try {
                        header.submeshIndex = std::stoul(id.substr(p + 1, e - p - 1));
                    } catch (const std::exception&) {
                        header.submeshIndex = 0;
                    }
                }
            }

            materialPayload.resize(sizeof(MaterialPayload) + materialStr.size());
            std::memcpy(materialPayload.data(), &header, sizeof(MaterialPayload));
            std::memcpy(materialPayload.data() + sizeof(MaterialPayload), materialStr.data(), materialStr.size());

            ImGui::SetDragDropPayload("material", materialPayload.data(), materialPayload.size());
            ImGui::Text("Moving material");
            float imageDragSize = 32;
            float availWidth = ImGui::GetCurrentWindow()->Size.x;
            float xPos = (availWidth - imageDragSize) * 0.5f;
            ImGui::SetCursorPosX(xPos);
            Widgets::image(Backend::getImGuiTexture(texRender.getRender()), ImVec2(imageDragSize, imageDragSize));
            ImGui::EndDragDropSource();
        }

        // Material file drop preview state (must be outside drag-drop blocks for restore access)
        static std::string cachedMatDropPath;
        static Material cachedMatDropMaterial;
        static std::map<Entity, Material> matDropOriginals;
        static bool matDropPreviewing = false;
        static std::string matDropPropertyId;

        auto restoreMatDropPreview = [&]() {
            if (matDropPreviewing) {
                for (auto& [ent, origMat] : matDropOriginals) {
                    PropertyData prop = Catalog::findProperty(sceneProject->scene, ent, cpType, matDropPropertyId);
                    if (prop.ref) {
                        Material* matRef = static_cast<Material*>(prop.ref);
                        *matRef = origMat;
                        MeshComponent* mesh = sceneProject->scene->findComponent<MeshComponent>(ent);
                        if (mesh) {
                            auto p = matDropPropertyId.find('[');
                            auto e = matDropPropertyId.find(']');
                            if (p != std::string::npos && e != std::string::npos) {
                                unsigned int sIdx = std::stoul(matDropPropertyId.substr(p + 1, e - p - 1));
                                if (sIdx < mesh->numSubmeshes) {
                                    mesh->submeshes[sIdx].needUpdateTexture = true;
                                }
                            }
                        }
                    }
                }
                matDropPreviewing = false;
                matDropOriginals.clear();
                cachedMatDropPath.clear();
            }
        };

        if (!(ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_Disabled) && ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files", ImGuiDragDropFlags_AcceptBeforeDelivery)) {
                std::vector<std::string> receivedStrings = Util::getStringsFromPayload(payload);

                if (!receivedStrings.empty()) {
                    std::error_code ec;
                    std::filesystem::path relativePath = std::filesystem::relative(receivedStrings[0], project->getProjectPath(), ec);

                    if (ec) {
                        if (payload->IsDelivery()) {
                            restoreMatDropPreview();
                            ImGui::OpenPopup("File Import Error##material");
                        }
                    } else {
                        std::string droppedRelativePath = relativePath.lexically_normal().generic_string();
                        // Material files are project files; the image below is an asset
                        const bool insideAssets = project->isInsideAssetsPath(receivedStrings[0]);
                        const std::string droppedImagePath = editor::inspectorwindow::droppedAssetPath(project, receivedStrings[0], insideAssets);

                        if (Util::isMaterialFile(droppedRelativePath)) {
                            try {
                                if (cachedMatDropPath != droppedRelativePath) {
                                    cachedMatDropPath = droppedRelativePath;
                                    YAML::Node materialNode = DocumentFiles::read(project->getProjectPath() / relativePath, DocumentKind::Material).root;
                                    cachedMatDropMaterial = Stream::decodeMaterial(materialNode);
                                    cachedMatDropMaterial.name = droppedRelativePath;
                                }

                                if (!payload->IsDelivery()) {
                                    // Preview: save originals and apply
                                    if (!matDropPreviewing) {
                                        matDropOriginals.clear();
                                        matDropPropertyId = id;
                                        for (Entity& entity : entities) {
                                            PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
                                            matDropOriginals[entity] = *static_cast<Material*>(prop.ref);
                                        }
                                        matDropPreviewing = true;
                                    }
                                    for (Entity& entity : entities) {
                                        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
                                        Material* matRef = static_cast<Material*>(prop.ref);
                                        // as the link will be: a Sprite or Tilemap keeps its own texture (#978)
                                        Material previewed = cachedMatDropMaterial;
                                        MeshSystem::keepRendererTexture(sceneProject->scene, entity, matDropOriginals[entity], previewed);
                                        if (*matRef != previewed) {
                                            *matRef = previewed;
                                            MeshComponent* mesh = sceneProject->scene->findComponent<MeshComponent>(entity);
                                            if (mesh) {
                                                auto pos = id.find('[');
                                                auto end = id.find(']');
                                                if (pos != std::string::npos && end != std::string::npos) {
                                                    unsigned int sIdx = std::stoul(id.substr(pos + 1, end - pos - 1));
                                                    if (sIdx < mesh->numSubmeshes) {
                                                        mesh->submeshes[sIdx].needUpdateTexture = true;
                                                    }
                                                }
                                            }
                                        }
                                    }
                                } else {
                                    // Delivery: restore originals, then issue commands
                                    restoreMatDropPreview();

                                    for (Entity& entity : entities) {
                                        auto pos = id.find('[');
                                        auto end = id.find(']');
                                        if (pos != std::string::npos && end != std::string::npos) {
                                            unsigned int sIdx = std::stoul(id.substr(pos + 1, end - pos - 1));
                                            cmd = new LinkMaterialCmd(project, sceneProject->id, entity, cpType, id, sIdx, cachedMatDropMaterial, settings.onValueChanged);
                                        } else {
                                            cmd = new PropertyCmd<Material>(project, sceneProject->id, entity, cpType, id, cachedMatDropMaterial, settings.onValueChanged);
                                        }
                                        submitRowCommand(sceneProject, cpType, id);
                                        finishProperty = true;
                                    }

                                    cachedMatDropPath.clear();
                                    ImGui::SetWindowFocus(InspectorWindow::WINDOW_NAME);
                                }
                            } catch (const std::exception& e) {
                                Out::error("Error loading material file '%s': %s", droppedRelativePath.c_str(), e.what());
                            }
                        } else if (Util::isImageFile(droppedRelativePath)) {
                            std::string baseTexId = id + ".baseColorTexture";

                            if (!payload->IsDelivery()) {
                                // Preview: save originals and apply texture
                                if (!matDropPreviewing) {
                                    matDropOriginals.clear();
                                    matDropPropertyId = id;
                                    for (Entity& entity : entities) {
                                        PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
                                        matDropOriginals[entity] = *static_cast<Material*>(prop.ref);
                                    }
                                    matDropPreviewing = true;
                                }
                                for (Entity& entity : entities) {
                                    PropertyData prop = Catalog::findProperty(sceneProject->scene, entity, cpType, id);
                                    Material* matRef = static_cast<Material*>(prop.ref);
                                    if (matRef->baseColorTexture != Texture(droppedImagePath)) {
                                        matRef->baseColorTexture = Texture(droppedImagePath);
                                        MeshComponent* mesh = sceneProject->scene->findComponent<MeshComponent>(entity);
                                        if (mesh) {
                                            auto pos = id.find('[');
                                            auto end = id.find(']');
                                            if (pos != std::string::npos && end != std::string::npos) {
                                                unsigned int sIdx = std::stoul(id.substr(pos + 1, end - pos - 1));
                                                if (sIdx < mesh->numSubmeshes) {
                                                    mesh->submeshes[sIdx].needUpdateTexture = true;
                                                }
                                            }
                                        }
                                    }
                                }
                            } else {
                                // Delivery: restore originals, then issue texture command
                                restoreMatDropPreview();

                                if (insideAssets) {
                                    Texture texture(droppedImagePath);
                                    for (Entity& entity : entities) {
                                        cmd = new PropertyCmd<Texture>(project, sceneProject->id, entity, cpType, baseTexId, texture, settings.onValueChanged);
                                        submitRowCommand(sceneProject, cpType, id);
                                        finishProperty = true;
                                    }
                                } else {
                                    Backend::getApp().registerOutsideAssetsAlert(receivedStrings[0]);
                                }

                                cachedMatDropPath.clear();
                                ImGui::SetWindowFocus(InspectorWindow::WINDOW_NAME);
                            }
                        }
                    }
                }
            }
            ImGui::EndDragDropTarget();
        } else if (matDropPreviewing && matDropPropertyId == id) {
            // Drag ended without delivery — restore preview
            restoreMatDropPreview();
        }

        if (EditorModal::begin("File Import Error##material", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("Selected file must be within the project directory.");
            EditorModal::message("Selected file must be within the project directory.");
            ImGui::Separator();

            float buttonWidth = 120;
            float windowWidth = ImGui::GetWindowSize().x;
            ImGui::SetCursorPosX((windowWidth - buttonWidth) * 0.5f);
            if (EditorModal::button("OK", "ok", ImVec2(120, 0))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        result = materialButtonGroups[id];

    }else if (type == RowPropertyType::LocalEntity){
        propertyRowLocalEntity(cpType, id, label, sceneProject, entities, settings);
    }else if (type == RowPropertyType::ExternalEntity){
        propertyRowExternalEntity(cpType, id, label, sceneProject, entities, settings);
    }

    if (ImGui::IsItemDeactivatedAfterEdit() || finishProperty) {
        if (cmd){
            cmd->setNoMerge();
            cmd = nullptr;
        }
        finishProperty = false;
        // a recorded edit: one key edit per row edit
        finishRecordRow();
    }

    return result;
}

// ---- Record sources (animation clips 9.R5) ----

bool editor::InspectorWindow::recordRowEdit(SceneProject* sceneProject, ComponentType cpType, const std::string& id,
                                            const std::vector<Entity>& entities, const std::function<std::vector<float>(Entity)>& valueOf){
    if (!sceneProject || cpType != ComponentType::Transform) return false;
    const std::vector<ClipChannel> channels = ClipRecordHooks::channelsOf(cpType, id);
    if (channels.size() != 1) return false;
    const ClipChannel channel = channels.front();
    if (!ClipRecordHooks::claimsAny(sceneProject->id, entities, channel)) return false;
    const std::string mergeKey = ClipRecordHooks::gestureMergeKey(RecordSource::Inspector, nullptr);
    for (Entity entity : entities){
        // the selection's GameObjects Record does not key stay as they are
        if (!ClipRecordHooks::claims(sceneProject->id, entity, channel)) continue;
        ClipRecordValue value;
        value.channel = channel;
        value.value = valueOf(entity);
        ClipRecordHooks::record(sceneProject->id, entity, value, mergeKey);
    }
    return true;
}

editor::ClipPropertyKey editor::InspectorWindow::rowPropertyKey(SceneProject* sceneProject, Entity entity, ComponentType cpType, const std::string& id) const{
    ClipPropertyKey key;
    if (!sceneProject || !sceneProject->scene) return key;
    if (cpType == ComponentType::ScriptComponent){
        // "scripts[N].<field>": a declared property (or enabled) of a Lua script
        if (id.compare(0, 8, "scripts[") != 0) return key;
        const size_t close = id.find("].", 8);
        if (close == std::string::npos) return key;
        const size_t index = (size_t)std::strtoul(id.c_str() + 8, nullptr, 10);
        const ScriptComponent* scripts = sceneProject->scene->findComponent<ScriptComponent>(entity);
        if (!scripts || index >= scripts->scripts.size() || scripts->scripts[index].type != ScriptType::LUA) return key;
        return ClipRecordHooks::scriptPropertyOf(scripts->scripts[index].className, id.substr(close + 2));
    }
    ClipRecordHooks::propertyOf(cpType, id, key);
    return key;
}

bool editor::InspectorWindow::recordPropertyCommand(SceneProject* sceneProject, ComponentType cpType, const std::string& id, Command* command){
    const RecordablePropertyCommand* recordable = dynamic_cast<const RecordablePropertyCommand*>(command);
    std::vector<std::pair<Entity, std::vector<float>>> values;
    if (!sceneProject || !ClipRecordHooks::hasRecordListeners() || !recordable || !recordable->newValueFloats(values)) return false;
    bool claimed = false;
    for (const auto& entry : values){
        const ClipPropertyKey key = rowPropertyKey(sceneProject, entry.first, cpType, id);
        if (!key.empty() && ClipRecordHooks::claimsProperty(sceneProject->id, entry.first, key)) claimed = true;
    }
    if (!claimed) return false;
    const std::string mergeKey = ClipRecordHooks::gestureMergeKey(RecordSource::Inspector, nullptr);
    for (const auto& entry : values){
        // the selection's GameObjects Record does not key stay as they are
        const ClipPropertyKey key = rowPropertyKey(sceneProject, entry.first, cpType, id);
        if (key.empty() || !ClipRecordHooks::claimsProperty(sceneProject->id, entry.first, key)) continue;
        anim::PropertyRef ref;
        anim::parsePropertyRef(key.component, key.property, ref);
        const anim::PropertyBinding binding = anim::bindProperty(sceneProject->scene, entry.first, ref, 0);
        if (binding.status != anim::PropertyBindStatus::Bound) continue;
        // the stored value the row computed (linear colours, cone cosines) in the keys' units
        float value[4] = {0, 0, 0, 0};
        for (size_t k = 0; k < 4 && k < entry.second.size(); k++) value[k] = entry.second[k];
        anim::storedToKey(binding.kind, binding.display, value, binding.width);
        ClipRecordValue recorded;
        recorded.channel = ClipChannel::Property;
        recorded.property = key;
        recorded.value.assign(value, value + binding.width);
        ClipRecordHooks::record(sceneProject->id, entry.first, recorded, mergeKey);
    }
    return true;
}

void editor::InspectorWindow::submitRowCommand(SceneProject* sceneProject, ComponentType cpType, const std::string& id){
    if (cpType != ComponentType::Transform && cmd && recordPropertyCommand(sceneProject, cpType, id, cmd)){
        delete cmd;
        cmd = nullptr;
        return;
    }
    // S94 F27: a camera bound set by hand turns Auto Resize and the Orthographic Size off in the same
    // undo step (as Camera's Lua setters); always a MultiPropertyCmd, so a drag's frames merge
    if (cpType == ComponentType::CameraComponent && cmd && (id == "left" || id == "right" || id == "bottom" || id == "top")){
        auto* multi = new MultiPropertyCmd();
        const EntityEdit* edit = dynamic_cast<const EntityEdit*>(cmd);
        const std::vector<Entity> edited = edit ? edit->editedEntities() : std::vector<Entity>();
        multi->addCommand(std::unique_ptr<Command>(cmd));
        for (Entity entity : edited){
            const CameraComponent* camera = sceneProject->scene->findComponent<CameraComponent>(entity);
            if (camera && camera->autoResize)
                multi->addPropertyCmd<bool>(project, sceneProject->id, entity, cpType, "autoResize", false);
            if (camera && camera->orthographicSize != 0.0f)
                multi->addPropertyCmd<float>(project, sceneProject->id, entity, cpType, "orthographicSize", 0.0f);
        }
        cmd = multi;
    }
    // S105 R10, R44: a light's type that cannot keep its Mixed mode or Discoball pattern resets them in
    // the same undo step (as set_properties does)
    if (cpType == ComponentType::LightComponent && cmd && id == "type"){
        std::vector<std::pair<Entity, std::vector<float>>> types;
        const RecordablePropertyCommand* recordable = dynamic_cast<const RecordablePropertyCommand*>(cmd);
        if (recordable && recordable->newValueFloats(types)){
            auto* multi = new MultiPropertyCmd();
            multi->addCommand(std::unique_ptr<Command>(cmd));
            for (const auto& [entity, value] : types){
                const LightComponent* light = sceneProject->scene->findComponent<LightComponent>(entity);
                if (!light || value.empty()) continue;
                const lightmode::TypeResets resets = lightmode::typeResets(light->bakeMode, light->pattern, (LightType)(int)value[0]);
                if (resets.bakeMode)
                    multi->addPropertyCmd<int>(project, sceneProject->id, entity, cpType, "bakeMode", (int)LightBakeMode::REALTIME);
                if (resets.pattern)
                    multi->addPropertyCmd<int>(project, sceneProject->id, entity, cpType, "pattern", (int)LightPattern::NONE);
            }
            cmd = multi;
        }
    }
    CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
}

bool editor::InspectorWindow::recordPropertyToggle(SceneProject* sceneProject, const std::vector<Entity>& entities, ComponentType cpType,
                                                   const ClipPropertyKey& key, bool value){
    (void)cpType;
    if (!sceneProject || key.empty() || !ClipRecordHooks::claimsAnyProperty(sceneProject->id, entities, key)) return false;
    // one key edit per click
    const std::string mergeKey;
    for (Entity entity : entities){
        if (!ClipRecordHooks::claimsProperty(sceneProject->id, entity, key)) continue;
        ClipRecordValue recorded;
        recorded.channel = ClipChannel::Property;
        recorded.property = key;
        recorded.value = {value ? 1.0f : 0.0f};
        ClipRecordHooks::record(sceneProject->id, entity, recorded, mergeKey);
    }
    return true;
}

void editor::InspectorWindow::finishRecordRow(){
    // the row's record gesture (only the Inspector's: another source's stays open)
    ClipRecordHooks::endGesture(RecordSource::Inspector);
}

bool editor::InspectorWindow::setMorphWeight(SceneProject* sceneProject, const std::vector<Entity>& entities, int index, float value){
    if (!sceneProject || !sceneProject->scene || index < 0 || index >= MAX_MORPHTARGETS || !std::isfinite(value)) return false;
    Scene* scene = sceneProject->scene;
    // meshes with blend shapes (the rows show for those only)
    std::vector<Entity> meshes;
    for (Entity entity : entities){
        const MeshComponent* mesh = scene->findComponent<MeshComponent>(entity);
        bool morphs = false;
        for (unsigned int s = 0; mesh && s < mesh->numSubmeshes; s++) morphs = morphs || mesh->submeshes[s].hasMorphTarget;
        if (morphs) meshes.push_back(entity);
    }
    if (meshes.empty()) return false;
    // Record keys the claimed meshes (the others stay as they are)
    if (ClipRecordHooks::claimsAny(sceneProject->id, meshes, ClipChannel::Morph)){
        const std::string mergeKey = ClipRecordHooks::gestureMergeKey(RecordSource::Inspector, nullptr);
        for (Entity entity : meshes){
            if (!ClipRecordHooks::claims(sceneProject->id, entity, ClipChannel::Morph)) continue;
            const MeshComponent& mesh = scene->getComponent<MeshComponent>(entity);
            ClipRecordValue record;
            record.channel = ClipChannel::Morph;
            record.value.assign(mesh.morphWeights, mesh.morphWeights + MAX_MORPHTARGETS);
            record.value[(size_t)index] = value;
            ClipRecordHooks::record(sceneProject->id, entity, record, mergeKey);
        }
        return true;
    }
    std::vector<editor::MorphWeightsCmd::Target> targets;
    for (Entity entity : meshes){
        const MeshComponent& mesh = scene->getComponent<MeshComponent>(entity);
        editor::MorphWeightsCmd::Target target;
        target.entity = entity;
        std::copy(mesh.morphWeights, mesh.morphWeights + MAX_MORPHTARGETS, target.after.begin());
        target.after[(size_t)index] = value;
        targets.push_back(target);
    }
    auto* weightsCommand = new editor::MorphWeightsCmd(project, sceneProject->id, targets);
    weightsCommand->setEditedWeights({(size_t)index});   // the row's weight is the edit, the others as shown
    Command* command = weightsCommand;
    if (!CommandHandle::get(sceneProject->id)->addCommand(command)) return false;
    morphEditScene = sceneProject->id;
    return true;
}

void editor::InspectorWindow::finishMorphEdit(){
    // the next slider edit is its own undo step (the history is marked; no pointer is kept)
    if (morphEditScene != 0 && project->getScene(morphEditScene)) CommandHandle::get(morphEditScene)->mark();
    morphEditScene = 0;
    finishRecordRow();
}

void editor::InspectorWindow::drawBlendShapes(SceneProject* sceneProject, const std::vector<Entity>& entities){
    Scene* scene = sceneProject->scene;
    // meshes with morph targets only
    std::vector<Entity> meshes;
    for (Entity entity : entities){
        const MeshComponent* mesh = scene->findComponent<MeshComponent>(entity);
        bool morphs = false;
        for (unsigned int s = 0; mesh && s < mesh->numSubmeshes; s++) morphs = morphs || mesh->submeshes[s].hasMorphTarget;
        if (morphs) meshes.push_back(entity);
    }
    if (meshes.empty() || meshes.size() != entities.size()) return;

    // the target names of the first mesh (its own, from the model file: two meshes of a model can
    // name their targets differently), else its model's (the ModelComponent on it or an ancestor)
    std::map<int, std::string> names;
    const std::vector<std::string>& ownNames = scene->getComponent<MeshComponent>(meshes.front()).morphTargetNames;
    for (size_t i = 0; i < ownNames.size(); i++) names[(int)i] = ownNames[i];
    Entity owner = ownNames.empty() ? meshes.front() : NULL_ENTITY;
    for (int depth = 0; owner != NULL_ENTITY && depth < 256; depth++){
        if (const ModelComponent* model = scene->findComponent<ModelComponent>(owner)){
            for (const auto& entry : model->morphNameMapping) names[entry.second] = entry.first;
            break;
        }
        const Transform* transform = scene->findComponent<Transform>(owner);
        owner = transform ? transform->parent : NULL_ENTITY;
    }
    // the meshes' own target count (their morph position attributes)
    int count = 0;
    for (Entity entity : meshes){
        const MeshComponent& mesh = scene->getComponent<MeshComponent>(entity);
        for (unsigned int s = 0; s < mesh.numSubmeshes; s++){
            int targets = 0;
            for (int a = (int)AttributeType::MORPHTARGET0; a <= (int)AttributeType::MORPHTARGET7; a++){
                if (mesh.submeshes[s].attributes.count((AttributeType)a)) targets++;
            }
            count = std::max(count, targets);
        }
    }
    if (count == 0) count = names.empty() ? MAX_MORPHTARGETS : std::min(MAX_MORPHTARGETS, names.rbegin()->first + 1);

    if (!ImGui::TreeNodeEx("Blend Shapes##mesh_blend_shapes", ImGuiTreeNodeFlags_SpanAvailWidth)) return;
    const bool recording = ClipRecordHooks::claimsAny(sceneProject->id, meshes, ClipChannel::Morph);
    size_t claimed = 0;
    bool animated = false;
    for (Entity entity : meshes){
        if (ClipRecordHooks::claims(sceneProject->id, entity, ClipChannel::Morph)) claimed++;
        animated = animated || ClipRecordHooks::animates(sceneProject->id, entity, ClipChannel::Morph);
    }
    if (recording && claimed < meshes.size()){
        ImGui::TextColored(Theme::Colors::WarningText, "Record keys %zu of the %zu selected; the others stay as they are", claimed, meshes.size());
    }
    // Unity: animated fields red, fields Record would start keying fainter
    const ImVec4 recordTint = ImLerp(Theme::Colors::ErrorText, ImVec4(0, 0, 0, 1), animated ? 0.55f : 0.78f);
    beginTable(ComponentType::MeshComponent, getLabelSize("Blend Shape 00"), "mesh_blend_shapes");
    for (int i = 0; i < count; i++){
        float value = scene->getComponent<MeshComponent>(meshes.front()).morphWeights[i];
        bool mixed = false;
        for (Entity entity : meshes){
            mixed = mixed || std::fabs(scene->getComponent<MeshComponent>(entity).morphWeights[i] - value) > 1e-5f;
        }
        auto it = names.find(i);
        const std::string label = it != names.end() && !it->second.empty() ? it->second : "Weight " + std::to_string(i);
        propertyHeader(label);
        ImGui::PushID(i);
        // Unity tints the fields Record keys
        if (recording) ImGui::PushStyleColor(ImGuiCol_FrameBg, recordTint);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderFloat("##weight", &value, 0.0f, 1.0f, mixed ? "--" : "%.3f")){
            setMorphWeight(sceneProject, meshes, i, value);
        }
        if (recording) ImGui::PopStyleColor();
        if (ImGui::IsItemDeactivated()) finishMorphEdit();
        ImGui::SetItemTooltip("%s", !recording ? "The blend shape's weight (0 to 1)"
                                    : claimed < meshes.size() ? "Record keys this weight at the playhead on the selected meshes it animates; the others stay as they are"
                                    : "Record keys this weight at the playhead");
        ImGui::PopID();
    }
    endTable();
    ImGui::TreePop();
}

bool editor::InspectorWindow::propertyRowWithAutoButton(RowPropertyType propType, ComponentType cpType, std::string id, std::string label, std::string autoId, std::string autoLabel, SceneProject* sceneProject, std::vector<Entity> entities, RowSettings settings) {
    auto onValueChanged = settings.onValueChanged;
    settings.onValueChanged = [this, sceneProject, entities, cpType, autoId, onValueChanged]() {
        if (onValueChanged) {
            onValueChanged();
        }
        for (auto& entity : entities){
            PropertyData autoProp = Catalog::findProperty(sceneProject->scene, entity, cpType, autoId);
            bool* autoVal = static_cast<bool*>(autoProp.ref);
            if (autoVal && *autoVal) {
                editor::MultiPropertyCmd* cmd = new editor::MultiPropertyCmd();
                cmd->addPropertyCmd<bool>(project, sceneProject->id, entity, cpType, autoId, false);
                cmd->setNoMerge();
                CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
            }
        }
    };

    std::string helpText = settings.help;
    settings.help = "";

    bool rowChanged = propertyRow(propType, cpType, id, label, sceneProject, entities, settings);

    ImGui::SameLine();
    bool allAuto = true;
    bool anyAuto = false;
    for (auto& entity : entities){
        PropertyData autoProp = Catalog::findProperty(sceneProject->scene, entity, cpType, autoId);
        bool val = autoProp.ref && *static_cast<bool*>(autoProp.ref);
        if (val) anyAuto = true;
        else allAuto = false;
    }

    if (allAuto) {
        ImGui::PushStyleColor(ImGuiCol_Button, Theme::Colors::ButtonActivated);
    } else if (anyAuto) {
        ImGui::PushStyleColor(ImGuiCol_Button, Theme::Colors::ButtonActivated);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyle().Colors[ImGuiCol_Button]);
    }

    float btnPaddingY = std::max(0.0f, (ImGui::GetFrameHeight() - ImGui::GetFontSize()) / 2.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x / 4.0f, btnPaddingY));

    std::string autoBtnId = ICON_FA_WAND_MAGIC_SPARKLES "##auto_" + id;
    if (ImGui::Button(autoBtnId.c_str())) {
        bool targetValue = !allAuto;
        editor::MultiPropertyCmd* cmdAuto = new editor::MultiPropertyCmd();
        for (auto& entity : entities) {
            cmdAuto->addPropertyCmd<bool>(project, sceneProject->id, entity, cpType, autoId, targetValue);
        }
        cmdAuto->setNoMerge();
        CommandHandle::get(project->getSelectedSceneId())->addCommand(cmdAuto);
    }

    ImGui::PopStyleVar();

    if (anyAuto) {
        ImGui::PopStyleColor(allAuto ? 1 : 2);
    } else {
        ImGui::PopStyleColor(1);
    }

    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", autoLabel.c_str());
    }

    if (!helpText.empty()) {
        ImGui::SameLine(); helpMarker(helpText);
    }

    return rowChanged;
}

void editor::InspectorWindow::drawTransform(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    // Add this code to calculate appropriate step size based on selected scene
    RowSettings settingsPos;
    if (sceneProject && sceneProject->sceneRender) {
        Camera* camera = sceneProject->sceneRender->getCamera();
        if (sceneProject->sceneType == SceneType::SCENE_3D) {
            // For 3D scenes, scale step based on distance from target
            float distanceFromTarget = camera->getDistanceFromTarget();
            settingsPos.stepSize = std::max(0.01f, distanceFromTarget / 200.0f);
        } else {
            // For 2D scenes, use the zoom level
            SceneRender2D* sceneRender2D = static_cast<SceneRender2D*>(sceneProject->sceneRender);
            float zoom = sceneRender2D->getZoom();
            settingsPos.stepSize = std::max(0.01f, zoom * 1.0f);
        }
    }

    // the bones of a character the Pose Animation window poses belong to the pose: read-only
    bool posedBones = false;
    if (PoseEditSession* pose = PoseEditSession::active(); pose && sceneProject && pose->bonesApplied()){
        for (Entity entity : entities){
            if (entity != pose->model() && pose->ownsEntity(sceneProject->id, entity)) posedBones = true;
        }
    }
    if (posedBones){
        ImGui::TextColored(Theme::Colors::WarningText, "Posed by the Pose Animation window (read-only)");
    }
    // Write Bones: Exposed leaves this Transform at rest while the bone moves in the pose
    if (sceneProject && sceneProject->scene && entities.size() == 1 && sceneProject->scene->findComponent<BoneComponent>(entities[0]) &&
            isUnwrittenAnimatorBone(sceneProject->scene, entities[0])){
        ImGui::TextColored(Theme::Colors::WarningText, "Not written to this GameObject (Write Bones: Exposed)");
    }

    // a Lattice Follower's driven channels: LatticeSystem puts them back every frame, so they
    // are shown read-only (Unity's driven properties); the Scene view's tools move the rest
    bool drivenChannel[3] = {false, false, false};
    Entity drivingRest = NULL_ENTITY;
    if (sceneProject && sceneProject->scene) {
        for (Entity entity : entities) {
            for (int channel = 0; channel < 3; channel++) {
                Entity rest = LatticeEditorOps::getFollowerDrivingRest(sceneProject->scene, entity, channel == 0, channel == 1, channel == 2);
                if (rest != NULL_ENTITY) {
                    drivenChannel[channel] = true;
                    drivingRest = rest;
                }
            }
        }
    }

    // Record (animation clips 9.R5): the rows it keys are tinted red (Unity); GameObjects of the
    // selection it does not key stay as they are
    bool recorded[3] = {false, false, false};
    bool animated[3] = {false, false, false};
    const ClipChannel recordChannels[3] = {ClipChannel::Position, ClipChannel::Rotation, ClipChannel::Scale};
    size_t unrecorded = 0;
    if (sceneProject) {
        for (int channel = 0; channel < 3; channel++){
            recorded[channel] = ClipRecordHooks::claimsAny(sceneProject->id, entities, recordChannels[channel]);
            for (Entity entity : entities){
                animated[channel] = animated[channel] || (recorded[channel] && ClipRecordHooks::animates(sceneProject->id, entity, recordChannels[channel]));
            }
        }
        if (recorded[0]) {
            for (Entity entity : entities) {
                if (!ClipRecordHooks::claims(sceneProject->id, entity, ClipChannel::Position)) unrecorded++;
            }
        }
    }
    if (unrecorded > 0) {
        ImGui::TextColored(Theme::Colors::WarningText, "Record keys %zu of the %zu selected; the others stay as they are",
                           entities.size() - unrecorded, entities.size());
    }
    // Unity: an animated row red, a row Record would start keying a fainter red
    const ImVec4 animatedTint = ImLerp(Theme::Colors::ErrorText, ImVec4(0, 0, 0, 1), 0.55f);
    const ImVec4 recordTint = ImLerp(Theme::Colors::ErrorText, ImVec4(0, 0, 0, 1), 0.78f);

    beginTable(cpType, getLabelSize("billboard"));

    settingsPos.unit = NumericUnit::Meters;
    ImGui::BeginDisabled(posedBones || drivenChannel[0]);
    if (recorded[0]) ImGui::PushStyleColor(ImGuiCol_FrameBg, animated[0] ? animatedTint : recordTint);
    propertyRow(RowPropertyType::Vector3, cpType, "position", "Position", sceneProject, entities, settingsPos);
    if (recorded[0]) ImGui::PopStyleColor();
    ImGui::EndDisabled();
    ImGui::BeginDisabled(posedBones || drivenChannel[1]);
    if (recorded[1]) ImGui::PushStyleColor(ImGuiCol_FrameBg, animated[1] ? animatedTint : recordTint);
    propertyRow(RowPropertyType::Quat, cpType, "rotation", "Rotation", sceneProject, entities);
    if (recorded[1]) ImGui::PopStyleColor();
    ImGui::EndDisabled();
    ImGui::BeginDisabled(posedBones || drivenChannel[2]);
    if (recorded[2]) ImGui::PushStyleColor(ImGuiCol_FrameBg, animated[2] ? animatedTint : recordTint);
    propertyRow(RowPropertyType::Vector3, cpType, "scale", "Scale", sceneProject, entities);
    if (recorded[2]) ImGui::PopStyleColor();
    ImGui::EndDisabled();
    propertyRow(RowPropertyType::Bool, cpType, "visible", "Visible", sceneProject, entities);
    propertyRow(RowPropertyType::Bool, cpType, "billboard", "Billboard", sceneProject, entities);

    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_GEAR)){
        ImGui::OpenPopup("menusettings_billboard");
    }
    ImGui::SetNextWindowSizeConstraints(ImVec2(19 * ImGui::GetFontSize(), 0), ImVec2(FLT_MAX, FLT_MAX));
    if (ImGui::BeginPopup("menusettings_billboard")){
        ImGui::Text("Billboard settings");
        ImGui::Separator();

        RowSettings settingsRotation;
        settingsRotation.secondColSize = 12 * ImGui::GetFontSize();

        beginTable(cpType, getLabelSize("cylindrical"));
        propertyRow(RowPropertyType::Bool, cpType, "fakeBillboard", "Fake", sceneProject, entities);
        propertyRow(RowPropertyType::Bool, cpType, "cylindricalBillboard", "Cylindrical", sceneProject, entities);
        propertyRow(RowPropertyType::Quat, cpType, "billboardRotation", "Rotation", sceneProject, entities, settingsRotation);
        endTable();

        ImGui::EndPopup();
    }

    endTable();

    if (drivenChannel[0] || drivenChannel[1] || drivenChannel[2]) {
        std::string channels;
        const char* const names[3] = {"Position", "Rotation", "Scale"};
        for (int channel = 0; channel < 3; channel++) {
            if (drivenChannel[channel]) {
                channels += std::string(channels.empty() ? "" : ", ") + names[channel];
            }
        }
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        ImGui::TextWrapped(ICON_FA_CIRCLE_INFO " %s driven by the Lattice Follower: move its Rest (the Scene view's tools do).", channels.c_str());
        ImGui::PopStyleColor();
        if (entities.size() == 1 && drivingRest != NULL_ENTITY && ImGui::Button(ICON_FA_LOCATION_CROSSHAIRS " Select Rest")) {
            project->clearSelectedEntities(sceneProject->id);
            project->addSelectedEntity(sceneProject->id, drivingRest);
        }
    }
}


editor::InspectorWindow::ShaderUniformRows editor::InspectorWindow::resolveShaderUniformRows(ComponentType cpType, SceneProject* sceneProject, Entity entity){
    ShaderUniformRows rows;
    Scene* scene = sceneProject->scene;

    std::vector<const CustomUniformBlock*> blocks = Catalog::getShaderUniformBlocks(scene, entity, cpType);
    if (cpType == ComponentType::MeshComponent) {
        // a submesh whose material names its own shader takes its values from the material
        // (its rows are in the material section), not from the mesh's shaderUniforms
        if (MeshComponent* mesh = scene->findComponent<MeshComponent>(entity)) {
            blocks.erase(std::remove_if(blocks.begin(), blocks.end(), [mesh](const CustomUniformBlock* block) {
                for (unsigned int s = 0; s < mesh->numSubmeshes; s++) {
                    const Submesh& sub = mesh->submeshes[s];
                    if (!sub.material.shader.empty() && (block == &sub.customVSParams || block == &sub.customFSParams ||
                            block == &sub.customVSDepthParams || block == &sub.customFSDepthParams))
                        return true;
                }
                return false;
            }), blocks.end());
        }
    }
    for (const CustomUniformBlock* block : blocks) {
        for (const ShaderUniform& uniform : block->members) {
            bool listed = false;
            for (const ShaderUniform& existing : rows.members) {
                if (existing.name == uniform.name) {
                    listed = true;
                    break;
                }
            }
            if (!listed)
                rows.members.push_back(uniform);
        }
    }
    rows.warnings = Catalog::getShaderUniformWarnings(blocks);
    rows.buildFailed = Catalog::isCustomShaderBuildFailed(scene, entity, cpType);

    return rows;
}


void editor::InspectorWindow::drawPostProcessUniforms(uint32_t sceneId, const std::vector<PostProcessPass>& passes, size_t index,
                                                const PostProcessShader& resolved){
    if (resolved.buildFailed || !resolved.shader || !resolved.shader->isCreated()){
        if (!passes[index].shader.empty()){
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(1);
            // a failed fork keeps rendering, the runtime falls back to the built-in
            ImGui::TextDisabled("%s", resolved.buildFailed ? "Shader failed to build" : "Building shader...");
        }
        return;
    }

    const ShaderUniformValues& values = passes[index].uniforms;
    // members that follow a global shader value
    const ShaderGlobalBindings& bindings = passes[index].shaderGlobalBindings;
    auto setBindings = [&](const ShaderGlobalBindings& value){
        std::vector<PostProcessPass> newPasses = passes;
        newPasses[index].shaderGlobalBindings = value;
        CommandHandle::get(sceneId)->addCommandNoMerge(
            new ScenePropertyCmd<std::vector<PostProcessPass>>(project, sceneId, "post_process", newPasses));
    };
    const float linkWidth = getGlobalLinkButtonWidth() + ImGui::GetStyle().ItemSpacing.x;
    for (const ShaderUniform& uniform : resolved.block.members){
        ImGui::PushID(uniform.name.c_str());
        const int components = editor::inspectorwindow::uniformComponents(uniform);
        const std::string bound = components > 0 ? ShaderGlobals::getBinding(bindings, uniform.name) : std::string();
        if (!bound.empty()){
            const ShaderManifestProperty* property = resolved.manifest ? resolved.manifest->findProperty(uniform.name) : nullptr;
            const bool color = property && (property->kind == ShaderPropertyKind::COLOR || property->kind == ShaderPropertyKind::HDRCOLOR);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(property && !property->label.empty() ? property->label.c_str() : uniform.name.c_str());
            ImGui::TableSetColumnIndex(1);
            drawBoundGlobalValue(bound, components, color, ImGui::GetContentRegionAvail().x - linkWidth);
            drawGlobalLinkButton(uniform.name, components, bindings, setBindings);
            ImGui::PopID();
            continue;
        }
        // a member the shader's manifest declares (@property): its label, range and widget, and
        // its default while unset (what the engine renders), with a reset arrow once set
        const ShaderManifestProperty* property = resolved.manifest ? resolved.manifest->findProperty(uniform.name) : nullptr;
        if (property && !ShaderUniforms::isReserved(uniform.name) && ShaderUniforms::isEditable(uniform)){
            const bool hasValue = ShaderUniforms::has(values, uniform.name);
            const Vector4 value = hasValue ? ShaderUniforms::get(values, uniform.name) : property->defaultValue;

            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(property->label.empty() ? uniform.name.c_str() : property->label.c_str());
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", uniform.name.c_str());
            bool reset = false;
            if (hasValue){
                ImGui::SameLine();
                ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, ImGui::GetStyle().FramePadding.y));
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
                reset = ImGui::Button(ICON_FA_ROTATE_LEFT "##reset");
                ImGui::SetItemTooltip("Reset to the shader's default");
                ImGui::PopStyleColor(2);
                ImGui::PopStyleVar(2);
            }
            if (reset){
                std::vector<PostProcessPass> newPasses = passes;
                ShaderUniforms::remove(newPasses[index].uniforms, uniform.name);
                CommandHandle::get(sceneId)->addCommandNoMerge(
                    new ScenePropertyCmd<std::vector<PostProcessPass>>(project, sceneId, "post_process", newPasses));
                ImGui::PopID();
                continue;
            }

            ImGui::TableSetColumnIndex(1);
            Vector4 edited;
            bool continuous = true;
            if (drawShaderPropertyValue(*property, "##pp_param_" + uniform.name, value, edited, continuous, components > 0 ? -linkWidth : -1.0f)){
                std::vector<PostProcessPass> newPasses = passes;
                newPasses[index].setUniform(uniform.name, edited);
                Command* passCmd = new ScenePropertyCmd<std::vector<PostProcessPass>>(project, sceneId, "post_process", newPasses);
                if (continuous){
                    // dragging merges into one undo step, closed when the widget is released
                    cmd = passCmd;
                    CommandHandle::get(sceneId)->addCommand(passCmd);
                }else{
                    CommandHandle::get(sceneId)->addCommandNoMerge(passCmd);
                }
            }
            if (ImGui::IsItemHovered() && !ImGui::IsItemActive())
                ImGui::SetTooltip("%s", uniform.name.c_str());
        }else{
            Vector4 newValue;
            if (drawShaderUniformRow(uniform, values, "##pp_uniform_", newValue, components > 0 ? linkWidth : 0.0f)){
                std::vector<PostProcessPass> newPasses = passes;
                newPasses[index].setUniform(uniform.name, newValue);

                // dragging merges into one undo step, closed when the widget is released
                Command* passCmd = new ScenePropertyCmd<std::vector<PostProcessPass>>(project, sceneId, "post_process", newPasses);
                cmd = passCmd;
                CommandHandle::get(sceneId)->addCommand(passCmd);
            }
        }
        // a released drag ends its undo step: the next drag (of any row of the chain, all one
        // scene property) is a step of its own
        if (ImGui::IsItemDeactivatedAfterEdit() && cmd){
            cmd->setNoMerge();
            cmd = nullptr;
        }
        if (components > 0)
            drawGlobalLinkButton(uniform.name, components, bindings, setBindings);
        ImGui::PopID();
    }

    drawShaderUniformWarnings(Catalog::getShaderUniformWarnings({&resolved.block}));
}

void editor::InspectorWindow::drawSubmeshMaterialRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                                      int s, const std::function<void()>& onValueChanged){
    RowSettings settingsFactor;
    settingsFactor.stepSize = 0.01f;
    settingsFactor.secondColSize = 4 * ImGui::GetFontSize();
    settingsFactor.child = true;

    RowSettings settingsMaterial;
    settingsMaterial.child = true;
    settingsMaterial.onValueChanged = onValueChanged;

    settingsFactor.onValueChanged = settingsMaterial.onValueChanged;

    RowSettings settingsAlphaMode = settingsMaterial;
    settingsAlphaMode.enumEntries = &entriesMaterialAlphaMode;

    // with the Sprite Normal Map wand when the Base Texture is an image (both Normal Texture rows)
    RowSettings settingsNormalTexture = normalTextureRowSettings(settingsMaterial, sceneProject, entities, (unsigned int)s);
    settingsNormalTexture.help = "Tangent-space normal map, OpenGL convention (green up). On sprites, tilemaps and polygons it answers "
                                 "Light 2Ds whose Height is above 0; same size and frame layout as the Base Texture.";

    // the shader (built-in Lit, a library shader or a custom file) and its own rows
    beginTable(cpType, getLabelSize("Met. Roug. Texture"), "submeshes_material_shader");
    // one-click setups of the shader, extra pass and state (shader library phase 2)
    drawMaterialPresetRow(cpType, sceneProject, entities, (unsigned int)s, settingsMaterial);
    const bool pbrRows = drawMaterialShaderRows(cpType, sceneProject, entities, (unsigned int)s, settingsMaterial);
    endTable();

    if (pbrRows){
    beginTable(cpType, getLabelSize("Met. Roug. Texture"), "submeshes_material_options");
    propertyRow(RowPropertyType::Color4L, cpType, "submeshes["+std::to_string(s)+"].material.baseColorFactor", "Base Color", sceneProject, entities, settingsMaterial);
    propertyRow(RowPropertyType::Texture, cpType, "submeshes["+std::to_string(s)+"].material.baseColorTexture", "Base Texture", sceneProject, entities,settingsMaterial);
    propertyRow(RowPropertyType::Enum, cpType, "submeshes["+std::to_string(s)+"].material.alphaMode", "Alpha Mode", sceneProject, entities, settingsAlphaMode);
    propertyRow(RowPropertyType::Float_0_1, cpType, "submeshes["+std::to_string(s)+"].material.alphaCutoff", "Alpha Cutoff", sceneProject, entities, settingsFactor);
    propertyRow(RowPropertyType::Float_0_1, cpType, "submeshes["+std::to_string(s)+"].material.foliageTransmission", "Leaf Transmission", sceneProject, entities, settingsFactor);
    propertyRow(RowPropertyType::Float_0_1, cpType, "submeshes["+std::to_string(s)+"].material.metallicFactor", "Metallic Factor", sceneProject, entities, settingsFactor);
    propertyRow(RowPropertyType::Float_0_1, cpType, "submeshes["+std::to_string(s)+"].material.roughnessFactor", "Roughness Factor", sceneProject, entities, settingsFactor);
    propertyRow(RowPropertyType::Texture, cpType, "submeshes["+std::to_string(s)+"].material.metallicRoughnessTexture", "Met. Roug. Texture", sceneProject, entities, settingsMaterial);
    propertyRow(RowPropertyType::Color3L, cpType, "submeshes["+std::to_string(s)+"].material.emissiveFactor", "Emissive Factor", sceneProject, entities, settingsMaterial);
    RowSettings settingsEmission = settingsFactor;
    settingsEmission.help = "Multiplies the Emissive Factor (KHR_materials_emissive_strength): above 1 for emission brighter than the base colour range.";
    propertyRow(RowPropertyType::FloatPositive, cpType, "submeshes["+std::to_string(s)+"].material.emissiveStrength", "Emission Intensity", sceneProject, entities, settingsEmission);
    propertyRow(RowPropertyType::Texture, cpType, "submeshes["+std::to_string(s)+"].material.emissiveTexture", "Emissive Texture", sceneProject, entities, settingsMaterial);
    // docs/specs/baked-probes-and-indirect.md R49: Emission > Global Illumination
    RowSettings settingsEmissionGI;
    settingsEmissionGI.enumEntries = &entriesMaterialEmissionGI;
    settingsEmissionGI.help = "Baked: this material's emission lights the scene's Baked Indirect and light probes (needs a bake). None: it only glows.";
    propertyRow(RowPropertyType::Enum, cpType, "submeshes["+std::to_string(s)+"].material.emissionGI", "Global Illumination", sceneProject, entities, settingsEmissionGI);
    propertyRow(RowPropertyType::Texture, cpType, "submeshes["+std::to_string(s)+"].material.occlusionTexture", "Occlusion Texture", sceneProject, entities, settingsMaterial);
    propertyRow(RowPropertyType::Texture, cpType, "submeshes["+std::to_string(s)+"].material.normalTexture", "Normal Texture", sceneProject, entities, settingsNormalTexture);

    // Tiling and Offset of these maps (Unity's), through the submesh's texture rect
    const std::string materialPrefix = "submeshes[" + std::to_string(s) + "].material.";
    RowSettings settingsUv = settingsMaterial;
    settingsUv.help = "How many times the maps repeat across the mesh's UVs (x, y). The textures must repeat. A GameObject "
                      "whose material is tiled is not drawn in a GPU instancing batch.";
    propertyRow(RowPropertyType::Vector2, cpType, materialPrefix + "uvTransform.scale", "Tiling", sceneProject, entities, settingsUv);
    settingsUv.help = "Moves the maps across the mesh's UVs (x, y), in texture repeats.";
    propertyRow(RowPropertyType::Vector2, cpType, materialPrefix + "uvTransform.offset", "Offset", sceneProject, entities, settingsUv);

    // Stochastic Tiling of these maps (includes/pbr.glsl), its values while it is on
    RowSettings settingsStochastic = settingsMaterial;
    settingsStochastic.help = "Hides the repetition of the material's tiled maps: hexagonal cells each read them at a random offset "
                              "and blend at their borders, every map alike (shadows and reflections too). Up to three reads per "
                              "map where cells meet. Suits organic textures (grass, rock, sand); bricks and tiles lose their grid. "
                              "The textures must repeat. Not on sprites, tilemaps or terrains (their layers have their own).";
    propertyRow(RowPropertyType::Bool, cpType, materialPrefix + "stochasticTiling", "Stochastic Tiling", sceneProject, entities, settingsStochastic);
    const Material& firstMaterial = sceneProject->scene->getComponent<MeshComponent>(entities[0]).submeshes[s].material;
    if (firstMaterial.stochasticTiling){
        RowSettings settingsParam = settingsFactor;
        settingsParam.indent = true;
        settingsParam.help = "Width of one cell in texture repeats (0.25-4). Smaller cells hide the repetition better but cut up large features of the texture.";
        // the ranges MCP takes: 0.25-4, the others 0-1
        settingsParam.floatMin = 0.25f;
        settingsParam.floatMax = 4.0f;
        settingsParam.logarithmic = true;
        propertyRow(RowPropertyType::FloatPositive, cpType, materialPrefix + "stochasticCellSize", "Cell Size", sceneProject, entities, settingsParam);
        settingsParam.floatMin = 0.0f;
        settingsParam.floatMax = 1.0f;
        settingsParam.logarithmic = false;
        settingsParam.help = "How narrow the blend between neighbouring cells is: low blends wide and soft, high keeps more of each cell whole.";
        propertyRow(RowPropertyType::Float_0_1, cpType, materialPrefix + "stochasticBlendSharpness", "Blend Sharpness", sceneProject, entities, settingsParam);
        settingsParam.help = "Keeps the texture's contrast where cells blend, which a plain blend washes out. Too high shows the cell borders. 0 blends linearly.";
        propertyRow(RowPropertyType::Float_0_1, cpType, materialPrefix + "stochasticContrast", "Contrast", sceneProject, entities, settingsParam);
        settingsParam.help = "Turns each cell by a random angle, up to +-180 degrees at 1. Leave at 0 for textures with a direction (planks, stripes, light baked in) "
                             "and for normal maps whose average normal leans.";
        propertyRow(RowPropertyType::Float_0_1, cpType, materialPrefix + "stochasticRotation", "Rotation", sceneProject, entities, settingsParam);
        drawStochasticRotationWarning(cpType, sceneProject, entities, materialPrefix + "stochasticRotation", firstMaterial.stochasticRotation,
                                      firstMaterial.normalTexture, settingsMaterial.onValueChanged);
    }
    endTable();
    drawMaterialVertexColorRows(cpType, sceneProject, entities, (unsigned int)s, settingsMaterial);
    drawMaterialAdvancedSurfaceRows(cpType, sceneProject, entities, (unsigned int)s, settingsMaterial);
    }else{
        // a library shader with @require normalmap reads the material's own Normal Texture
        // (the 2D lights' normal map): the one PBR row it keeps
        Scene* materialScene = sceneProject->scene;
        MeshComponent& firstMesh = materialScene->getComponent<MeshComponent>(entities[0]);
        const std::string drawnShader = RenderSystem::getSubmeshShader(firstMesh, firstMesh.submeshes[s],
                                                                       materialScene->getDefaultCustomShader(ShaderType::MESH));
        std::shared_ptr<const ShaderManifest> drawnManifest = drawnShader.empty() ? nullptr : ShaderManifests::get(drawnShader);
        const std::vector<std::string> features = ShaderReference::getEnabledFeatures(drawnShader, firstMesh.submeshes[s].material.shaderFeatures);
        if (Catalog::shaderReadsMaterialNormalMap(drawnManifest.get(), features)){
            beginTable(cpType, getLabelSize("Met. Roug. Texture"), "submeshes_material_normal_map");
            propertyRow(RowPropertyType::Texture, cpType, "submeshes["+std::to_string(s)+"].material.normalTexture", "Normal Texture", sceneProject, entities, settingsNormalTexture);
            endTable();
        }
    }

    separatorText("Surface");
    drawMaterialSurfaceRows(cpType, sceneProject, entities, (unsigned int)s, settingsMaterial, pbrRows);

    separatorText("Extra pass");
    drawMaterialExtraPassRows(cpType, sceneProject, entities, (unsigned int)s, settingsMaterial);
}

void editor::InspectorWindow::drawMeshComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    // a model made of parts draws its parts' meshes: its own (empty) one changes nothing
    std::vector<Entity> parts;
    if (entities.size() == 1) {
        const MeshComponent* mesh = sceneProject->scene->findComponent<MeshComponent>(entities[0]);
        if (mesh && mesh->numSubmeshes == 0) parts = sceneProject->scene->getSystem<MeshSystem>()->getModelParts(entities[0]);
    }
    if (parts.empty()) {
        // V1 R100: a primitive's vertex colors (a Model's GameObject has the entry on its Model)
        if (entities.size() == 1 && !sceneProject->scene->findComponent<ModelComponent>(entities[0])) drawPaintVertexColorsButton(sceneProject, entities);
        drawMeshComponentFields(cpType, sceneProject, entities);
        return;
    }

    beginTable(cpType, getLabelSize("Cull Below Screen Height"), "mesh_parts");
    propertyHeader("Geometry");
    ImGui::TextWrapped("Geometry is on %zu part%s", parts.size(), parts.size() == 1 ? "" : "s");
    if (ImGui::Button("Select Parts")) {
        project->replaceSelectedEntities(sceneProject->id, parts);
    }
    UIProbe::item("inspector.mesh.selectParts");
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Select the GameObjects holding this model's meshes, to edit them together");
    }
    endTable();

    const ImVec2 fieldsTop = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled();
    drawMeshComponentFields(cpType, sceneProject, entities);
    ImGui::EndDisabled();
    const ImVec2 fieldsBottom(ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), ImGui::GetCursorScreenPos().y);
    if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(fieldsTop, fieldsBottom)) {
        ImGui::SetTooltip("Edit the parts");
    }
}

bool editor::InspectorWindow::offersAddSubmesh(Scene* scene, const std::vector<Entity>& entities){
    for (Entity entity : entities) {
        if (Stream::generatorSetsSubmeshes(scene, scene->getSignature(entity)))
            return false;
        const MeshComponent& mesh = scene->getComponent<MeshComponent>(entity);
        for (unsigned int s = 0; s < mesh.numSubmeshes; s++) {
            if (mesh.submeshes[s].generated)
                return false;
        }
    }
    return true;
}

namespace {

    void inspectorSSAOStatus(const SSAOFrameStats& stats) {
        const std::string_view reason = stats.reason;
        std::string status;
        if (reason == "tier_disabled") {
            const auto tier = QualityResolver::getTier();
            status = "Off on ";
            status += tier ? DeviceNames::tierLabel(*tier) : "this device tier";
            status += ". Check Game > Device.";
        } else if (reason == "no_camera") {
            status = "No camera rendering this view.";
        } else if (reason == "pending") {
            status = "Waiting for a matching AO frame.";
        } else if (reason == "invalid_parameters") {
            status = "Set Radius and Intensity above zero to use CORTAO.";
        } else if (!stats.valid || reason == "unavailable") {
            status = "No AO frame available for this view.";
        } else if (stats.bypassed) {
            status = "Comparing with screen AO off. Release to restore.";
        } else if (reason == "disabled") {
            status = "Screen AO is off in this view.";
        } else if (stats.active || reason == "no_lit_receiver") {
            if (std::string_view(stats.effective) == "cortao") {
                const std::string_view quality = stats.quality;
                status = "CORTAO ";
                status += quality == "low" ? "Low" : quality == "high" ? "High" : "Medium";
            } else {
                status = reason == "fallback" ? "Classic fallback" : "Classic";
            }
            status += " · " + std::to_string(stats.samples) + " samples · "
                + std::to_string(stats.width) + " x " + std::to_string(stats.height)
                + " · " + std::to_string(stats.draws) + (stats.draws == 1 ? " draw" : " draws");
            if (reason == "no_lit_receiver") status += "\nNo Lit receiver in this frame.";
            if (std::string_view(stats.effective) == "cortao" && std::string_view(stats.quality) != stats.requestedQuality)
                status += "\nQuality capped by the device tier.";
        } else {
            status = "No AO output in this frame.";
        }
        if (reason == "tier_disabled" || reason == "fallback" || reason == "no_camera" || reason == "unavailable" || reason == "invalid_parameters")
            editor::textfit::wrappedColored(editor::Theme::Colors::WarningText, status.c_str());
        else
            editor::textfit::wrappedDisabled(status.c_str());
        if (stats.valid && ImGui::BeginItemTooltip()) {
            ImGui::Text("Frame %llu · Camera %u", (unsigned long long)stats.frame, (unsigned int)stats.camera);
            if (stats.draws > 0) {
                ImGui::Text("Requested %s · In use %s", stats.requested, stats.effective);
                const std::string_view normals = stats.normalSource;
                ImGui::TextUnformatted(normals == "gbuffer" ? "Normals from the G-buffer" :
                    normals == "prepass" ? "Normals from the depth prepass" : "Normals reconstructed from depth");
                ImGui::Text("Output %u x %u · %u Lit receivers", stats.outputWidth, stats.outputHeight, stats.receivers);
                ImGui::Text("%s > %s", stats.rawPass, stats.finalPass);
                if (stats.temporal) ImGui::TextUnformatted(stats.historyValid ? "History ready" : "Starting fresh history");
            }
            ImGui::EndTooltip();
        }
    }
}

void editor::InspectorWindow::stopSSAOCompare() {
    if (ssaoCompare.frame < 0) return;
    if (const auto renderer = ssaoCompare.renderer.lock()) {
        renderer->setViewSSAOBypass(ssaoCompare.tag, false);
        if (auto* host = project->getScene(ssaoCompare.sceneId)) host->needUpdateRender = true;
        Backend::getApp().requestContinuousFrames(0.1);
    }
    ssaoCompare = {};
}

void editor::InspectorWindow::drawSceneSSAOPreview(SceneProject& host, const SceneProject& rendered) {
    App& app = Backend::getApp();
    const SSAOViews views = SSAOViews::forScene(app, host);
    bool game = views.gameVisible && (!views.sceneVisible || views.primaryGame != ssaoSecondary);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("In Use");
    ImGui::SameLine();
    if (views.sceneVisible && views.gameVisible) {
        const char* names[] = {"Scene", "Game"};
        int index = game ? 1 : 0;
        ImGui::SetNextItemWidth(-1);
        if (textfit::combo("##ssao_view", &index, names, IM_ARRAYSIZE(names))) {
            game = index == 1;
            ssaoSecondary = game != views.primaryGame;
        }
    } else if (views.sceneVisible || views.gameVisible) {
        ImGui::TextUnformatted(game ? "Game" : "Scene");
    } else {
        textfit::wrappedDisabled("Show the Scene or Game view to compare AO.");
        return;
    }

    const uint32_t tag = views.tag(game);
    const SSAOFrameStats stats = views.snapshot(*project, rendered, game);
    const auto renderer = rendered.scene ? rendered.scene->findSystem<RenderSystem>() : nullptr;
    const char* actions[] = {"Hold to Compare", "Inspect AO"};
    const float width = textfit::equalButtonWidth(actions, IM_ARRAYSIZE(actions));
    const ImVec2 size(width > 0 ? width : -1.0f, 0);
    const bool canCompare = stats.valid && (stats.active || stats.bypassed);
    ImGui::BeginDisabled(!canCompare);
    textfit::button(actions[0], size);
    if (canCompare && windowOpen && ImGui::IsItemVisible() && ImGui::IsItemActive() && ImGui::IsItemHovered() &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().AppFocusLost) {
        if (ImGui::IsItemActivated() && renderer) {
            stopSSAOCompare();
            ssaoCompare = {renderer, host.id, tag, stats.camera, game, ImGui::GetFrameCount()};
            renderer->setViewSSAOBypass(tag, true);
        }
        if (ssaoCompare.frame >= 0 && ssaoCompare.sceneId == host.id && ssaoCompare.tag == tag &&
            ssaoCompare.game == game && ssaoCompare.camera == stats.camera && ssaoCompare.renderer.lock() == renderer) {
            ssaoCompare.frame = ImGui::GetFrameCount();
            host.needUpdateRender = true;
            app.requestContinuousFrames(0.1);
        }
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Hold for a visual comparison with screen AO off in this view. The GPU can still run the AO passes.");
    if (width > 0) ImGui::SameLine();
    ImGui::BeginDisabled(!stats.valid || !stats.draws || !stats.rawPass[0] || !stats.finalPass[0]);
    if (textfit::button(actions[1], size)) {
        app.getFrameDebuggerWindow()->inspectAO(host.id, game);
        host.needUpdateRender = true;
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Open the resolved screen AO in Frame Debugger. Compare it with the raw samples there.");
    inspectorSSAOStatus(stats);
    if (stats.cavityValleys)
        textfit::wrappedDisabled("Cavity also darkens creases. Try comparing with Cavity off.");
}

void editor::InspectorWindow::drawMeshComponentFields(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    beginTable(cpType, getLabelSize("Cull Below Screen Height"));

    // Static variables for shape parameters
    static PrimitiveParameters shapeParams;

    // S98 F1: the .mesh the geometry comes from (Unity's Mesh Filter's Mesh), for meshes whose
    // geometry is not a model's or a generator's
    bool meshAssetRow = !entities.empty();
    for (Entity entity : entities) meshAssetRow = meshAssetRow && MeshAssetFiles::canShowMeshAsset(sceneProject->scene, entity);
    if (meshAssetRow) {
        RowSettings settingsMeshAsset;
        settingsMeshAsset.help = "The .mesh asset the geometry comes from; none: the mesh's own (the component's menu > Save Mesh As Asset... makes one)";
        propertyRow(RowPropertyType::Asset, cpType, "meshAsset", "Mesh", sceneProject, entities, settingsMeshAsset);
    }

    // a Mesh whose geometry a component generates (Stream::isGeneratedMesh) gets it back from the
    // component at its next build: a primitive would be dropped, so it is not offered
    bool generatedGeometry = false;
    for (Entity entity : entities)
        generatedGeometry = generatedGeometry || Stream::isGeneratedMesh(sceneProject->scene, sceneProject->scene->getSignature(entity));

    // Add New Geometry property row
    propertyHeader("Geometry");
    if (generatedGeometry){
        ImGui::TextDisabled("Generated by its component");
        UIProbe::item("inspector.mesh.generatedGeometry");
    }else if (ImGui::Button("Create Primitive")){
        ImGui::OpenPopup("menusettings_shape_geometry");

        updateShapePreview(shapeParams);
    }
    if (!generatedGeometry) UIProbe::item("inspector.mesh.createPrimitive");

    // Geometry creation popup
    ImGui::SetNextWindowSizeConstraints(ImVec2(17 * ImGui::GetFontSize(), 0), ImVec2(FLT_MAX, FLT_MAX));
    if (ImGui::BeginPopup("menusettings_shape_geometry")){
        ImGui::Text("Create Primitive");
        ImGui::Separator();

        const char* geometryTypes[] = { "Plane", "Box", "Sphere", "Cylinder", "Capsule", "Torus", "Wall" };

        beginTable(cpType, getLabelSize("Geometry Type"), "geometry_popup");

        // Geometry type selection
        propertyHeader("Geometry Type");

        float secondColSize = 8 * ImGui::GetFontSize();
        bool updatedPreview = false;

        Texture texRender = shapePreviewRender.getTexture();
        Widgets::image(Backend::getImGuiTexture(texRender.getRender()), ImVec2(secondColSize, secondColSize));
        ImGui::SetNextItemWidth(-1);
        if (ImGui::Combo("##geometry_type", &shapeParams.geometryType, geometryTypes, IM_ARRAYSIZE(geometryTypes))) {
            updatedPreview = true;
        }

        // Show parameters based on selected geometry type
        switch (shapeParams.geometryType) {
            case 0: // Plane
                propertyHeader("Width", secondColSize);
                if (ImGui::DragFloat("##plane_width", &shapeParams.planeWidth, 0.1f, 0.1f, 100.0f, "%.2f")) {
                    updatedPreview = true;
                }

                propertyHeader("Depth", secondColSize);
                if (ImGui::DragFloat("##plane_depth", &shapeParams.planeDepth, 0.1f, 0.1f, 100.0f, "%.2f")) {
                    updatedPreview = true;
                }

                propertyHeader("Tiles", secondColSize);
                if (ImGui::DragInt("##plane_tiles", (int*)&shapeParams.planeTiles, 1, 1, 100)) {
                    updatedPreview = true;
                }
                break;

            case 1: // Box
                propertyHeader("Width", secondColSize);
                if (ImGui::DragFloat("##box_width", &shapeParams.boxWidth, 0.1f, 0.1f, 100.0f, "%.2f")) {
                    updatedPreview = true;
                }

                propertyHeader("Height", secondColSize);
                if (ImGui::DragFloat("##box_height", &shapeParams.boxHeight, 0.1f, 0.1f, 100.0f, "%.2f")) {
                    updatedPreview = true;
                }

                propertyHeader("Depth", secondColSize);
                if (ImGui::DragFloat("##box_depth", &shapeParams.boxDepth, 0.1f, 0.1f, 100.0f, "%.2f")) {
                    updatedPreview = true;
                }

                propertyHeader("Tiles", secondColSize);
                if (ImGui::DragInt("##box_tiles", (int*)&shapeParams.boxTiles, 1, 1, 100)) {
                    updatedPreview = true;
                }
                break;

            case 2: // Sphere
                propertyHeader("Radius", secondColSize);
                if (ImGui::DragFloat("##sphere_radius", &shapeParams.sphereRadius, 0.1f, 0.1f, 100.0f, "%.2f")) {
                    updatedPreview = true;
                }

                propertyHeader("Slices", secondColSize);
                if (ImGui::DragInt("##sphere_slices", (int*)&shapeParams.sphereSlices, 1, 3, 100)) {
                    updatedPreview = true;
                }

                propertyHeader("Stacks", secondColSize);
                if (ImGui::DragInt("##sphere_stacks", (int*)&shapeParams.sphereStacks, 1, 3, 100)) {
                    updatedPreview = true;
                }
                break;

            case 3: // Cylinder
                propertyHeader("Base Radius", secondColSize);
                if (ImGui::DragFloat("##cylinder_base_radius", &shapeParams.cylinderBaseRadius, 0.1f, 0.1f, 100.0f, "%.2f")) {
                    updatedPreview = true;
                }

                propertyHeader("Top Radius", secondColSize);
                if (ImGui::DragFloat("##cylinder_top_radius", &shapeParams.cylinderTopRadius, 0.1f, 0.1f, 100.0f, "%.2f")) {
                    updatedPreview = true;
                }

                propertyHeader("Height", secondColSize);
                if (ImGui::DragFloat("##cylinder_height", &shapeParams.cylinderHeight, 0.1f, 0.1f, 100.0f, "%.2f")) {
                    updatedPreview = true;
                }

                propertyHeader("Slices", secondColSize);
                if (ImGui::DragInt("##cylinder_slices", (int*)&shapeParams.cylinderSlices, 1, 3, 100)) {
                    updatedPreview = true;
                }

                propertyHeader("Stacks", secondColSize);
                if (ImGui::DragInt("##cylinder_stacks", (int*)&shapeParams.cylinderStacks, 1, 1, 100)) {
                    updatedPreview = true;
                }
                break;

            case 4: // Capsule
                propertyHeader("Base Radius", secondColSize);
                if (ImGui::DragFloat("##capsule_base_radius", &shapeParams.capsuleBaseRadius, 0.1f, 0.1f, 100.0f, "%.2f")) {
                    updatedPreview = true;
                }

                propertyHeader("Top Radius", secondColSize);
                if (ImGui::DragFloat("##capsule_top_radius", &shapeParams.capsuleTopRadius, 0.1f, 0.1f, 100.0f, "%.2f")) {
                    updatedPreview = true;
                }

                propertyHeader("Height", secondColSize);
                if (ImGui::DragFloat("##capsule_height", &shapeParams.capsuleHeight, 0.1f, 0.1f, 100.0f, "%.2f")) {
                    updatedPreview = true;
                }

                propertyHeader("Slices", secondColSize);
                if (ImGui::DragInt("##capsule_slices", (int*)&shapeParams.capsuleSlices, 1, 3, 100)) {
                    updatedPreview = true;
                }

                propertyHeader("Stacks", secondColSize);
                if (ImGui::DragInt("##capsule_stacks", (int*)&shapeParams.capsuleStacks, 1, 1, 100)) {
                    updatedPreview = true;
                }
                break;

            case 5: // Torus
                propertyHeader("Radius", secondColSize);
                if (ImGui::DragFloat("##torus_radius", &shapeParams.torusRadius, 0.1f, 0.1f, 100.0f, "%.2f")) {
                    updatedPreview = true;
                }

                propertyHeader("Ring Radius", secondColSize);
                if (ImGui::DragFloat("##torus_ring_radius", &shapeParams.torusRingRadius, 0.1f, 0.1f, 100.0f, "%.2f")) {
                    updatedPreview = true;
                }

                propertyHeader("Sides", secondColSize);
                if (ImGui::DragInt("##torus_sides", (int*)&shapeParams.torusSides, 1, 3, 100)) {
                    updatedPreview = true;
                }

                propertyHeader("Rings", secondColSize);
                if (ImGui::DragInt("##torus_rings", (int*)&shapeParams.torusRings, 1, 3, 100)) {
                    updatedPreview = true;
                }
                break;

            case 6: // Wall
                propertyHeader("Width", secondColSize);
                if (ImGui::DragFloat("##wall_width", &shapeParams.wallWidth, 0.1f, 0.1f, 100.0f, "%.2f")) {
                    updatedPreview = true;
                }

                propertyHeader("Height", secondColSize);
                if (ImGui::DragFloat("##wall_height", &shapeParams.wallHeight, 0.1f, 0.1f, 100.0f, "%.2f")) {
                    updatedPreview = true;
                }

                propertyHeader("Tiles", secondColSize);
                if (ImGui::DragInt("##wall_tiles", (int*)&shapeParams.wallTiles, 1, 1, 100)) {
                    updatedPreview = true;
                }
                break;
        }

        if (updatedPreview){
            updateShapePreview(shapeParams);
        }

        endTable();

        ImGui::Separator();

        // Create geometry button
        if (ImGui::Button("Apply", ImVec2(ImGui::GetContentRegionAvail().x, 0))) {
            applyPrimitive(sceneProject, entities, shapeParams);

            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }

    RowSettings lightsSettings;
    lightsSettings.help = "Light this mesh with the scene's lights, 2D lights and image-based lighting. Turn off to draw it unlit, in its base and emissive colors only. New sprites and tilemaps start with it off.";
    propertyRow(RowPropertyType::Bool, cpType, "receiveLights", "Receive Lights", sceneProject, entities, lightsSettings);

    RowSettings iblSettings;
    iblSettings.help = "Light this mesh with image-based lighting, from the scene's Skybox environment and from Reflection Probes. Skybox lighting requires a Skybox with a texture.";
    propertyRow(RowPropertyType::Bool, cpType, "receiveIBL", "Receive IBL", sceneProject, entities, iblSettings);

    propertyRow(RowPropertyType::Bool, cpType, "castShadows", "Cast Shadows", sceneProject, entities);
    propertyRow(RowPropertyType::Bool, cpType, "receiveShadows", "Receive Shadows", sceneProject, entities);
    RowSettings staticCasterSettings;
    staticCasterSettings.help = "Cache this mesh's shadows with the other static casters: they are redrawn only when one of them changes, "
                                "while dynamic casters move over them. Mark what does not move (level geometry). A static caster that "
                                "does change still shadows correctly, it only costs a redraw of the static layer.";
    propertyRow(RowPropertyType::Bool, cpType, "staticShadowCaster", "Static Shadow Caster", sceneProject, entities, staticCasterSettings);

    RowSettings cullingSettings;
    cullingSettings.enumEntries = &entriesCullingMode;
    cullingSettings.help = "Which faces the submeshes with Face Culling on leave out: the back faces (the default) or the front ones (inverted-hull outlines, insides). A material's cull mode overrides it.";
    propertyRow(RowPropertyType::Enum, cpType, "cullingMode", "Culling Mode", sceneProject, entities, cullingSettings);

    RowSettings lodSettings;
    lodSettings.help = "Let this mesh use simplified detail levels while the scene's Mesh Detail (LOD) is on. Turn off to always keep it at full detail.";
    propertyRow(RowPropertyType::Bool, cpType, "lodEnabled", "Detail Levels", sceneProject, entities, lodSettings);
    if (sceneProject->scene->isMeshLodEnabled() && sceneProject->scene->getComponent<MeshComponent>(entities[0]).lodEnabled) {
        RowSettings lodBiasSettings;
        lodBiasSettings.help = "Scales how far detail is kept: above 1 keeps it longer, below 1 drops it sooner.";
        lodBiasSettings.secondColSize = 6 * ImGui::GetFontSize();
        propertyRow(RowPropertyType::FloatPositive, cpType, "lodBias", "Detail Bias", sceneProject, entities, lodBiasSettings);

        // how a level change shows (spec S54 R9, Unity's LOD Group)
        const MeshComponent& lodMesh = sceneProject->scene->getComponent<MeshComponent>(entities[0]);
        const bool instanced = sceneProject->scene->findComponent<InstancedMeshComponent>(entities[0]) != nullptr;
        RowSettings fadeModeSettings;
        fadeModeSettings.enumEntries = &entriesLodFadeMode;
        fadeModeSettings.help = "Cross Fade blends between detail levels with a short dithered fade instead of switching at once "
                                "(fading objects draw twice for the duration). None switches at once.";
        propertyRow(RowPropertyType::Enum, cpType, "lodFadeMode", "Fade Mode", sceneProject, entities, fadeModeSettings);
        if (lodMesh.lodFadeMode == LodFadeMode::CROSS_FADE){
            if (!instanced){
                RowSettings animateSettings;
                animateSettings.indent = true;
                animateSettings.help = "Fade over the scene's Cross-fade Duration when the level changes (fading objects draw twice for the "
                                       "duration). Off: fade over a band of distance (Fade Transition Width).";
                propertyRow(RowPropertyType::Bool, cpType, "lodAnimateCrossFading", "Animate Cross-fading", sceneProject, entities, animateSettings);
            }
            if (instanced || !lodMesh.lodAnimateCrossFading){
                RowSettings widthSettings;
                widthSettings.indent = true;
                widthSettings.floatMin = 0.0f;
                widthSettings.floatMax = 1.0f;
                widthSettings.help = std::string(instanced ? "Instanced meshes always fade by distance. " : "") +
                                     "The share of each level's distance band over which it fades into the next one: objects in "
                                     "the band draw twice (both levels) while they stay there.";
                propertyRow(RowPropertyType::Float_0_1, cpType, "lodFadeTransitionWidth", "Fade Transition Width", sceneProject, entities, widthSettings);
            }
        }
        RowSettings cullBelowSettings;
        cullBelowSettings.floatMin = 0.0f;
        cullBelowSettings.floatMax = 1.0f;
        cullBelowSettings.format = "%.3f";
        cullBelowSettings.help = "Stop drawing this mesh when it covers less than this share of the view's height (0.02: 2 %). "
                                 "0 never culls it. With Cross Fade it fades out (fading objects draw twice for the duration).";
        propertyRow(RowPropertyType::Float_0_1, cpType, "lodCullBelow", "Cull Below Screen Height", sceneProject, entities, cullBelowSettings);
    }

    RowSettings instancingSettings;
    instancingSettings.help = "Let this mesh draw in one instanced draw with the opaque meshes of the same mesh, material and shader "
                              "while Project Settings > Graphics > GPU Instancing is on (the image stays the same). Turn off to draw it alone.";
    propertyRow(RowPropertyType::Bool, cpType, "allowGpuInstancing", "Allow GPU Instancing", sceneProject, entities, instancingSettings);
    RowSettings onTopSettings;
    onTopSettings.help = "Draw this mesh over the world (a held item, a jump scare close to the lens) while its own faces still hide "
                         "each other. Its shadows and the depth effects see it where it is. For opaque meshes.";
    propertyRow(RowPropertyType::Bool, cpType, "renderOnTop", "Render On Top", sceneProject, entities, onTopSettings);
    drawSortingRows(cpType, sceneProject, entities);

    RowSettings reflectionProbeSettings;
    reflectionProbeSettings.help = "Draw this mesh into Reflection Probe captures. Turn off to keep a GameObject out of its own reflection.";
    propertyRow(RowPropertyType::Bool, cpType, "renderInReflectionProbes", "Render in Probes", sceneProject, entities, reflectionProbeSettings);

    RowSettings transparencySettings;
    transparencySettings.help = "Just for render ordering";
    propertyRowWithAutoButton(RowPropertyType::Bool, cpType, "transparent", "Transparent", "autoTransparency", "Auto Transparency", sceneProject, entities, transparencySettings);

    endTable();

    // S105 R14, R67: the mesh's part in the scene's baked lighting
    separatorText("Lighting");
    beginTable(cpType, getLabelSize("Contribute Baked Lighting"), "mesh_lighting");
    RowSettings contributeSettings;
    contributeSettings.help = "With Cast Shadows on, this mesh occludes Mixed lights and nearby meshes in a scene AO bake. "
                              "With Receive Shadows on and a lightmap UV set it receives baked shadows from Mixed lights.";
    propertyRow(RowPropertyType::Bool, cpType, "contributeBakedLighting", "Contribute Baked Lighting", sceneProject, entities, contributeSettings);
    // docs/specs/baked-probes-and-indirect.md R48
    RowSettings probeUsageSettings;
    probeUsageSettings.enumEntries = &entriesLightProbeUsage;
    probeUsageSettings.help = "Blend Probes: while it is not lit by the bake's Baked Indirect, this mesh takes its ambient from the scene's "
                              "baked light probes near it. Off: it keeps the scene ambient.";
    propertyRow(RowPropertyType::Enum, cpType, "lightProbeUsage", "Light Probes", sceneProject, entities, probeUsageSettings);
    if (sceneProject->scene->getComponent<MeshComponent>(entities[0]).contributeBakedLighting){
        RowSettings scaleSettings;
        scaleSettings.floatMin = 0.01f;
        scaleSettings.floatMax = 16.0f;
        scaleSettings.logarithmic = true;
        scaleSettings.help = "A multiplier on the texels the bake gives this mesh, over the scene's Texels Per Meter (needs a bake).";
        propertyRow(RowPropertyType::Float, cpType, "lightmapScale", "Scale In Lightmap", sceneProject, entities, scaleSettings);
        // R67: a lightmap UV set the bake cannot use, and its fix
        if (entities.size() == 1)
            drawMeshLightmapHelp(sceneProject, entities[0]);
    }
    endTable();
    // A Model's mesh fields can be read-only when its geometry is on child objects.
    if (sceneProject->sceneType == SceneType::SCENE_3D &&
            (entities.size() > 1 || !sceneProject->scene->findComponent<ModelComponent>(entities[0]))) editor::inspectorwindow::inspectorBakedAOButton();

    // the morph target weights (Record keys them, animation clips 9.R5)
    drawBlendShapes(sceneProject, entities);

    drawCustomShaderRow(cpType, ShaderType::MESH, sceneProject, entities);
    // over every submesh's material (S94 F7)
    drawPropertyOverridesRows(cpType, sceneProject, entities, -1);

    unsigned int numSubmeshes = sceneProject->scene->getComponent<MeshComponent>(entities[0]).numSubmeshes;
    for (Entity& entity : entities){
        numSubmeshes = std::min(numSubmeshes, sceneProject->scene->getComponent<MeshComponent>(entity).numSubmeshes);
    }
    const bool offersAdd = offersAddSubmesh(sceneProject->scene, entities);
    const bool addSubmesh = offersAdd && ImGui::Button(ICON_FA_PLUS " Add Submesh", ImVec2(ImGui::GetContentRegionAvail().x, 0));
    if (offersAdd) UIProbe::item("inspector.mesh.addSubmesh");
    if (addSubmesh) {
        for (Entity& entity : entities) {
            MeshComponent meshComp = sceneProject->scene->getComponent<MeshComponent>(entity);
            const unsigned int newSubmeshIndex = meshComp.numSubmeshes;
            meshComp.numSubmeshes++;
            meshComp.submeshes[newSubmeshIndex] = Submesh();
            meshComp.submeshes[newSubmeshIndex].needUpdateTexture = true;

            CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(
                new MeshChangeCmd(project, sceneProject->id, entity, meshComp));
        }
    }


    for (int s = 0; s < numSubmeshes; s++){
        ImGui::PushID(s);
        bool submeshGenerated = false;
        for (const Entity& entity : entities) {
            const MeshComponent& checkMesh = sceneProject->scene->getComponent<MeshComponent>(entity);
            if ((unsigned int)s < checkMesh.numSubmeshes && checkMesh.submeshes[s].generated) {
                submeshGenerated = true;
                break;
            }
        }
        std::string submeshLabel = submeshGenerated ? ("Submesh " + std::to_string(s) + " (Internal)") : ("Submesh " + std::to_string(s));
        // a model's submesh names the material and slot it was built from: the order is not the file's
        // (an OBJ's usemtl order #569, a glTF's or FBX's primitives #290)
        MeshSystem::SubmeshSource source;
        if (!submeshGenerated && entities.size() == 1 &&
                sceneProject->scene->getSystem<MeshSystem>()->getSubmeshSource(entities[0], (unsigned int)s, source)) {
            std::string detail = source.material;
            const bool obj = sceneProject->scene->findComponent<ModelComponent>(entities[0]) &&
                             sceneProject->scene->findComponent<ModelComponent>(entities[0])->objModel;
            if (!obj)
                detail += (detail.empty() ? "" : ", ") + (source.fbxSlot >= 0 ? "FBX slot " + std::to_string(source.fbxSlot)
                                                                                 : "primitive " + std::to_string(source.primitive));
            if (!detail.empty()) submeshLabel += " (" + detail + ")";
        }
        separatorText(submeshLabel.c_str());

        ImVec2 separatorMin = ImGui::GetItemRectMin();
        ImVec2 separatorMax = ImGui::GetItemRectMax();
        ImVec2 cursorAfterSeparator = ImGui::GetCursorPos();

        {
            float clearButtonFramePadding = ImGui::GetStyle().FramePadding.x / 4.0f;
            float clearButtonWidth = ImGui::CalcTextSize(ICON_FA_TRASH_CAN).x;
            ImVec2 deleteButtonSize = ImVec2(clearButtonWidth + clearButtonFramePadding * 2, 0);

            float buttonX = separatorMax.x - deleteButtonSize.x;
            float buttonY = separatorMin.y + (separatorMax.y - separatorMin.y - ImGui::GetFrameHeight()) * 0.5f;

            ImDrawList* separatorDrawList = ImGui::GetWindowDrawList();
            float separatorGap = ImGui::GetStyle().ItemSpacing.x;
            separatorDrawList->AddRectFilled(
                ImVec2(buttonX - separatorGap, separatorMin.y),
                separatorMax,
                ImGui::GetColorU32(ImGuiCol_WindowBg));

            ImGui::SetCursorScreenPos(ImVec2(buttonX, buttonY));
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(clearButtonFramePadding, ImGui::GetStyle().FramePadding.y));
            if (ImGui::Button((std::string(ICON_FA_TRASH_CAN) + "##delete_submesh_" + std::to_string(s)).c_str(), deleteButtonSize)) {
                ImGui::PopStyleVar();
                ImGui::PopStyleColor(2);
                ImGui::SetCursorPos(cursorAfterSeparator);

                for (Entity& entity : entities) {
                    MeshComponent meshComp = sceneProject->scene->getComponent<MeshComponent>(entity);
                    if ((unsigned int)s >= meshComp.numSubmeshes) {
                        continue;
                    }

                    for (unsigned int j = (unsigned int)s; j + 1 < meshComp.numSubmeshes; j++) {
                        meshComp.submeshes[j] = meshComp.submeshes[j + 1];
                    }

                    if (meshComp.numSubmeshes > 0) {
                        meshComp.numSubmeshes--;
                        meshComp.submeshes[meshComp.numSubmeshes] = Submesh();
                    }

                    CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(
                        new MeshChangeCmd(project, sceneProject->id, entity, meshComp));
                }

                ImGui::PopID();
                return;
            }
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Remove submesh");
            }
        }
        ImGui::SetCursorPos(cursorAfterSeparator);
        if (submeshGenerated) ImGui::BeginDisabled(true);

        beginTable(cpType, getLabelSize("Material"), "submeshes_material");

        bool materialOpened = false;
        if (propertyRow(RowPropertyType::Material, cpType, "submeshes["+std::to_string(s)+"].material", "Material", sceneProject, entities)){
            materialOpened = true;
        }
        endTable();

        if (materialOpened){
            drawSubmeshMaterialRows(cpType, sceneProject, entities, s, [this, sceneProject, entities, s]() {
                for (const Entity& entity : entities) {
                    MeshComponent* mesh = sceneProject->scene->findComponent<MeshComponent>(entity);
                    if (!mesh || s >= (int)mesh->numSubmeshes) {
                        continue;
                    }

                    Material& material = mesh->submeshes[s].material;
                    if (material.name.empty()) {
                        continue;
                    }

                    std::string relativePath = std::filesystem::path(material.name).lexically_normal().generic_string();
                    markMaterialDirty(sceneProject->id, entity, s, relativePath);
                }
            });
        }

        beginTable(cpType, getLabelSize("Texture Shadow"), "submeshes_settings");
        RowSettings settingsPrimitive;
        settingsPrimitive.enumEntries = &entriesPrimitiveType;

        propertyRow(RowPropertyType::Bool, cpType, "submeshes["+std::to_string(s)+"].faceCulling", "Face Culling", sceneProject, entities);
        propertyRow(RowPropertyType::Bool, cpType, "submeshes["+std::to_string(s)+"].textureShadow", "Texture Shadow", sceneProject, entities);
        propertyRow(RowPropertyType::Enum, cpType, "submeshes["+std::to_string(s)+"].primitiveType", "Primitive", sceneProject, entities, settingsPrimitive);
        RowSettings settingsTextureRect;
        settingsTextureRect.showColors = false;
        propertyRow(RowPropertyType::Vector4, cpType, "submeshes["+std::to_string(s)+"].textureRect", "Texture Rect", sceneProject, entities, settingsTextureRect);

        endTable();
        // a mesh of several submeshes: each one's over the Mesh's
        if (numSubmeshes > 1)
            drawPropertyOverridesRows(cpType, sceneProject, entities, s);

        if (submeshGenerated) ImGui::EndDisabled();
        ImGui::PopID();
    }
}

void editor::InspectorWindow::drawCanvasGroupComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    static std::vector<editor::EnumEntry> entriesRenderMode = {
        { (int)CanvasGroupRenderMode::PER_ELEMENT, "Per Element" },
        { (int)CanvasGroupRenderMode::FLATTEN, "Flatten" }
    };

    RowSettings settingsAlpha;
    settingsAlpha.floatMin = 0.0f;
    settingsAlpha.floatMax = 1.0f;
    settingsAlpha.help = "Multiplied into the alpha of every UI element of this GameObject and its children (nested groups multiply). "
                         "To hide a panel like Unity: alpha 0, Interactable and Blocks Raycasts off (alpha 0 alone still blocks clicks)";

    RowSettings settingsInteractable;
    settingsInteractable.help = "Off: Buttons, Input Fields, Scrollbars and Panels below stop reacting and show their disabled look. "
                                "Pointer callbacks of plain images still fire";

    RowSettings settingsBlocks;
    settingsBlocks.help = "Off: clicks and touches go through the elements below to what is behind them "
                          "(a dragged item keeps its drag; the drop finds the slot behind it)";

    RowSettings settingsIgnore;
    settingsIgnore.help = "The Canvas Groups above this one stop counting for this subtree (unlike Unity, it shows even under a parent at alpha 0)";

    RowSettings settingsRenderMode;
    settingsRenderMode.enumEntries = &entriesRenderMode;
    settingsRenderMode.help = "How overlapping children fade.\n"
                              "Per Element (Unity, no cost): each element is faded, overlaps show through:\n"
                              "   [A][AB][B]   the overlap AB is darker than A and B\n"
                              "Flatten (CSS opacity): the subtree is drawn as one layer, then faded:\n"
                              "   [A][A ][B]   the overlap looks like the front element\n"
                              "Flatten costs, while alpha is between 0 and 1, one offscreen pass per camera (a cleared screen-size\n"
                              "target; flattened siblings share one) and a quad over the group's bounds";

    beginTable(cpType, getLabelSize("Ignore Parent Groups"));
    propertyRow(RowPropertyType::Float_0_1, cpType, "alpha", "Alpha", sceneProject, entities, settingsAlpha);
    propertyRow(RowPropertyType::Bool, cpType, "interactable", "Interactable", sceneProject, entities, settingsInteractable);
    propertyRow(RowPropertyType::Bool, cpType, "blocksRaycasts", "Blocks Raycasts", sceneProject, entities, settingsBlocks);
    propertyRow(RowPropertyType::Bool, cpType, "ignoreParentGroups", "Ignore Parent Groups", sceneProject, entities, settingsIgnore);
    propertyRow(RowPropertyType::Enum, cpType, "renderMode", "Render Mode", sceneProject, entities, settingsRenderMode);
    endTable();

    // HTML UI documents have their own opacity and pointer-events (CSS)
    Scene* scene = sceneProject->scene;
    bool holdsDocument = false;
    auto transforms = scene->getComponentArray<Transform>();
    for (Entity entity : entities){
        if (!transforms->hasEntity(entity)){
            continue;
        }
        const size_t first = transforms->getIndex(entity);
        const size_t last = scene->findBranchLastIndex(entity);
        for (size_t i = first; i <= last && !holdsDocument; i++){
            holdsDocument = scene->findComponent<UIDocumentComponent>(transforms->getEntity(i)) != nullptr;
        }
    }
    if (holdsDocument){
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        ImGui::TextWrapped(ICON_FA_CIRCLE_INFO " HTML documents ignore Canvas Groups: use CSS opacity / pointer-events");
        ImGui::PopStyleColor();
    }

    // the groups above this one
    if (entities.size() == 1){
        Entity parent = NULL_ENTITY;
        if (Transform* transform = scene->findComponent<Transform>(entities[0])){
            parent = transform->parent;
        }
        const CanvasGroupComponent& own = scene->getComponent<CanvasGroupComponent>(entities[0]);
        if (parent != NULL_ENTITY && !own.ignoreParentGroups){
            drawCanvasGroupInheritedLine(sceneProject, parent);
        }
    }
}

void editor::InspectorWindow::drawSheetSpriteSection(ComponentType cpType, SceneProject* sceneProject, Entity entity){
    namespace ase = pixelart::aseprite;
    const SpriteComponent& sprite = sceneProject->scene->getComponent<SpriteComponent>(entity);
    std::shared_ptr<const SpriteSheetData> sheet = SpriteSheetPool::get(sprite.sheet.path);
    const bool isAseprite = SpriteSheetPool::isAsepritePath(sprite.sheet.path);
    separatorText("Sprite Sheet");
    if (!sheet || sheet->frames.empty()) {
        const bool importing = isAseprite && ase::AsepriteImporter::get().isPending(sprite.sheet.path);
        ImGui::TextColored(Theme::Colors::WarningText, "%s", importing ? "Importing..." : "The sheet has no frames (see the Console).");
        return;
    }
    const int count = sheet->frameCount();
    drawSheetFramePicker(cpType, sceneProject, entity, *sheet);
    ImGui::TextDisabled("%d frames, %d tags, %d slices", count, (int)sheet->tags.size(), (int)sheet->slices.size());

    // a texture sheet: its Slicer (S45 R12); an atlas or a packed source: where it is drawn from
    if (SpriteSheetSources::isTexturePath(sprite.sheet.path)) {
        // and the Sprite Normal Map of its frames, side by side
        const float sheetHalf = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        if (ImGui::Button(ICON_FA_GRIP " Slicer Tool", ImVec2(sheetHalf, 0))) openSpriteSlicer(cpType, sceneProject, entity, sprite.sheet.path);
        UIProbe::item("inspector.sprite.slicerTool");
        ImGui::SameLine();
        spritenormalsentry::normalMapButton(sceneProject, entity, ImGui::GetContentRegionAvail().x);
        spritenormalsentry::normalMapHint(sceneProject, entity);
    }
    if (SpriteSheetSources::isPacked(sprite.sheet.path)) {
        ImGui::TextDisabled(ICON_FA_TABLE_CELLS " Drawn from a Sprite Atlas page");
    }
    const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    if (isAseprite) {
        if (ImGui::Button(ICON_FA_PEN_TO_SQUARE " Open in Aseprite", ImVec2(half, 0))) {
            ase::openInAsepriteOrFallback(project, {sprite.sheet.path}, true);
        }
        ImGui::SameLine();
    }
    ImGui::BeginDisabled(sheet->slices.empty());
    if (ImGui::Button(ICON_FA_VECTOR_SQUARE " Create Colliders from Slices", ImVec2(isAseprite ? -FLT_MIN : half, 0))) {
        std::vector<Command*> commands;
        std::vector<std::string> names;
        pixelart::PixelProblem problem;
        if (!ase::sliceColliderCommands(project, sceneProject->id, entity, commands, names, problem)) {
            Out::warning("Create Colliders from Slices: %s", problem.message.c_str());
        } else if (ase::runAsOneStep(sceneProject->id, std::move(commands))) {
            Out::info("Created %d slice collider(s) on \"%s\"", (int)names.size(), sceneProject->scene->getEntityName(entity).c_str());
        }
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("A Rigidbody 2D collider per slice, following the slice's box on every frame (Is Trigger when its user data says sensor: true)");
    }
    const nlohmann::json& ud = sheet->userData;
    const bool hasProperties = ud.is_object() && ud.contains("properties") && ud["properties"].is_object() && !ud["properties"].empty();
    if (hasProperties) {
        if (ImGui::Button(ICON_FA_LIST_CHECK " Apply Sprite Properties", ImVec2(-FLT_MIN, 0))) {
            CommandHistory* history = CommandHandle::get(sceneProject->id);
            const size_t mark = history->mark();
            std::vector<std::string> applied;
            std::vector<pixelart::PixelProblem> problems;
            const bool ok = ase::applySpriteProperties(project, sceneProject->id, entity, *sheet, [history](Command* command) {
                command->setNoMerge();
                return history->addCommand(command);
            }, applied, problems);
            if (ok) {
                history->groupSince(mark);
            } else {
                while (history->position() > mark && history->canUndo() && history->undo()) {}
            }
            for (const pixelart::PixelProblem& p : problems) Out::warning("Apply Sprite Properties: %s: %s", p.field.c_str(), p.message.c_str());
            if (ok) Out::info("Applied %d sprite propert%s", (int)applied.size(), applied.size() == 1 ? "y" : "ies");
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Sets the Aseprite file's user properties named <component>.<property> (light2d.intensity...) on this GameObject");
        }
    }
}

void editor::InspectorWindow::drawSpriteComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    // S81 R2: a Title Art Renderer lends the Sprite its picture and, with a Live Effect, its shader
    if (sceneProject->scene->isComponentRegistered<TitleArtRendererComponent>() &&
        std::any_of(entities.begin(), entities.end(), [&](Entity e) { return sceneProject->scene->findComponent<TitleArtRendererComponent>(e) != nullptr; })){
        ImGui::TextColored(Theme::Colors::SubtleText, ICON_FA_WAND_MAGIC_SPARKLES " Texture and shader driven by Title Art Renderer");
    }
    RowSettings settingsInt;
    settingsInt.stepSize = 1.0f;
    settingsInt.secondColSize = 6 * ImGui::GetFontSize();

    RowSettings settingsTexScale;
    settingsTexScale.secondColSize = 6 * ImGui::GetFontSize();
    settingsTexScale.help = "Increase or decrease texture area by a factor";

    RowSettings settingsPivot;
    settingsPivot.enumEntries = &entriesPivotPreset;

    RowSettings settingsSheet;
    settingsSheet.help = "A texture, an .aseprite file or a .spriteatlas: the Sprite shows one of its frames (an atlas packing it draws it from its page)";
    RowSettings settingsDrawMode;
    settingsDrawMode.enumEntries = &entriesSpriteDrawMode;
    settingsDrawMode.help = "Sliced: a frame with a border as 9 quads at Width x Height, corners unscaled";
    // S41: texels per world unit (0: the project's) and the rotation policy under a Pixel Perfect Camera
    RowSettings settingsPpu;
    settingsPpu.secondColSize = 6 * ImGui::GetFontSize();
    settingsPpu.help = "Texels per world unit. 0 = the Sprite Sheet's, else Project (" + std::to_string(project->getPixelsPerUnit()) + ").";
    RowSettings settingsPixelRotation;
    settingsPixelRotation.enumEntries = enumEntries(reflect::enums::kPixelRotation);
    settingsPixelRotation.help = "Under a Pixel Perfect Camera: the camera's rotation policy, 90 Degree Steps or Rotate On Grid.";

    beginTable(cpType, getLabelSize("Pixels Per Unit"));
    propertyRow(RowPropertyType::Asset, cpType, "sheet", "Sprite", sceneProject, entities, settingsSheet);
    propertyRow(RowPropertyType::Enum, cpType, "drawMode", "Draw Mode", sceneProject, entities, settingsDrawMode);
    endTable();
    drawSpriteNativeSize(cpType, sceneProject, entities);
    beginTable(cpType, getLabelSize("Pixels Per Unit"), "sprite_size");
    propertyRow(RowPropertyType::UInt, cpType, "width", "Width", sceneProject, entities, settingsInt);
    propertyRow(RowPropertyType::UInt, cpType, "height", "Height", sceneProject, entities, settingsInt);
    // S94 F30: Unity's Size, in world units (0 on an axis: Width / Height over Pixels Per Unit)
    RowSettings settingsSize;
    settingsSize.help = "The quad's size in world units, in every Draw Mode (Sliced corners keep theirs). 0 on an axis: Width / Height over Pixels Per Unit.";
    propertyRow(RowPropertyType::Vector2, cpType, "size", "Size", sceneProject, entities, settingsSize);
    propertyRow(RowPropertyType::Enum, cpType, "pivotPreset", "Pivot", sceneProject, entities, settingsPivot);
    propertyRow(RowPropertyType::Float, cpType, "textureScaleFactor", "Texture Scale", sceneProject, entities, settingsTexScale);
    // S94 F29: mirrored about the pivot
    propertyRow(RowPropertyType::Bool, cpType, "flipX", "Flip X", sceneProject, entities, RowSettings());
    // #371: Unity's Flip Y, against the camera's orientation (the row below, set from the camera)
    RowSettings settingsFlipY;
    settingsFlipY.help = "Draws the image upside down. Follows Texture Flip Y's camera orientation while it is Automatic.";
    propertyRow(RowPropertyType::Bool, cpType, "mirrorY", "Flip Y", sceneProject, entities, settingsFlipY);
    propertyRowWithAutoButton(RowPropertyType::Bool, cpType, "flipY", "Texture Flip Y", "automaticFlipY", "Automatic Flip Y", sceneProject, entities);
    propertyRow(RowPropertyType::FloatPositive, cpType, "pixelsPerUnit", "Pixels Per Unit", sceneProject, entities, settingsPpu);
    propertyRow(RowPropertyType::Enum, cpType, "pixelRotation", "Pixel Rotation", sceneProject, entities, settingsPixelRotation);
    // S52: the point Custom Axis sorting measures (Sorting Layer and Order in Layer are the Mesh
    // Renderer's rows, drawn with it)
    RowSettings settingsSortPoint;
    settingsSortPoint.enumEntries = enumEntries(reflect::enums::kSpriteSortPoint);
    settingsSortPoint.help = "What Transparency Sort Mode Custom Axis measures: the sprite's bounds' centre or its pivot.";
    propertyRow(RowPropertyType::Enum, cpType, "spriteSortPoint", "Sprite Sort Point", sceneProject, entities, settingsSortPoint);

    endTable();

    // a sheet sprite (S44): its frame by name, and what its .aseprite file brings
    if (entities.size() == 1 && !sceneProject->scene->getComponent<SpriteComponent>(entities[0]).sheet.empty()) {
        drawSheetSpriteSection(cpType, sceneProject, entities[0]);
        return;
    }

    // --- Frames Rect Section ---
    if (entities.size() == 1) {
        SpriteComponent& sprite = sceneProject->scene->getComponent<SpriteComponent>(entities[0]);
        MeshComponent* meshComp = sceneProject->scene->findComponent<MeshComponent>(entities[0]);
        Texture previewTexture;
        if (meshComp) {
            if (meshComp->numSubmeshes > 0) {
                previewTexture = meshComp->submeshes[0].material.baseColorTexture;
            }
        }

        // a legacy sprite drawn from an atlas page shows its source texture's frames (S45 R8)
        if (meshComp && meshComp->numSubmeshes > 0) previewTexture.setPath(MeshSystem::spriteSourceTexture(sprite, *meshComp));
        drawLegacyFramesHeader(cpType, sceneProject, entities[0]);

        // Frame count from numFramesRect
        int activeFrameCount = (int)sprite.numFramesRect;

        // the Slicer Tool (S45 R12: it writes the texture's Sprite Mode and makes this a sheet
        // sprite) and the Sprite Normal Map (this texture with these frames), side by side
        const float spriteFramesHalf = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        const std::string slicedTexture = previewTexture.getPath();
        if (ImGui::Button(ICON_FA_GRIP " Slicer Tool", ImVec2(spriteFramesHalf, 0))) {
            openSpriteSlicer(cpType, sceneProject, entities[0], slicedTexture);
        }
        ImGui::SameLine();
        spritenormalsentry::normalMapButton(sceneProject, entities[0], ImGui::GetContentRegionAvail().x);
        spritenormalsentry::normalMapHint(sceneProject, entities[0]);

        beginTable(cpType, getLabelSize("Frames"), "sprite_frames_header");
        propertyHeader("Frames", -1, false, false);
        ImGui::Text("%d", activeFrameCount);
        float spriteFramesArrowWidth = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
        if (drawSummaryAddButton(ICON_FA_PLUS " Add Frame##sprite_frames_add", spriteFramesArrowWidth,
                sprite.framesRect.validIndex((int)sprite.numFramesRect), "A Sprite holds at most 65,536 frames")) {
            int freeSlot = (int)sprite.numFramesRect;
            if (sprite.framesRect.validIndex(freeSlot)) {
                editor::MultiPropertyCmd* multiCmd = new editor::MultiPropertyCmd();
                std::string prefix = "framesRect[" + std::to_string(freeSlot) + "]";
                multiCmd->addPropertyCmd<std::string>(project, sceneProject->id, entities[0], cpType,
                    prefix + ".name", "frame_" + std::to_string(freeSlot));
                multiCmd->addPropertyCmd<unsigned int>(project, sceneProject->id, entities[0], cpType,
                    "numFramesRect", (unsigned int)(freeSlot + 1));
                multiCmd->setNoMerge();
                CommandHandle::get(project->getSelectedSceneId())->addCommand(multiCmd);
            }
        }
        ImGui::SameLine();
        if (ImGui::ArrowButton("##toggle_all_frames", spriteFramesExpanded ? ImGuiDir_Up : ImGuiDir_Down)) {
            spriteFramesExpanded = !spriteFramesExpanded;
        }
        endTable();

        if (spriteFramesExpanded) {
            // Draw each frame
            RowSettings settingsFrameRect;
            settingsFrameRect.stepSize = 1.0f;
            settingsFrameRect.format = "%.0f";
            settingsFrameRect.showColors = false;

            for (unsigned int i = 0; i < sprite.numFramesRect; i++) {

                ImGui::PushID(i);

                std::string frameLabel = "[" + std::to_string(i) + "] " + sprite.framesRect[i].name;
                std::string frameGroupStr = "frame_" + std::to_string(i);
                std::string prefix = "framesRect[" + std::to_string(i) + "]";

                separatorText(frameLabel.c_str());

                beginTable(cpType, getLabelSize("Frame"), frameGroupStr);

                // Frame row: Preview + Trash button
                propertyHeader("Frame", -1, false, false);

                {
                    float previewSize = ImGui::GetFrameHeight() * 2.2f;
                    float clearButtonFramePadding = ImGui::GetStyle().FramePadding.x / 4.0f;
                    float clearButtonWidth = ImGui::CalcTextSize(ICON_FA_TRASH_CAN).x;
                    ImVec2 deleteButtonSize = ImVec2(clearButtonWidth + clearButtonFramePadding * 2, 0);
                    ImVec2 arrowButtonSize = ImGui::CalcItemSize(ImVec2(0, 0), ImGui::GetFrameHeight(), ImGui::GetFrameHeight());
                    ImVec2 applyButtonSize = arrowButtonSize;
                    ImVec2 resizeButtonSize = arrowButtonSize;

                    bool hasFramePreview = !previewTexture.empty() && sprite.framesRect[i].rect.getWidth() > 0.0f && sprite.framesRect[i].rect.getHeight() > 0.0f;
                    bool hasValidMeshTextureRect = meshComp && meshComp->numSubmeshes > 0;
                    bool canApplyFrame = hasValidMeshTextureRect && !previewTexture.empty() && previewTexture.getWidth() > 0 && previewTexture.getHeight() > 0;
                    bool canResizeToFrame = sprite.framesRect[i].rect.getWidth() > 0.0f && sprite.framesRect[i].rect.getHeight() > 0.0f;
                    unsigned int frameWidth = canResizeToFrame ? static_cast<unsigned int>(sprite.framesRect[i].rect.getWidth()) : 0;
                    unsigned int frameHeight = canResizeToFrame ? static_cast<unsigned int>(sprite.framesRect[i].rect.getHeight()) : 0;
                    Rect normalizedFrameRect = sprite.framesRect[i].rect;
                    if (canApplyFrame) {
                        normalizedFrameRect = Rect(
                            sprite.framesRect[i].rect.getX() / (float)previewTexture.getWidth(),
                            sprite.framesRect[i].rect.getY() / (float)previewTexture.getHeight(),
                            sprite.framesRect[i].rect.getWidth() / (float)previewTexture.getWidth(),
                            sprite.framesRect[i].rect.getHeight() / (float)previewTexture.getHeight()
                        );
                    }
                    bool isAppliedFrame = false;
                    if (hasValidMeshTextureRect) {
                        const Rect& appliedRect = meshComp->submeshes[0].textureRect;
                        isAppliedFrame = appliedRect.getX() == normalizedFrameRect.getX()
                                && appliedRect.getY() == normalizedFrameRect.getY()
                                && appliedRect.getWidth() == normalizedFrameRect.getWidth()
                                && appliedRect.getHeight() == normalizedFrameRect.getHeight();
                    }
                        // (a Native Size sprite takes each frame's size by itself, #1006)
                        bool isSizedToFrame = canResizeToFrame && (sprite.isNativeSize() || (sprite.width == frameWidth && sprite.height == frameHeight));

                    float trailingWidth = arrowButtonSize.x
                            + ImGui::GetStyle().ItemSpacing.x + applyButtonSize.x
                            + ImGui::GetStyle().ItemSpacing.x + resizeButtonSize.x
                            + ImGui::GetStyle().ItemSpacing.x + deleteButtonSize.x;
                    if (hasFramePreview) {
                        trailingWidth += previewSize + ImGui::GetStyle().ItemSpacing.x;
                    }

                    float targetX = ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - trailingWidth);
                    ImGui::SetCursorPosX(targetX);

                    if (hasFramePreview) {
                        drawSpriteFramePreview(&previewTexture, sprite.framesRect[i].rect, ImVec2(previewSize, previewSize), "##frame_preview");
                        if (ImGui::IsItemHovered()) {
                            ImGui::BeginTooltip();
                            ImGui::Text("%s", frameLabel.c_str());

                            float tooltipMaxSize = Theme::dpi(200.0f);
                            float scale = std::min(tooltipMaxSize / std::max(1.0f, sprite.framesRect[i].rect.getWidth()),
                                                   tooltipMaxSize / std::max(1.0f, sprite.framesRect[i].rect.getHeight()));
                            scale = std::min(scale, 1.0f);
                            ImVec2 tooltipSize(std::max(Theme::dpi(32.0f), sprite.framesRect[i].rect.getWidth() * scale),
                                               std::max(Theme::dpi(32.0f), sprite.framesRect[i].rect.getHeight() * scale));

                            drawSpriteFramePreview(&previewTexture, sprite.framesRect[i].rect, tooltipSize, "##frame_preview_tooltip");
                            ImGui::EndTooltip();
                        }

                        ImGui::SameLine();
                    }

                    if (ImGui::ArrowButton("##toggle_frame", spriteFramesButtonGroups[frameGroupStr] ? ImGuiDir_Up : ImGuiDir_Down)) {
                        spriteFramesButtonGroups[frameGroupStr] = !spriteFramesButtonGroups[frameGroupStr];
                    }
                    ImGui::SameLine();

                    bool deleted = false;
                    ImGui::BeginDisabled(!canApplyFrame || isAppliedFrame);
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(clearButtonFramePadding, ImGui::GetStyle().FramePadding.y));
                    if (ImGui::Button(ICON_FA_CHECK "##apply_frame", applyButtonSize)) {
                        editor::MultiPropertyCmd* multiCmd = new editor::MultiPropertyCmd();
                        multiCmd->addPropertyCmd<Vector4>(project, sceneProject->id, entities[0], ComponentType::MeshComponent,
                            "submeshes[0].textureRect", Vector4(normalizedFrameRect.getX(), normalizedFrameRect.getY(), normalizedFrameRect.getWidth(), normalizedFrameRect.getHeight()));
                        multiCmd->setNoMerge();
                        CommandHandle::get(project->getSelectedSceneId())->addCommand(multiCmd);
                    }
                    if (ImGui::IsItemHovered()) {
                        if (!meshComp) {
                            ImGui::SetTooltip("Sprite GameObject has no Mesh Renderer");
                        } else if (meshComp->numSubmeshes == 0) {
                            ImGui::SetTooltip("Sprite mesh has no submeshes");
                        } else if (!canApplyFrame) {
                            ImGui::SetTooltip("Sprite needs a valid texture to apply a frame");
                        } else {
                            ImGui::SetTooltip("Apply frame to sprite");
                        }
                    }
                    ImGui::PopStyleVar();
                    ImGui::EndDisabled();

                    ImGui::SameLine();

                    ImGui::BeginDisabled(!canResizeToFrame || isSizedToFrame);
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(clearButtonFramePadding, ImGui::GetStyle().FramePadding.y));
                    if (ImGui::Button(ICON_FA_EXPAND "##resize_to_frame", resizeButtonSize)) {
                        editor::MultiPropertyCmd* multiCmd = new editor::MultiPropertyCmd();
                        multiCmd->addPropertyCmd<unsigned int>(project, sceneProject->id, entities[0], cpType,
                            "width", frameWidth);
                        multiCmd->addPropertyCmd<unsigned int>(project, sceneProject->id, entities[0], cpType,
                            "height", frameHeight);
                        multiCmd->setNoMerge();
                        CommandHandle::get(project->getSelectedSceneId())->addCommand(multiCmd);
                    }
                    if (ImGui::IsItemHovered()) {
                        if (!canResizeToFrame) {
                            ImGui::SetTooltip("Frame needs a valid size to resize the sprite");
                        } else if (isSizedToFrame) {
                            ImGui::SetTooltip("Sprite already matches this frame size");
                        } else {
                            ImGui::SetTooltip("Resize sprite to this frame size");
                        }
                    }
                    ImGui::PopStyleVar();
                    ImGui::EndDisabled();

                    ImGui::SameLine();

                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(clearButtonFramePadding, ImGui::GetStyle().FramePadding.y));
                    if (ImGui::Button(ICON_FA_TRASH_CAN"##delete_frame")) {
                        editor::MultiPropertyCmd* multiCmd = new editor::MultiPropertyCmd();

                        // Shift frames after deleted one
                        for (unsigned int j = i; j + 1 < sprite.numFramesRect; j++) {
                            std::string srcPrefix = "framesRect[" + std::to_string(j + 1) + "]";
                            std::string dstPrefix = "framesRect[" + std::to_string(j) + "]";
                            multiCmd->addPropertyCmd<std::string>(project, sceneProject->id, entities[0], cpType,
                                dstPrefix + ".name", sprite.framesRect[j + 1].name);
                            multiCmd->addPropertyCmd<Vector4>(project, sceneProject->id, entities[0], cpType,
                                dstPrefix + ".rect", Vector4(sprite.framesRect[j + 1].rect.getX(), sprite.framesRect[j + 1].rect.getY(),
                                    sprite.framesRect[j + 1].rect.getWidth(), sprite.framesRect[j + 1].rect.getHeight()));
                        }

                        // Clear last slot
                        unsigned int lastIdx = sprite.numFramesRect - 1;
                        std::string lastPrefix = "framesRect[" + std::to_string(lastIdx) + "]";
                        multiCmd->addPropertyCmd<std::string>(project, sceneProject->id, entities[0], cpType, lastPrefix + ".name", std::string(""));
                        multiCmd->addPropertyCmd<Vector4>(project, sceneProject->id, entities[0], cpType, lastPrefix + ".rect", Vector4(0, 0, 0, 0));

                        // Decrement count
                        multiCmd->addPropertyCmd<unsigned int>(project, sceneProject->id, entities[0], cpType,
                            "numFramesRect", sprite.numFramesRect - 1);

                        multiCmd->setNoMerge();
                        CommandHandle::get(project->getSelectedSceneId())->addCommand(multiCmd);
                        deleted = true;
                    }
                    ImGui::PopStyleVar();
                    ImGui::PopStyleColor(2);

                    // Name and Rect rows
                    if (!deleted && spriteFramesButtonGroups[frameGroupStr]) {
                        propertyRow(RowPropertyType::String, cpType, prefix + ".name", "Name", sceneProject, entities);
                        propertyRow(RowPropertyType::Vector4, cpType, prefix + ".rect", "Rect", sceneProject, entities, settingsFrameRect);
                    }
                }

                endTable();

                ImGui::PopID();
            }
        }
    } else {
        separatorText("Sprite Frames");
        textfit::wrappedDisabled("Select a single GameObject to edit sprite frames");
    }
}

void editor::InspectorWindow::drawCameraComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    Scene* scene = sceneProject->scene;
    CameraComponent& camera = scene->getComponent<CameraComponent>(entities[0]);

    float firstColSize = std::max({getLabelSize("Auto Resize"), getLabelSize("Culling Mask"), getLabelSize("Transparency Mode")});

    beginTable(cpType, firstColSize);

    RowSettings enumSettings;
    enumSettings.enumEntries = &entriesCameraType;
    propertyRow(RowPropertyType::Enum, cpType, "type", "Type", sceneProject, entities, enumSettings);

    RowSettings defaultSettings;

    propertyRow(RowPropertyType::LayerMask, cpType, "cullingMask", "Culling Mask", sceneProject, entities, defaultSettings);

    propertyRow(RowPropertyType::Bool, cpType, "useTarget", "Use Target", sceneProject, entities, defaultSettings);

    if (camera.useTarget){
        propertyRow(RowPropertyType::Vector3, cpType, "target", "Target", sceneProject, entities, defaultSettings);
    }
    propertyRow(RowPropertyType::Direction, cpType, "up", "Up", sceneProject, entities, defaultSettings);

    if (camera.type == CameraType::CAMERA_PERSPECTIVE) {
        RowSettings fovSettings;
        fovSettings.format = "%.3f";
        fovSettings.stepSize = 0.01f;
        propertyRow(RowPropertyType::Float, cpType, "yfov", "Y FOV", sceneProject, entities, fovSettings);

        propertyRow(RowPropertyType::Float, cpType, "aspect", "Aspect", sceneProject, entities, defaultSettings);
    }

    // S94 F28: Unity's Size; while set it places the bounds, which then show what it gave them
    if (camera.type == CameraType::CAMERA_ORTHO) {
        RowSettings sizeSettings;
        sizeSettings.help = "Half the view's height in world units; the width follows the aspect. 0: off, the bounds below stay as set.";
        propertyRow(RowPropertyType::FloatPositive, cpType, "orthographicSize", "Size", sceneProject, entities, sizeSettings);
    }
    if (camera.type == CameraType::CAMERA_ORTHO || camera.type == CameraType::CAMERA_UI) {
        const bool sized = camera.type == CameraType::CAMERA_ORTHO && camera.orthographicSize > 0.0f;
        ImGui::BeginDisabled(sized);
        RowSettings clipSettings;
        clipSettings.help = sized ? "Set by Size" : "Setting a bound turns Auto Resize off";
        propertyRow(RowPropertyType::Float, cpType, "left", "Left", sceneProject, entities, clipSettings);
        propertyRow(RowPropertyType::Float, cpType, "right", "Right", sceneProject, entities, defaultSettings);
        propertyRow(RowPropertyType::Float, cpType, "bottom", "Bottom", sceneProject, entities, defaultSettings);
        propertyRow(RowPropertyType::Float, cpType, "top", "Top", sceneProject, entities, defaultSettings);
        ImGui::EndDisabled();
    }

    propertyRow(RowPropertyType::Float, cpType, "near", "Near", sceneProject, entities, defaultSettings);
    propertyRow(RowPropertyType::Float, cpType, "far", "Far", sceneProject, entities, defaultSettings);

    propertyRow(RowPropertyType::Bool, cpType, "depthTest", "Depth Test", sceneProject, entities, defaultSettings);
    propertyRow(RowPropertyType::Bool, cpType, "autoResize", "Auto Resize", sceneProject, entities, defaultSettings);

    // S57 R4: weighted blended OIT for the alpha-blended materials
    RowSettings transparencySettings;
    transparencySettings.enumEntries = &entriesTransparencyMode;
    transparencySettings.help = "Sorted draws blended renderers back to front, one at a time. Order Independent draws alpha-blended "
                                "materials through weighted blended OIT: one extra pass into RGBA16F+R16F targets and a fullscreen "
                                "resolve; Sorted on devices without half-float targets. Additive and multiply blending stay sorted.";
    propertyRow(RowPropertyType::Enum, cpType, "transparencyMode", "Transparency Mode", sceneProject, entities, transparencySettings);
    if (camera.transparencyMode == TransparencyMode::ORDER_INDEPENDENT){
        RowSettings weightSettings;
        weightSettings.indent = true;
        weightSettings.stepSize = 0.01f;
        weightSettings.format = "%.4f";
        weightSettings.help = "Multiplies the view depths the OIT weight takes: lower it for large scenes, so far layers keep their weight.";
        propertyRow(RowPropertyType::FloatPositive, cpType, "oitWeightScale", "OIT Weight Scale", sceneProject, entities, weightSettings);
    }

    if (entities.size() == 1 && sceneProject->sceneRender && sceneWindow) {
        Entity cameraEntity = entities[0];
        bool previewingThisCamera = sceneProject->sceneRender->isPreviewCameraActive()
            && sceneProject->sceneRender->getPreviewCameraEntity() == cameraEntity;
        bool canPreviewCamera = sceneProject->playState == ScenePlayState::STOPPED
            && scene->findComponent<Transform>(cameraEntity);

        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::Text("Preview");
        ImGui::TableSetColumnIndex(1);
        ImGui::BeginDisabled(!canPreviewCamera);
        if (previewingThisCamera) {
            if (ImGui::Button(ICON_FA_XMARK" Exit")) {
                sceneWindow->stopViewingCamera(sceneProject->id);
            }
        } else {
            if (ImGui::Button(ICON_FA_VIDEO" View")) {
                sceneWindow->viewThroughCamera(sceneProject->id, cameraEntity);
            }
        }
        ImGui::EndDisabled();
        if (!canPreviewCamera && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip(sceneProject->playState == ScenePlayState::STOPPED ? "Camera transform unavailable" : "Stop the scene to preview cameras");
        }
    }

    // the scene's post-processing (scene settings) reaches the main camera only
    if (entities.size() == 1 && sceneProject->sceneType != SceneType::SCENE_UI) {
        const bool mainCamera = sceneProject->mainCamera == entities[0];
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::Text("Post");
        ImGui::TableSetColumnIndex(1);
        ImGui::TextDisabled("%s", mainCamera ? "Main camera: post-processed" : "Not post-processed");
        ImGui::SetItemTooltip("%s", mainCamera
            ? "The scene's Post-processing settings (Inspector with nothing selected) apply to this camera's image."
            : "Only the scene's main camera is post-processed (Scene settings > Post-processing); other cameras, "
              "render-to-texture ones included, draw without it.");
    }

    endTable();

    // framebuffer settings only matter when the camera renders into a texture
    // (bind a camera to a texture by dragging it onto a texture slot)
    if (camera.renderToTexture){
        RowSettings sizeSettings;
        sizeSettings.stepSize = 1.0f;

        RowSettings filterSettings;
        filterSettings.enumEntries = &editor::inspectorwindow::entriesTextureFilter;

        separatorText("Render Target");
        beginTable(cpType, std::max(getLabelSize("Render Shadows"), getLabelSize("Update Mode")), "camera_framebuffer");
        propertyRow(RowPropertyType::UInt, cpType, "framebufferWidth", "Width", sceneProject, entities, sizeSettings);
        propertyRow(RowPropertyType::UInt, cpType, "framebufferHeight", "Height", sceneProject, entities, sizeSettings);
        propertyRow(RowPropertyType::Enum, cpType, "framebufferFilter", "Filter", sceneProject, entities, filterSettings);

        // scene-rendering-controls R24: when it renders, and whether its image has shadows
        RowSettings updateSettings;
        updateSettings.enumEntries = &entriesCameraUpdateMode;
        updateSettings.help = "Every Frame renders each frame. When Visible renders when something drawn last frame showed its texture, "
                              "or one showing it comes into view (frustum, not occlusion). Interval renders every Interval seconds of "
                              "real time. Via Scripting renders only after camera:render(). A skipped frame keeps the last image.";
        propertyRow(RowPropertyType::Enum, cpType, "updateMode", "Update Mode", sceneProject, entities, updateSettings);
        if (camera.updateMode == CameraUpdateMode::INTERVAL){
            RowSettings intervalSettings;
            intervalSettings.indent = true;
            intervalSettings.stepSize = 0.05f;
            intervalSettings.format = "%.2f s";
            intervalSettings.help = "Seconds between renders, unscaled: it keeps going at edit time and at time scale 0.";
            propertyRow(RowPropertyType::FloatPositive, cpType, "updateInterval", "Interval", sceneProject, entities, intervalSettings);
        }
        RowSettings shadowSettings;
        shadowSettings.help = "Off: its image shows no shadows and it makes no shadow map of its own.";
        propertyRow(RowPropertyType::Bool, cpType, "renderShadows", "Render Shadows", sceneProject, entities, shadowSettings);

        // what its Update Mode did in the last frame
        if (entities.size() == 1 && camera.updateMode == CameraUpdateMode::WHEN_VISIBLE){
            if (std::shared_ptr<RenderSystem> render = scene->getSystem<RenderSystem>()){
                for (const RenderSystem::RenderTextureCameraStats& row : render->getRenderTextureCameraStats()){
                    if (row.entity != entities[0] || !row.skipReason || std::strcmp(row.skipReason, "no_consumer") != 0)
                        continue;
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(1);
                    // (greyed; its ### id stays the same for find_ui_item and the UI probe)
                    ImGui::Selectable("Skipped last frame: nothing visible shows this texture###camera_skipped_no_consumer", false,
                                      ImGuiSelectableFlags_Disabled);
                }
            }
        }
        endTable();
    }
}

void editor::InspectorWindow::drawAudioComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    // an Animation's audio action (S40 R22)
    if (sceneProject->scene->findComponent<ActionComponent>(entities.front())){
        ImGui::TextColored(Theme::Colors::SubtleText, ICON_FA_FILM " Timeline audio: plays when its action starts");
    }
    RowSettings compactSettings;
    compactSettings.secondColSize = 7 * ImGui::GetFontSize();

    RowSettings floatSettings = compactSettings;
    floatSettings.format = "%.3f";
    floatSettings.stepSize = 0.01f;

    RowSettings doubleSettings = floatSettings;

    beginTable(cpType, getLabelSize("Audio Clip"));

    if (!sceneProject->scene->getComponent<AudioSourceComponent>(entities.front()).event.empty()) {
        // the event plays: its clip is ignored (S37 R9)
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted("Audio Clip");
        ImGui::TableNextColumn();
        ImGui::TextDisabled("(played by the event)");
    } else if (entities.size() == 1) {
        Entity entity = entities[0];
        AudioSourceComponent& audio = sceneProject->scene->getComponent<AudioSourceComponent>(entity);

        auto setAudioFilename = [&](const std::filesystem::path& selectedPath) -> bool {
            std::filesystem::path assetsPath = std::filesystem::absolute(project->getAssetsPath()).lexically_normal();
            std::filesystem::path filePath = project->resolveAssetPath(selectedPath);
            filePath = std::filesystem::absolute(filePath).lexically_normal();

            std::error_code errorCode;
            std::filesystem::path relative = std::filesystem::relative(filePath, assetsPath, errorCode);
            std::string relativePath = relative.generic_string();
            if (errorCode || relative.empty() || *relative.begin() == "..") {
                ImGui::OpenPopup("Audio Import Error");
                return false;
            }

            if (!Util::isAudioFile(relativePath)) {
                return false;
            }

            CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(
                new PropertyCmd<std::string>(project, sceneProject->id, entity, cpType, "filename", relativePath)
            );
            return true;
        };

        std::string currentPath = audio.filename;

        prefabRowProperty = "filename";
        if (propertyHeader("Audio Clip", -1, !currentPath.empty())) {
            CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(
                new PropertyCmd<std::string>(project, sceneProject->id, entity, cpType, "filename", "")
            );
            currentPath = "";
        }

        std::string displayName = currentPath.empty() ? "< Not set >" : std::filesystem::path(currentPath).filename().string();
        float availWidth = ImGui::GetContentRegionAvail().x;
        float buttonWidth = ImGui::CalcTextSize(ICON_FA_FOLDER_OPEN).x + ImGui::GetStyle().FramePadding.x * 2;

        ImGui::BeginGroup();

        ImGui::PushStyleColor(ImGuiCol_ChildBg, Theme::Colors::filenameLabel);
        ImGui::BeginChild("audiofilename", ImVec2(availWidth - buttonWidth - ImGui::GetStyle().ItemSpacing.x, ImGui::GetFrameHeight()),
            false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        float textWidth = ImGui::CalcTextSize(displayName.c_str()).x;
        float childAvail = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(std::max(0.0f, childAvail - textWidth - 2));
        ImGui::SetCursorPosY(ImGui::GetStyle().FramePadding.y);
        if (currentPath.empty())
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        ImGui::Text("%s", displayName.c_str());
        if (currentPath.empty())
            ImGui::PopStyleColor();
        ImGui::EndChild();
        if (!currentPath.empty()){
            ImGui::SetItemTooltip("%s", currentPath.c_str());
        }
        ImGui::PopStyleColor();

        ImGui::SameLine();

        if (ImGui::Button(ICON_FA_FOLDER_OPEN "##audio_load")) {
            std::string path = editor::FileDialogs::openFileDialog(project->getAssetsPath().string(), FILE_DIALOG_AUDIO);
            if (!path.empty()) {
                setAudioFilename(path);
            }
        }

        ImGui::EndGroup();

        if (sceneProject && sceneProject->playState == ScenePlayState::STOPPED) {
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files", ImGuiDragDropFlags_AcceptBeforeDelivery)) {
                    std::vector<std::string> receivedStrings = editor::Util::getStringsFromPayload(payload);
                    if (!receivedStrings.empty()) {
                        std::filesystem::path droppedPath(receivedStrings[0]);
                        std::filesystem::path filePath = project->resolveAssetPath(droppedPath);
                        std::error_code errorCode;
                        std::filesystem::path relative = std::filesystem::relative(std::filesystem::absolute(filePath), std::filesystem::absolute(project->getAssetsPath()), errorCode);
                        if (!errorCode && Util::isAudioFile(relative.generic_string()) && payload->IsDelivery()) {
                            if (setAudioFilename(droppedPath)) {
                                ImGui::SetWindowFocus(InspectorWindow::WINDOW_NAME);
                            }
                        }
                    }
                }
                // a built-in clip from the Sound Browser: imported first
                if (const ImGuiPayload* builtin = ImGui::AcceptDragDropPayload(SoundBrowserWindow::BUILTIN_PAYLOAD)) {
                    std::vector<std::string> sounds;
                    std::string dropError;
                    if (SoundDrop::resolve(project, builtin, sounds, dropError) && !sounds.empty()) setAudioFilename(sounds.front());
                    if (!dropError.empty()) Out::warning("Sound drop: %s", dropError.c_str());
                }
                ImGui::EndDragDropTarget();
            }
        }

        if (EditorModal::begin("Audio Import Error", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("Selected file must be an audio file within the project directory.");
            EditorModal::message("Selected file must be an audio file within the project directory.");
            ImGui::Separator();
            float buttonModalWidth = 120;
            float windowWidth = ImGui::GetWindowSize().x;
            ImGui::SetCursorPosX((windowWidth - buttonModalWidth) * 0.5f);
            if (EditorModal::button("OK", "ok", ImVec2(120, 0))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }else{
        propertyRow(RowPropertyType::Asset, cpType, "filename", "Audio Clip", sceneProject, entities);
    }

    RowSettings stateSettings = compactSettings;
    stateSettings.enumEntries = &entriesAudioState;
    propertyRow(RowPropertyType::Enum, cpType, "state", "State", sceneProject, entities, stateSettings);

    endTable();

    drawAudioEventRows(cpType, sceneProject, entities);

    if (entities.size() == 1) {
        Entity entity = entities[0];
        AudioSourceComponent& audio = sceneProject->scene->getComponent<AudioSourceComponent>(entity);
        bool sceneIsStopped = sceneProject->playState == ScenePlayState::STOPPED;
        SoundPreviewRuntime& ap = soundPreviewRuntime;
        bool isThisPreview = ap.active && ap.sceneId == sceneProject->id && ap.entity == entity;
        // a capture's mix is the Play's alone
        const bool capturing = AudioCapture::isActive();

        if (ap.active && (!isThisPreview || !sceneIsStopped || capturing || ap.filename != audio.filename)) {
            stopSoundPreview(!isThisPreview || ap.filename != audio.filename);
            isThisPreview = false;
        }

        if (isThisPreview) {
            updateSoundPreview(audio);
            isThisPreview = ap.active && ap.sceneId == sceneProject->id && ap.entity == entity;
        }

        ImGui::Separator();
        ImGui::BeginDisabled(!sceneIsStopped || audio.filename.empty() || capturing);

        if (isThisPreview && ap.playing) {
            if (ImGui::Button(ICON_FA_PAUSE "##audio_pause")) {
                pauseSoundPreview();
            }
        } else {
            if (ImGui::Button(ICON_FA_PLAY "##audio_play")) {
                if (!startSoundPreview(sceneProject, entity, audio)) {
                    ImGui::OpenPopup("Audio Preview Error");
                } else {
                    isThisPreview = true;
                }
            }
            if (capturing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("Audio preview is off while Play captures audio");
            }
        }
        ImGui::SameLine();

        ImGui::BeginDisabled(!isThisPreview);
        if (ImGui::Button(ICON_FA_STOP "##audio_stop")) {
            stopSoundPreview();
            isThisPreview = false;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();

        double previewTime = isThisPreview ? ap.time : 0.0;
        double previewLength = (ap.loaded && ap.sceneId == sceneProject->id && ap.entity == entity && ap.filename == audio.filename) ? ap.length : audio.length;
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%.2fs", previewTime);
        ImGui::SameLine();

        float timelineWidth = std::max(ImGui::GetContentRegionAvail().x, 1.0f);
        float frameHeight = ImGui::GetFrameHeight();
        float timelineHeight = 6.0f;
        float rounding = timelineHeight * 0.5f;
        ImVec2 timelinePos = ImGui::GetCursorScreenPos();

        ImGui::InvisibleButton("##audio_timeline_strip", ImVec2(timelineWidth, frameHeight));
        bool timelineHovered = ImGui::IsItemHovered();
        bool timelineClicked = ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left);

        if (sceneIsStopped && previewLength > 0.0 && timelineClicked) {
            float mouseX = ImGui::GetIO().MousePos.x;
            float clickFraction = std::clamp((mouseX - timelinePos.x) / timelineWidth, 0.0f, 1.0f);
            double seekTime = clickFraction * previewLength;
            if (!seekSoundPreview(sceneProject, entity, audio, seekTime)) {
                ImGui::OpenPopup("Audio Preview Error");
            } else {
                isThisPreview = true;
            }
        }

        if (timelineHovered && previewLength > 0.0) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        ImGuiStyle& style = ImGui::GetStyle();
        ImVec4 trackColor = style.Colors[ImGuiCol_TextDisabled];
        trackColor.w = 0.22f;
        ImVec4 fillColor = style.Colors[ImGuiCol_PlotHistogram];
        float fraction = (previewLength > 0.0) ? std::clamp(static_cast<float>(previewTime / previewLength), 0.0f, 1.0f) : 0.0f;

        ImVec2 barMin(timelinePos.x, timelinePos.y + (frameHeight - timelineHeight) * 0.5f);
        ImVec2 barMax(timelinePos.x + timelineWidth, barMin.y + timelineHeight);
        drawList->AddRectFilled(barMin, barMax, ImGui::GetColorU32(trackColor), rounding);

        if (fraction > 0.0f) {
            ImVec2 fillMax(barMin.x + timelineWidth * fraction, barMax.y);
            drawList->AddRectFilled(barMin, fillMax, ImGui::GetColorU32(fillColor), rounding);
        }

        ImGui::EndDisabled();

        if (EditorModal::begin("Audio Preview Error", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextWrapped("%s", ap.error.c_str());
            EditorModal::message(ap.error);
            ImGui::Separator();
            float buttonModalWidth = 120;
            float windowWidth = ImGui::GetWindowSize().x;
            ImGui::SetCursorPosX((windowWidth - buttonModalWidth) * 0.5f);
            if (EditorModal::button("OK", "ok", ImVec2(120, 0))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }

    separatorText("Playback");

    beginTable(cpType, getLabelSize("Ignore Listener Pause"), "audio_playback_settings");

    // Output: the mixer group (Unity's outputAudioMixerGroup), by name; "" is Master
    {
        const std::vector<std::string> groups = AudioMixer::getGroupNames();
        auto shownGroup = [](const AudioSourceComponent& audio) {
            if (!audio.outputGroup.empty()) {
                const std::string name = AudioMixer::getGroupName(audio.outputGroup);
                if (!name.empty()) return name;
            }
            return audio.outputGroupName;
        };
        const std::string current = shownGroup(sceneProject->scene->getComponent<AudioSourceComponent>(entities[0]));
        bool different = false;
        for (Entity entity : entities) {
            different = different || shownGroup(sceneProject->scene->getComponent<AudioSourceComponent>(entity)) != current;
        }
        const bool missing = !current.empty() && !AudioMixer::hasGroup(current);
        const std::string masterName = groups.empty() ? std::string("Master") : groups[0];

        prefabRowProperty = "outputGroup";
        bool reset = propertyHeader("Output", compactSettings.secondColSize * 1.6f, !current.empty() && !different);
        std::string chosen;
        bool choose = false;
        const std::string preview = different ? std::string("-") : current.empty() ? masterName :
                                    missing ? current + " (not in the mixer)" : current;
        if (ImGui::BeginCombo("##audio_output_group", preview.c_str())) {
            for (size_t i = 0; i < groups.size(); i++) {
                // Master is the empty name: a source keeps playing through it whatever it is called
                const std::string value = i == 0 ? "" : groups[i];
                const bool selected = !different && value == current;
                if (ImGui::Selectable(groups[i].c_str(), selected)) {
                    chosen = value;
                    choose = true;
                }
            }
            ImGui::Separator();
            if (ImGui::Selectable(ICON_FA_SLIDERS " Open Audio Mixer...")) {
                editor::getEditorHost().openAudioMixerWindow();
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("%s", AudioMixer::hasAsset() ? ("The mixer group it plays through (" + AudioMixer::getPath() + ")").c_str()
                                                           : "The mixer group it plays through. The project has no mixer yet: Window > Audio > Audio Mixer.");
        if (reset) {
            chosen = "";
            choose = true;
        }
        if (choose && (different || chosen != current)) {
            auto* multi = new MultiPropertyCmd();
            for (Entity entity : entities) {
                multi->addPropertyCmd<std::string>(project, sceneProject->id, entity, cpType, "outputGroup", chosen);
            }
            CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(multi);
        }
    }

    propertyRow(RowPropertyType::DoublePositive, cpType, "volume", "Volume", sceneProject, entities, doubleSettings);
    RowSettings pitchSettings = floatSettings;
    pitchSettings.help = "Playback speed: 2 is an octave up and twice as fast (Unity's Pitch; Lua pitch or speed)";
    propertyRow(RowPropertyType::FloatPositive, cpType, "speed", "Pitch", sceneProject, entities, pitchSettings);

    RowSettings panSettings = floatSettings;
    panSettings.help = "-1 left, 0 center, 1 right";
    propertyRow(RowPropertyType::Float, cpType, "pan", "Pan", sceneProject, entities, panSettings);

    // Unity's Spatial Blend (S97 REQ-18, REQ-38)
    RowSettings blendSettings = floatSettings;
    blendSettings.floatMin = 0.0f;
    blendSettings.floatMax = 1.0f;
    blendSettings.format = "2D %.2f 3D";
    blendSettings.help = "0 plays 2D (Pan, no distance attenuation); 1 plays 3D from the GameObject's position; between them a mix without Doppler. A source without a Transform plays 2D.";
    propertyRow(RowPropertyType::Float_0_1, cpType, "spatialBlend", "Spatial Blend", sceneProject, entities, blendSettings);

    propertyRow(RowPropertyType::Bool, cpType, "looping", "Looping", sceneProject, entities, compactSettings);
    propertyRow(RowPropertyType::DoublePositive, cpType, "loopingPoint", "Loop Point", sceneProject, entities, doubleSettings);
    propertyRow(RowPropertyType::Bool, cpType, "protectVoice", "Protect Voice", sceneProject, entities, compactSettings);
    propertyRow(RowPropertyType::Bool, cpType, "enableClocked", "Clocked", sceneProject, entities, compactSettings);
    propertyRow(RowPropertyType::Bool, cpType, "inaudibleBehaviorMustTick", "Inaudible Must Tick", sceneProject, entities, compactSettings);
    propertyRow(RowPropertyType::Bool, cpType, "inaudibleBehaviorKill", "Inaudible Kill", sceneProject, entities, compactSettings);

    RowSettings prioritySettings = compactSettings;
    prioritySettings.stepSize = 1.0f;
    prioritySettings.intMin = 0;
    prioritySettings.intMax = 256;
    prioritySettings.help = "0 is the most important, 256 the least (Unity). Past the voice limit (Project Settings > Audio) the least important voice is stopped.";
    propertyRow(RowPropertyType::Int, cpType, "priority", "Priority", sceneProject, entities, prioritySettings);

    RowSettings voicesSettings = compactSettings;
    voicesSettings.stepSize = 1.0f;
    voicesSettings.intMin = 1;
    voicesSettings.intMax = 64;
    voicesSettings.help = "Voices of this source at once (the clip and its PlayOneShot voices); past it the oldest one-shot is stopped.";
    propertyRow(RowPropertyType::Int, cpType, "maxVoices", "Max Voices", sceneProject, entities, voicesSettings);

    RowSettings listenerSettings = compactSettings;
    listenerSettings.help = "Keeps playing while AudioListener.pause is set (the sounds of a pause menu)";
    propertyRow(RowPropertyType::Bool, cpType, "ignoreListenerPause", "Ignore Listener Pause", sceneProject, entities, listenerSettings);

    RowSettings loadTypeSettings;
    loadTypeSettings.enumEntries = &entriesAudioLoadType;
    loadTypeSettings.help = "Auto streams files of 1 MiB or more (music) and decodes smaller ones (effects, no latency)";
    propertyRow(RowPropertyType::Enum, cpType, "loadType", "Load Type", sceneProject, entities, loadTypeSettings);
    if (entities.size() == 1) {
        const AudioSourceComponent& audio = sceneProject->scene->getComponent<AudioSourceComponent>(entities[0]);
        if (!audio.filename.empty()) {
            const uint64_t bytes = SoundPool::fileSize(audio.filename);
            const AudioLoadType resolved = SoundPool::resolveLoadType(audio.filename, audio.loadType);
            const char* names[] = {"Auto", "Decompress On Load", "Compressed In Memory", "Streaming"};
            char text[160];
            snprintf(text, sizeof(text), "%s%s, file %.2f MB", audio.loadType == AudioLoadType::Auto ? "Auto: " : "",
                     names[(int)resolved], bytes / (1024.0 * 1024.0));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", text);
        }
    }

    // the 3D settings matter where the blend has some 3D and a Transform places it
    bool show3DSettings = false;
    for (Entity entity : entities){
        Signature signature = sceneProject->scene->getSignature(entity);
        show3DSettings = show3DSettings || (signature.test(sceneProject->scene->getComponentId<Transform>()) &&
                                            sceneProject->scene->getComponent<AudioSourceComponent>(entity).spatialBlend > 0.0f);
    }

    endTable();

    if (show3DSettings){
        separatorText("3D Audio Source Settings");

        beginTable(cpType, getLabelSize("Max Distance"), "audio_3d_settings");

        RowSettings attenuationSettings;
        attenuationSettings.enumEntries = &entriesAudioAttenuation;
        propertyRow(RowPropertyType::FloatPositive, cpType, "minDistance", "Min Distance", sceneProject, entities, floatSettings);
        propertyRow(RowPropertyType::FloatPositive, cpType, "maxDistance", "Max Distance", sceneProject, entities, floatSettings);
        propertyRow(RowPropertyType::Enum, cpType, "attenuationModel", "Attenuation", sceneProject, entities, attenuationSettings);
        propertyRow(RowPropertyType::FloatPositive, cpType, "attenuationRolloffFactor", "Rolloff", sceneProject, entities, floatSettings);
        propertyRow(RowPropertyType::FloatPositive, cpType, "dopplerFactor", "Doppler", sceneProject, entities, floatSettings);

        // occlusion (S104 R4, R5, R8)
        RowSettings occlusionSettings = compactSettings;
        occlusionSettings.help = "A collider between the listener and this source muffles it: a ray a few times a second through the physics world.";
        propertyRow(RowPropertyType::Bool, cpType, "occlusion", "Occlusion", sceneProject, entities, occlusionSettings);
        bool occluding = false;
        bool withoutLowPass = false;
        for (Entity entity : entities) {
            const AudioSourceComponent& audio = sceneProject->scene->getComponent<AudioSourceComponent>(entity);
            if (!audio.occlusion) continue;
            occluding = true;
            const bool lowPass = std::any_of(audio.effects.begin(), audio.effects.end(),
                                             [](const AudioSourceEffectDef& effect) { return effect.type == "lowpass" && !effect.bypass; });
            withoutLowPass = withoutLowPass || !lowPass;
        }
        if (occluding) {
            RowSettings volumeSettings = floatSettings;
            volumeSettings.floatMin = 0.0f;
            volumeSettings.floatMax = 1.0f;
            volumeSettings.help = "Its volume factor when fully occluded.";
            propertyRow(RowPropertyType::Float_0_1, cpType, "occlusionVolume", "Occluded Volume", sceneProject, entities, volumeSettings);
            RowSettings cutoffSettings = compactSettings;
            cutoffSettings.format = "%.0f Hz";
            cutoffSettings.stepSize = 10.0f;
            cutoffSettings.help = "The cutoff its Low Pass effect falls to when fully occluded.";
            propertyRow(RowPropertyType::FloatPositive, cpType, "occlusionCutoff", "Occluded Cutoff", sceneProject, entities, cutoffSettings);
        }

        endTable();

        if (occluding && withoutLowPass) {
            ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION);
            ImGui::SameLine();
            ImGui::TextWrapped("Occlusion lowers only the volume: add an Audio Low Pass Filter (Add Component) for it to muffle.");
        }
    }

    // S97 WP-B: the source's own effects (Unity's filter components, below the source)
    drawAudioEffectRows(cpType, sceneProject, entities);
}

void editor::InspectorWindow::drawTilemapComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    RowSettings settingsInt;
    settingsInt.stepSize = 1.0f;
    settingsInt.secondColSize = 6 * ImGui::GetFontSize();

    RowSettings settingsTexScale;
    settingsTexScale.secondColSize = 6 * ImGui::GetFontSize();
    settingsTexScale.help = "Increase or decrease texture area by a factor";

    RowSettings settingsPpu;
    settingsPpu.secondColSize = 6 * ImGui::GetFontSize();
    settingsPpu.help = "Texels per world unit. 0 = Project (" + std::to_string(project->getPixelsPerUnit()) + ").";

    beginTable(cpType, getLabelSize("Pixels Per Unit"));
    propertyRow(RowPropertyType::UInt, cpType, "width", "Width", sceneProject, entities, settingsInt);
    propertyRow(RowPropertyType::UInt, cpType, "height", "Height", sceneProject, entities, settingsInt);
    propertyRow(RowPropertyType::Float, cpType, "textureScaleFactor", "Texture Scale", sceneProject, entities, settingsTexScale);
    propertyRowWithAutoButton(RowPropertyType::Bool, cpType, "flipY", "Flip Y", "automaticFlipY", "Automatic Flip Y", sceneProject, entities);
    propertyRow(RowPropertyType::FloatPositive, cpType, "pixelsPerUnit", "Pixels Per Unit", sceneProject, entities, settingsPpu);
    propertyRow(RowPropertyType::UInt, cpType, "reserveTiles", "Reserve Tiles", sceneProject, entities, settingsInt);
    endTable();

    if (entities.size() == 1) {
        // S50 R72: the conversion's check result and button, before the rects
        drawTilemapConvertSection(sceneProject, entities[0]);

        TilemapComponent& tilemap = sceneProject->scene->getComponent<TilemapComponent>(entities[0]);
        MeshComponent* meshComp = sceneProject->scene->findComponent<MeshComponent>(entities[0]);

        // Build submesh list for tileset slicer
        std::vector<TextureSlicerToolDialog::SubmeshInfo> submeshInfos;
        if (meshComp) {
            for (unsigned int s = 0; s < meshComp->numSubmeshes; s++) {
                TextureSlicerToolDialog::SubmeshInfo info;
                info.name = "Submesh " + std::to_string(s);
                info.texture = meshComp->submeshes[s].material.baseColorTexture;
                submeshInfos.push_back(info);
            }
        }

        // --- Tile Rects Section ---
        separatorText("Tile Rects");

        int activeTileRectCount = (int)tilemap.numTilesRect;

        // Slicer tool button
        if (ImGui::Button(ICON_FA_TABLE_CELLS " Slicer Tool", ImVec2(ImGui::GetContentRegionAvail().x, 0))) {
            textureSlicerToolDialog.openTileset(
                submeshInfos,
                static_cast<int>(tilemap.width),
                static_cast<int>(tilemap.height),
                [this, sceneProject, entities, cpType](const TextureSlicerToolDialog::SliceResult& result) {
                    editor::MultiPropertyCmd* multiCmd = new editor::MultiPropertyCmd();

                    TilemapComponent& tilemap = sceneProject->scene->getComponent<TilemapComponent>(entities[0]);

                    // Collect existing rects from other submeshes (keep them)
                    struct KeptRect {
                        std::string name;
                        int submeshId;
                        Vector4 rect;
                    };
                    std::vector<KeptRect> kept;
                    for (unsigned int i = 0; i < tilemap.numTilesRect; i++) {
                        if (tilemap.tilesRect[i].submeshId != result.submeshId) {
                            KeptRect kr;
                            kr.name = tilemap.tilesRect[i].name;
                            kr.submeshId = tilemap.tilesRect[i].submeshId;
                            kr.rect = Vector4(tilemap.tilesRect[i].rect.getX(), tilemap.tilesRect[i].rect.getY(),
                                              tilemap.tilesRect[i].rect.getWidth(), tilemap.tilesRect[i].rect.getHeight());
                            kept.push_back(kr);
                        }
                    }

                    unsigned int newTotal = (unsigned int)(kept.size() + result.rects.size());
                    unsigned int writeIndex = 0;

                    // Write kept rects (from other submeshes)
                    for (size_t i = 0; i < kept.size(); i++, writeIndex++) {
                        std::string prefix = "tilesRect[" + std::to_string(writeIndex) + "]";
                        multiCmd->addPropertyCmd<std::string>(project, sceneProject->id, entities[0], cpType,
                            prefix + ".name", kept[i].name);
                        multiCmd->addPropertyCmd<int>(project, sceneProject->id, entities[0], cpType,
                            prefix + ".submeshId", kept[i].submeshId);
                        multiCmd->addPropertyCmd<Vector4>(project, sceneProject->id, entities[0], cpType,
                            prefix + ".rect", kept[i].rect);
                    }

                    // Write new rects from slicer result
                    for (size_t i = 0; i < result.rects.size(); i++, writeIndex++) {
                        std::string prefix = "tilesRect[" + std::to_string(writeIndex) + "]";
                        multiCmd->addPropertyCmd<std::string>(project, sceneProject->id, entities[0], cpType,
                            prefix + ".name", result.rects[i].name);
                        multiCmd->addPropertyCmd<int>(project, sceneProject->id, entities[0], cpType,
                            prefix + ".submeshId", result.submeshId);
                        multiCmd->addPropertyCmd<Vector4>(project, sceneProject->id, entities[0], cpType,
                            prefix + ".rect", Vector4(result.rects[i].rect.getX(), result.rects[i].rect.getY(),
                                result.rects[i].rect.getWidth(), result.rects[i].rect.getHeight()));
                    }

                    // Clear leftover slots beyond new total
                    for (unsigned int i = newTotal; i < tilemap.numTilesRect; i++) {
                        std::string prefix = "tilesRect[" + std::to_string(i) + "]";
                        multiCmd->addPropertyCmd<std::string>(project, sceneProject->id, entities[0], cpType,
                            prefix + ".name", std::string(""));
                        multiCmd->addPropertyCmd<int>(project, sceneProject->id, entities[0], cpType,
                            prefix + ".submeshId", -1);
                        multiCmd->addPropertyCmd<Vector4>(project, sceneProject->id, entities[0], cpType,
                            prefix + ".rect", Vector4(0, 0, 0, 0));
                    }

                    // Update numTilesRect
                    multiCmd->addPropertyCmd<unsigned int>(project, sceneProject->id, entities[0], cpType,
                        "numTilesRect", newTotal);

                    multiCmd->setNoMerge();
                    CommandHandle::get(project->getSelectedSceneId())->addCommand(multiCmd);
                }
            );
        }

        ImGui::TextDisabled(ICON_FA_GRIP_VERTICAL " Drag rect preview to Scene to place tile");

        beginTable(cpType, getLabelSize("Tile Rects"), "tilemap_rects_header");
        propertyHeader("Tile Rects", -1, false, false);
        ImGui::Text("%d", activeTileRectCount);
        float tileRectsArrowWidth = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
        if (drawSummaryAddButton(ICON_FA_PLUS " Add Tile Rect##tile_rects_add", tileRectsArrowWidth,
                tilemap.tilesRect.validIndex((int)tilemap.numTilesRect), "A Tilemap holds at most 65,536 tile rects")) {
            int freeSlot = (int)tilemap.numTilesRect;
            if (tilemap.tilesRect.validIndex(freeSlot)) {
                editor::MultiPropertyCmd* multiCmd = new editor::MultiPropertyCmd();
                std::string prefix = "tilesRect[" + std::to_string(freeSlot) + "]";
                multiCmd->addPropertyCmd<std::string>(project, sceneProject->id, entities[0], cpType,
                    prefix + ".name", "rect_" + std::to_string(freeSlot));
                multiCmd->addPropertyCmd<int>(project, sceneProject->id, entities[0], cpType,
                    prefix + ".submeshId", 0);
                multiCmd->addPropertyCmd<unsigned int>(project, sceneProject->id, entities[0], cpType,
                    "numTilesRect", (unsigned int)(freeSlot + 1));
                multiCmd->setNoMerge();
                CommandHandle::get(project->getSelectedSceneId())->addCommand(multiCmd);
            }
        }
        ImGui::SameLine();
        if (ImGui::ArrowButton("##toggle_all_rects", tilemapRectsExpanded ? ImGuiDir_Up : ImGuiDir_Down)) {
            tilemapRectsExpanded = !tilemapRectsExpanded;
        }
        endTable();

        if (tilemapRectsExpanded) {
            // Draw each tile rect
            RowSettings settingsRect;
            settingsRect.stepSize = 1.0f;
            settingsRect.format = "%.0f";
            settingsRect.showColors = false;

            for (unsigned int i = 0; i < tilemap.numTilesRect; i++) {
                ImGui::PushID(i);

                std::string label = "[" + std::to_string(i) + "] " + tilemap.tilesRect[i].name;
                std::string groupStr = "tilerect_" + std::to_string(i);
                std::string prefix = "tilesRect[" + std::to_string(i) + "]";

                separatorText(label.c_str());

                beginTable(cpType, getLabelSize("Name"), groupStr);

                propertyHeader("Rect", -1, false, false);
                {
                    float previewSize = ImGui::GetFrameHeight() * 2.2f;
                    float clearButtonFramePadding = ImGui::GetStyle().FramePadding.x / 4.0f;
                    float clearButtonWidth = ImGui::CalcTextSize(ICON_FA_TRASH_CAN).x;
                    ImVec2 deleteButtonSize = ImVec2(clearButtonWidth + clearButtonFramePadding * 2, 0);
                    ImVec2 arrowButtonSize = ImGui::CalcItemSize(ImVec2(0, 0), ImGui::GetFrameHeight(), ImGui::GetFrameHeight());

                    int submeshId = tilemap.tilesRect[i].submeshId;
                    Texture* rectTex = nullptr;
                    if (meshComp && submeshId >= 0 && (unsigned int)submeshId < meshComp->numSubmeshes) {
                        rectTex = &meshComp->submeshes[submeshId].material.baseColorTexture;
                        if (rectTex->empty()) rectTex = nullptr;
                    }

                    bool hasFramePreview = rectTex && tilemap.tilesRect[i].rect.getWidth() > 0.0f && tilemap.tilesRect[i].rect.getHeight() > 0.0f;

                    float trailingWidth = arrowButtonSize.x
                            + ImGui::GetStyle().ItemSpacing.x + arrowButtonSize.x
                            + ImGui::GetStyle().ItemSpacing.x + deleteButtonSize.x;
                    if (hasFramePreview) {
                        trailingWidth += previewSize + ImGui::GetStyle().ItemSpacing.x;
                    }

                    float targetX = ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - trailingWidth);
                    ImGui::SetCursorPosX(targetX);

                    if (hasFramePreview) {
                        drawSpriteFramePreview(rectTex, tilemap.tilesRect[i].rect, ImVec2(previewSize, previewSize), "##rect_preview");
                        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                            TileRectPayload payload{(uint32_t)sceneProject->id, entities[0], (int)i};
                            ImGui::SetDragDropPayload("tile_rect", &payload, sizeof(payload));
                            drawSpriteFramePreview(rectTex, tilemap.tilesRect[i].rect, Theme::dpi(ImVec2(48.0f, 48.0f)), "##rect_drag_preview");
                            ImGui::EndDragDropSource();
                        } else if (ImGui::IsItemHovered()) {
                            ImGui::BeginTooltip();
                            ImGui::Text("%s", label.c_str());

                            float tooltipMaxSize = Theme::dpi(200.0f);
                            float scale = std::min(tooltipMaxSize / std::max(1.0f, tilemap.tilesRect[i].rect.getWidth()),
                                                   tooltipMaxSize / std::max(1.0f, tilemap.tilesRect[i].rect.getHeight()));
                            scale = std::min(scale, 1.0f);
                            ImVec2 tooltipSize(std::max(Theme::dpi(32.0f), tilemap.tilesRect[i].rect.getWidth() * scale),
                                               std::max(Theme::dpi(32.0f), tilemap.tilesRect[i].rect.getHeight() * scale));

                            drawSpriteFramePreview(rectTex, tilemap.tilesRect[i].rect, tooltipSize, "##rect_preview_tooltip");
                            ImGui::EndTooltip();
                        }
                        ImGui::SameLine();
                    }

                    if (ImGui::ArrowButton("##toggle_rect", tilemapRectsButtonGroups[groupStr] ? ImGuiDir_Up : ImGuiDir_Down)) {
                        tilemapRectsButtonGroups[groupStr] = !tilemapRectsButtonGroups[groupStr];
                    }
                    ImGui::SameLine();

                    {
                    ImVec2 iconSize = ImGui::CalcTextSize(ICON_FA_SQUARE_PLUS);
                    ImVec2 centerPad((arrowButtonSize.x - iconSize.x) * 0.5f, (arrowButtonSize.y - iconSize.y) * 0.5f);
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, centerPad);
                    }
                    ImGui::BeginDisabled(tilemap.numTiles >= MAX_TILEMAP_RENDERED_TILES);
                    const bool addTile = ImGui::Button(ICON_FA_SQUARE_PLUS "##add_tile_from_rect");
                    ImGui::EndDisabled();
                    if (tilemap.numTiles >= MAX_TILEMAP_RENDERED_TILES && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                        ImGui::SetTooltip("A Tilemap draws at most %d tiles", MAX_TILEMAP_RENDERED_TILES);
                    }
                    if (addTile) {
                        int freeSlot = (int)tilemap.numTiles;
                        if (freeSlot < MAX_TILEMAP_RENDERED_TILES) {
                            editor::MultiPropertyCmd* multiCmd = new editor::MultiPropertyCmd();
                            std::string tilePrefix = "tiles[" + std::to_string(freeSlot) + "]";
                            multiCmd->addPropertyCmd<std::string>(project, sceneProject->id, entities[0], cpType,
                                tilePrefix + ".name", tilemap.tilesRect[i].name);
                            multiCmd->addPropertyCmd<int>(project, sceneProject->id, entities[0], cpType,
                                tilePrefix + ".rectId", (int)i);
                            multiCmd->addPropertyCmd<float>(project, sceneProject->id, entities[0], cpType,
                                tilePrefix + ".width", tilemap.tilesRect[i].rect.getWidth());
                            multiCmd->addPropertyCmd<float>(project, sceneProject->id, entities[0], cpType,
                                tilePrefix + ".height", tilemap.tilesRect[i].rect.getHeight());
                            multiCmd->addPropertyCmd<unsigned int>(project, sceneProject->id, entities[0], cpType,
                                "numTiles", (unsigned int)(freeSlot + 1));
                            multiCmd->setNoMerge();
                            CommandHandle::get(project->getSelectedSceneId())->addCommand(multiCmd);
                        }
                    }
                    ImGui::PopStyleVar();
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("Create tile from this rect");
                    }
                    ImGui::SameLine();

                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(clearButtonFramePadding, ImGui::GetStyle().FramePadding.y));
                    if (ImGui::Button(ICON_FA_TRASH_CAN "##delete_rect", deleteButtonSize)) {
                        editor::MultiPropertyCmd* multiCmd = new editor::MultiPropertyCmd();
                        // Shift subsequent rects down
                        for (unsigned int j = i; j < tilemap.numTilesRect - 1; j++) {
                            std::string dstPrefix = "tilesRect[" + std::to_string(j) + "]";
                            multiCmd->addPropertyCmd<std::string>(project, sceneProject->id, entities[0], cpType,
                                dstPrefix + ".name", tilemap.tilesRect[j + 1].name);
                            multiCmd->addPropertyCmd<int>(project, sceneProject->id, entities[0], cpType,
                                dstPrefix + ".submeshId", tilemap.tilesRect[j + 1].submeshId);
                            multiCmd->addPropertyCmd<Vector4>(project, sceneProject->id, entities[0], cpType,
                                dstPrefix + ".rect", Vector4(tilemap.tilesRect[j + 1].rect.getX(), tilemap.tilesRect[j + 1].rect.getY(),
                                    tilemap.tilesRect[j + 1].rect.getWidth(), tilemap.tilesRect[j + 1].rect.getHeight()));
                        }
                        // Clear last slot
                        unsigned int lastIdx = tilemap.numTilesRect - 1;
                        std::string lastPrefix = "tilesRect[" + std::to_string(lastIdx) + "]";
                        multiCmd->addPropertyCmd<std::string>(project, sceneProject->id, entities[0], cpType,
                            lastPrefix + ".name", std::string(""));
                        multiCmd->addPropertyCmd<int>(project, sceneProject->id, entities[0], cpType,
                            lastPrefix + ".submeshId", -1);
                        multiCmd->addPropertyCmd<Vector4>(project, sceneProject->id, entities[0], cpType,
                            lastPrefix + ".rect", Vector4(0, 0, 0, 0));
                        for (unsigned int j = 0; j < tilemap.numTiles; j++) {
                            int rectId = tilemap.tiles[j].rectId;
                            if (rectId == (int)i) {
                                rectId = -1;
                            } else if (rectId > (int)i) {
                                rectId--;
                            }

                            if (rectId != tilemap.tiles[j].rectId) {
                                multiCmd->addPropertyCmd<int>(project, sceneProject->id, entities[0], cpType,
                                    "tiles[" + std::to_string(j) + "].rectId", rectId);
                            }
                        }
                        multiCmd->addPropertyCmd<unsigned int>(project, sceneProject->id, entities[0], cpType,
                            "numTilesRect", (unsigned int)(tilemap.numTilesRect - 1));
                        multiCmd->setNoMerge();
                        CommandHandle::get(project->getSelectedSceneId())->addCommand(multiCmd);
                        endTable();
                        ImGui::PopStyleVar();
                        ImGui::PopStyleColor(2);
                        ImGui::PopID();
                        break;
                    }
                    ImGui::PopStyleVar();
                    ImGui::PopStyleColor(2);
                }

                if (tilemapRectsButtonGroups[groupStr]) {
                    propertyRow(RowPropertyType::String, cpType, prefix + ".name", "Name", sceneProject, entities);
                    propertyRow(RowPropertyType::Vector4, cpType, prefix + ".rect", "Rect", sceneProject, entities, settingsRect);

                    // Submesh selector combo
                    {
                        unsigned int numSubmeshes = meshComp ? meshComp->numSubmeshes : 1;
                        int currentSubmeshId = tilemap.tilesRect[i].submeshId;

                        propertyHeader("Submesh");
                        ImGui::SetNextItemWidth(-1);

                        std::string comboLabel = "##submeshId_" + std::to_string(i);
                        std::string previewStr = (currentSubmeshId >= 0 && (unsigned int)currentSubmeshId < numSubmeshes)
                            ? "Submesh " + std::to_string(currentSubmeshId)
                            : "None";

                        if (ImGui::BeginCombo(comboLabel.c_str(), previewStr.c_str())) {
                            for (unsigned int s = 0; s < numSubmeshes; s++) {
                                bool isSelected = ((int)s == currentSubmeshId);
                                std::string itemLabel = "Submesh " + std::to_string(s);
                                if (ImGui::Selectable(itemLabel.c_str(), isSelected)) {
                                    if ((int)s != currentSubmeshId) {
                                        editor::PropertyCmd<int>* propCmd = new editor::PropertyCmd<int>(
                                            project, sceneProject->id, entities[0], cpType,
                                            prefix + ".submeshId", (int)s);
                                        propCmd->setNoMerge();
                                        CommandHandle::get(project->getSelectedSceneId())->addCommand(propCmd);
                                    }
                                }
                                if (isSelected) ImGui::SetItemDefaultFocus();
                            }
                            ImGui::EndCombo();
                        }
                    }
                }

                endTable();
                ImGui::PopID();
            }
        }

        // --- Tiles Section ---
        separatorText("Tiles");

        int activeTileCount = (int)tilemap.numTiles;

        beginTable(cpType, getLabelSize("Tiles"), "tilemap_tiles_header");
        propertyHeader("Tiles", -1, false, false);
        ImGui::Text("%d", activeTileCount);
        float tilesArrowWidth = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
        if (drawSummaryAddButton(ICON_FA_PLUS " Add Tile##tilemap_tiles_add", tilesArrowWidth,
                tilemap.numTiles < MAX_TILEMAP_RENDERED_TILES, "A Tilemap draws at most 16,383 tiles")) {
            int freeSlot = (int)tilemap.numTiles;
            if (freeSlot < MAX_TILEMAP_RENDERED_TILES) {
                float defaultWidth = 100.0f;
                float defaultHeight = 100.0f;
                if (tilemap.numTilesRect > 0 && tilemap.tilesRect[0].rect.getWidth() > 0.0f && tilemap.tilesRect[0].rect.getHeight() > 0.0f) {
                    defaultWidth = tilemap.tilesRect[0].rect.getWidth();
                    defaultHeight = tilemap.tilesRect[0].rect.getHeight();
                }
                editor::MultiPropertyCmd* multiCmd = new editor::MultiPropertyCmd();
                std::string prefix = "tiles[" + std::to_string(freeSlot) + "]";
                multiCmd->addPropertyCmd<std::string>(project, sceneProject->id, entities[0], cpType,
                    prefix + ".name", "tile_" + std::to_string(freeSlot));
                multiCmd->addPropertyCmd<float>(project, sceneProject->id, entities[0], cpType,
                    prefix + ".width", defaultWidth);
                multiCmd->addPropertyCmd<float>(project, sceneProject->id, entities[0], cpType,
                    prefix + ".height", defaultHeight);
                multiCmd->addPropertyCmd<unsigned int>(project, sceneProject->id, entities[0], cpType,
                    "numTiles", (unsigned int)(freeSlot + 1));
                multiCmd->setNoMerge();
                CommandHandle::get(project->getSelectedSceneId())->addCommand(multiCmd);
            }
        }
        ImGui::SameLine();
        if (ImGui::ArrowButton("##toggle_all_tiles", tilemapTilesExpanded ? ImGuiDir_Up : ImGuiDir_Down)) {
            tilemapTilesExpanded = !tilemapTilesExpanded;
        }
        endTable();

        if (tilemapTilesExpanded) {
            RowSettings settingsTileFloat;
            settingsTileFloat.stepSize = 1.0f;

            for (unsigned int i = 0; i < tilemap.numTiles; i++) {
                ImGui::PushID(1000 + i);

                std::string label = "[" + std::to_string(i) + "] " + tilemap.tiles[i].name;
                std::string groupStr = "tile_" + std::to_string(i);
                std::string prefix = "tiles[" + std::to_string(i) + "]";

                bool isTileSelected = sceneProject->sceneRender &&
                    sceneProject->sceneRender->getSelectedTileIndex() == (int)i &&
                    sceneProject->sceneRender->getSelectedTileEntity() == entities[0];

                // sub-selected in the scene viewport: same marking as occluder points
                if (isTileSelected) {
                    ImGui::PushStyleColor(ImGuiCol_Text, Theme::Colors::SubSelectionText);
                    separatorText((std::string(ICON_FA_CARET_RIGHT) + " " + label).c_str());
                    ImGui::PopStyleColor();
                } else {
                    separatorText(label.c_str());
                }
                if (lastHeaderRowClicked()) {
                    syncSubSelection(sceneProject, entities[0], (int)i, -1);
                }

                beginTable(cpType, getLabelSize("Position"), groupStr);

                propertyHeader("Tile", -1, false, false);
                {
                    float previewSize = ImGui::GetFrameHeight() * 2.2f;
                    float clearButtonFramePadding = ImGui::GetStyle().FramePadding.x / 4.0f;
                    float clearButtonWidth = ImGui::CalcTextSize(ICON_FA_TRASH_CAN).x;
                    ImVec2 deleteButtonSize = ImVec2(clearButtonWidth + clearButtonFramePadding * 2, 0);
                    ImVec2 arrowButtonSize = ImGui::CalcItemSize(ImVec2(0, 0), ImGui::GetFrameHeight(), ImGui::GetFrameHeight());

                    Texture* tileTex = nullptr;
                    Rect tileRect;
                    if (tilemap.tiles[i].rectId >= 0 && tilemap.tiles[i].rectId < (int)tilemap.numTilesRect) {
                        const auto& rectData = tilemap.tilesRect[tilemap.tiles[i].rectId];
                        tileRect = rectData.rect;
                        if (meshComp && rectData.submeshId >= 0 && (unsigned int)rectData.submeshId < meshComp->numSubmeshes) {
                            tileTex = &meshComp->submeshes[rectData.submeshId].material.baseColorTexture;
                            if (tileTex->empty()) tileTex = nullptr;
                        }
                    }

                    bool hasFramePreview = tileTex && tileRect.getWidth() > 0.0f && tileRect.getHeight() > 0.0f;

                    float trailingWidth = arrowButtonSize.x
                            + ImGui::GetStyle().ItemSpacing.x + deleteButtonSize.x;
                    if (hasFramePreview) {
                        trailingWidth += previewSize + ImGui::GetStyle().ItemSpacing.x;
                    }

                    float targetX = ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - trailingWidth);
                    ImGui::SetCursorPosX(targetX);

                    if (hasFramePreview) {
                        drawSpriteFramePreview(tileTex, tileRect, ImVec2(previewSize, previewSize), "##tile_preview");
                        if (ImGui::IsItemHovered()) {
                            ImGui::BeginTooltip();
                            ImGui::Text("%s", label.c_str());

                            float tooltipMaxSize = Theme::dpi(200.0f);
                            float scale = std::min(tooltipMaxSize / std::max(1.0f, tileRect.getWidth()),
                                                   tooltipMaxSize / std::max(1.0f, tileRect.getHeight()));
                            scale = std::min(scale, 1.0f);
                            ImVec2 tooltipSize(std::max(Theme::dpi(32.0f), tileRect.getWidth() * scale),
                                               std::max(Theme::dpi(32.0f), tileRect.getHeight() * scale));

                            drawSpriteFramePreview(tileTex, tileRect, tooltipSize, "##tile_preview_tooltip");
                            ImGui::EndTooltip();
                        }
                        ImGui::SameLine();
                    }

                    if (ImGui::ArrowButton("##toggle_tile", tilemapTilesButtonGroups[groupStr] ? ImGuiDir_Up : ImGuiDir_Down)) {
                        tilemapTilesButtonGroups[groupStr] = !tilemapTilesButtonGroups[groupStr];
                    }
                    ImGui::SameLine();

                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(clearButtonFramePadding, ImGui::GetStyle().FramePadding.y));
                    if (ImGui::Button(ICON_FA_TRASH_CAN, deleteButtonSize)) {
                        Command* deleteCmd = ProjectUtils::buildDeleteTileCmd(project, sceneProject->id, entities[0], i);
                        if (deleteCmd) {
                            CommandHandle::get(project->getSelectedSceneId())->addCommand(deleteCmd);
                        }
                        endTable();
                        ImGui::PopStyleVar();
                        ImGui::PopStyleColor(2);
                        ImGui::PopID();
                        break;
                    }
                    ImGui::PopStyleVar();
                    ImGui::PopStyleColor(2);
                }

                if (tilemapTilesButtonGroups[groupStr]) {
                    propertyRow(RowPropertyType::String, cpType, prefix + ".name", "Name", sceneProject, entities);
                    propertyRow(RowPropertyType::Int, cpType, prefix + ".rectId", "Rect ID", sceneProject, entities, settingsInt);
                    propertyRow(RowPropertyType::Vector2, cpType, prefix + ".position", "Position", sceneProject, entities, settingsTileFloat);
                    propertyRow(RowPropertyType::Float, cpType, prefix + ".width", "Width", sceneProject, entities, settingsTileFloat);
                    propertyRow(RowPropertyType::Float, cpType, prefix + ".height", "Height", sceneProject, entities, settingsTileFloat);
                }

                endTable();
                ImGui::PopID();
            }
        }
    }
}

// T3 R40: Quality, its features, the cost strip and what they took from the base material
void editor::InspectorWindow::drawTerrainQualitySection(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities){
    TerrainComponent& terrain = sceneProject->scene->getComponent<TerrainComponent>(entities[0]);
    const terraincore::TerrainQuality tier = mcp::terrainEffectiveTier(terrain).quality;

    separatorText("Quality");
    RowSettings qualitySettings;
    qualitySettings.enumEntries = enumEntries(reflect::enums::kTerrainQualitySetting);
    static std::string autoLabel;
    autoLabel = std::string("Auto (Project: ") + terraincore::terrainQualityName(terraincore::TerrainQualitySettings::getPlatformTier(static_cast<int>(Engine::getPlatform()))) + ")";
    if (!qualitySettings.enumEntries->empty()){
        qualitySettings.enumEntries->front().name = autoLabel.c_str();
    }
    RowSettings shadowSettings;
    shadowSettings.enumEntries = enumEntries(reflect::enums::kTerrainOffscreenShadows);
    RowSettings macroSettings;
    macroSettings.enumEntries = enumEntries(reflect::enums::kTerrainMacroMode);

    const auto greyed = [&](const char* feature){
        const std::string reason = terrainFeatureGreyReason(feature, tier);
        if (!reason.empty()){
            ImGui::TextDisabled("%s", reason.c_str());
        }
        return !reason.empty();
    };

    beginTable(cpType, getLabelSize("Limit Layers Per Pixel"), "terrain_quality");
    propertyRow(RowPropertyType::Enum, cpType, "quality", "Quality", sceneProject, entities, qualitySettings);
    propertyRow(RowPropertyType::Bool, cpType, "limitLayersPerPixel", "Limit Layers Per Pixel", sceneProject, entities);
    propertyRow(RowPropertyType::Enum, cpType, "offscreenShadows", "Off-screen Shadows", sceneProject, entities, shadowSettings);
    propertyRow(RowPropertyType::Enum, cpType, "macroMode", "Macro Variation", sceneProject, entities, macroSettings);
    if (terrain.macroMode != TerrainMacroMode::OFF){
        propertyRow(RowPropertyType::Float_0_1, cpType, "macroStrength", "Strength", sceneProject, entities);
    }
    if (terrain.macroMode == TerrainMacroMode::NOISE){
        propertyRow(RowPropertyType::FloatPositive, cpType, "macroScale", "Scale", sceneProject, entities);
        propertyRow(RowPropertyType::Float_0_1, cpType, "macroSlopeFade", "Slope Fade", sceneProject, entities);
        propertyRow(RowPropertyType::Vector3, cpType, "macroTintA", "Tint A", sceneProject, entities);
        propertyRow(RowPropertyType::Vector3, cpType, "macroTintB", "Tint B", sceneProject, entities);
    }
    propertyRow(RowPropertyType::Bool, cpType, "resampleEnabled", "Distance Resampling", sceneProject, entities);
    if (terrain.resampleEnabled){
        propertyRow(RowPropertyType::FloatPositive, cpType, "resampleNear", "Near", sceneProject, entities);
        propertyRow(RowPropertyType::FloatPositive, cpType, "resampleFar", "Far", sceneProject, entities);
        propertyRow(RowPropertyType::Float_0_1, cpType, "resampleReduction", "Reduction", sceneProject, entities);
    }
    propertyRow(RowPropertyType::Float_0_1, cpType, "heightBlendSharpness", "Height Blend Sharpness", sceneProject, entities);
    propertyRow(RowPropertyType::Bool, cpType, "macroNormal", "Macro Normal Map", sceneProject, entities);
    endTable();

    if (terrain.limitLayersPerPixel) greyed("limit");
    if (terrain.resampleEnabled) greyed("resample");
    if (terrain.macroNormal) greyed("macroNormal");

    static int shownTier = -1;
    drawTerrainCostStrip(terrain, shownTier);
    if (MeshComponent* mesh = sceneProject->scene->findComponent<MeshComponent>(entities[0]); mesh && mesh->numSubmeshes > 0){
        for (const std::string& warning : terrainQualityWarnings(terrain, mesh->submeshes[0].material)){
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1.0f), "%s", warning.c_str());
        }
    }
}

void editor::InspectorWindow::drawCapsuleShadowCasterComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    Scene* scene = sceneProject->scene;
    CapsuleShadowCasterComponent& caster = scene->getComponent<CapsuleShadowCasterComponent>(entities[0]);

    RowSettings settingsCast;
    settingsCast.enumEntries = &entriesCapsuleCastShadows;
    settingsCast.help = "On: the meshes also cast their shadow-map shadows (their own Cast Shadows decides). Capsules Only: the meshes "
                        "leave the shadow maps, so a moving character keeps the static shadow cache valid.";

    beginTable(cpType, getLabelSize("Cast Shadows"));
    propertyRow(RowPropertyType::Enum, cpType, "castShadows", "Cast Shadows", sceneProject, entities, settingsCast);
    endTable();

    if (!scene->isCapsuleShadowsEnabled()){
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("The scene's Capsule Shadows are off (Inspector with nothing selected > Shadows): these capsules cast nothing.");
        ImGui::PopStyleColor();
    }

    if (entities.size() != 1)
        return;
    Entity entity = entities[0];
    const int maxCapsules = CapsuleShadowCasterComponent::MAX_CAPSULES;

    auto setCapsules = [&](const std::vector<CapsuleShadowShape>& capsules){
        auto* capsulesCmd = new PropertyCmd<std::vector<CapsuleShadowShape>>(project, sceneProject->id, entity, cpType, "capsules", capsules);
        capsulesCmd->setNoMerge();
        CommandHandle::get(sceneProject->id)->addCommand(capsulesCmd);
    };

    separatorText("Capsules");

    // the capsule whose handle is sub-selected in the Scene view
    int selectedCapsule = -1;
    if (sceneProject->sceneRender && sceneProject->sceneRender->getSelectedCapsuleHandleEntity() == entity &&
        sceneProject->sceneRender->getSelectedCapsuleHandleIndex() >= 0){
        selectedCapsule = sceneProject->sceneRender->getSelectedCapsuleHandleIndex() / SceneRender::CAPSULE_HANDLES;
    }

    RowSettings settingsBone;
    settingsBone.help = "The name of the bone (a GameObject under this one) the capsule follows. Empty: this GameObject.";
    RowSettings settingsSize;
    settingsSize.stepSize = 0.01f;
    settingsSize.format = "%.3f";
    RowSettings settingsRadius = settingsSize;
    settingsRadius.help = "Metres, scaled by the bone's scale.";
    RowSettings settingsLength = settingsSize;
    settingsLength.help = "Metres between the centres of the two caps, scaled by the bone's scale.";
    RowSettings settingsOffset = settingsSize;
    settingsOffset.help = "The capsule's centre in the bone's space.";
    RowSettings settingsDirection;
    settingsDirection.enumEntries = &entriesCapsuleDirection;
    settingsDirection.help = "The bone axis the capsule lies along.";

    for (size_t i = 0; i < caster.capsules.size(); i++){
        ImGui::PushID((int)i);
        const std::string prefix = "capsules[" + std::to_string(i) + "]";
        const std::string title = (selectedCapsule == (int)i ? std::string(ICON_FA_CARET_RIGHT " ") : std::string()) +
                                  "Capsule " + std::to_string(i + 1) +
                                  (caster.capsules[i].bone.empty() ? std::string() : " (" + caster.capsules[i].bone + ")");

        if (selectedCapsule == (int)i)
            ImGui::PushStyleColor(ImGuiCol_Text, Theme::Colors::SubSelectionText);
        ImGui::SeparatorText(title.c_str());
        if (selectedCapsule == (int)i)
            ImGui::PopStyleColor();

        const ImGuiStyle& style = ImGui::GetStyle();
        const float iconWidth = ImGui::GetFrameHeight();
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - iconWidth));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, style.Colors[ImGuiCol_TextDisabled]);
        const bool remove = ImGui::Button(ICON_FA_TRASH_CAN "##capsule_remove", ImVec2(iconWidth, 0));
        ImGui::PopStyleColor(2);
        ImGui::SetItemTooltip("Remove capsule");
        if (remove){
            std::vector<CapsuleShadowShape> capsules = caster.capsules;
            capsules.erase(capsules.begin() + (std::ptrdiff_t)i);
            if (sceneProject->sceneRender && selectedCapsule >= (int)i)
                sceneProject->sceneRender->clearCapsuleHandleSelection();
            setCapsules(capsules);
            ImGui::PopID();
            break;
        }

        beginTable(cpType, getLabelSize("Direction"), "capsule_shape");
        propertyRow(RowPropertyType::String, cpType, prefix + ".bone", "Bone", sceneProject, entities, settingsBone);
        propertyRow(RowPropertyType::FloatPositive, cpType, prefix + ".radius", "Radius", sceneProject, entities, settingsRadius);
        propertyRow(RowPropertyType::FloatPositive, cpType, prefix + ".length", "Length", sceneProject, entities, settingsLength);
        propertyRow(RowPropertyType::Vector3, cpType, prefix + ".offset", "Offset", sceneProject, entities, settingsOffset);
        propertyRow(RowPropertyType::Enum, cpType, prefix + ".direction", "Direction", sceneProject, entities, settingsDirection);
        endTable();
        ImGui::PopID();
    }

    const float buttonWidth = std::max(0.0f, (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
    ImGui::BeginDisabled((int)caster.capsules.size() >= maxCapsules);
    if (ImGui::Button(ICON_FA_PLUS " Add Capsule##capsuleshadowcaster", ImVec2(buttonWidth, 0))){
        std::vector<CapsuleShadowShape> capsules = caster.capsules;
        capsules.push_back(CapsuleShadowShape());
        setCapsules(capsules);
    }
    ImGui::EndDisabled();
    if ((int)caster.capsules.size() >= maxCapsules)
        ImGui::SetItemTooltip("A caster has at most %d capsules.", maxCapsules);
    ImGui::SameLine();

    // Fit To Skeleton: the capsules of the humanoid bones under this GameObject, in world space
    // (the fit reads the rest pose from the bones' current transforms)
    if (ImGui::Button(ICON_FA_PERSON " Fit To Skeleton##capsuleshadowcaster", ImVec2(buttonWidth, 0))){
        std::vector<CapsuleShadows::Bone> bones;
        auto transforms = scene->getComponentArray<Transform>();
        if (scene->findComponent<Transform>(entity)){
            // the GameObject's branch is contiguous in the Transforms, parents before children
            const size_t first = transforms->getIndex(entity);
            const size_t last = scene->findBranchLastIndex(entity);
            std::map<Entity, int> indexOf;
            for (size_t t = first; t <= last && t < transforms->size(); t++){
                const Entity bone = transforms->getEntity(t);
                const Transform& transform = transforms->getComponentFromIndex(t);
                CapsuleShadows::Bone entry;
                entry.name = scene->getEntityName(bone);
                auto parent = indexOf.find(transform.parent);
                entry.parent = (t == first || parent == indexOf.end()) ? -1 : parent->second;
                entry.position = transform.worldPosition;
                entry.rotation = transform.worldRotation;
                entry.scale = transform.worldScale;
                indexOf[bone] = (int)bones.size();
                bones.push_back(entry);
            }
        }
        std::vector<CapsuleShadowShape> capsules;
        std::string error;
        if (CapsuleShadows::fitToSkeleton(bones, capsules, &error)){
            capsuleFitError.clear();
            capsuleFitErrorEntity = NULL_ENTITY;
            if (sceneProject->sceneRender)
                sceneProject->sceneRender->clearCapsuleHandleSelection();
            setCapsules(capsules);
        }else{
            capsuleFitError = "Fit To Skeleton: " + error + ".";
            capsuleFitErrorEntity = entity;
        }
    }
    ImGui::SetItemTooltip("Replaces the capsules with eight on the humanoid bones under this GameObject (head, spine, legs and feet), "
                          "sized by the body's height.");

    if (capsuleFitErrorEntity == entity && !capsuleFitError.empty()){
        ImGui::PushStyleColor(ImGuiCol_Text, Theme::Colors::ErrorText);
        ImGui::TextWrapped("%s", capsuleFitError.c_str());
        ImGui::PopStyleColor();
    }
}

bool editor::InspectorWindow::beginFoldout(const char* label){
    const bool open = ImGui::TreeNodeEx(label, ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth);
    if (open && layoutRecording){
        layoutGroups.emplace_back(label);
    }
    return open;
}

void editor::InspectorWindow::endFoldout(){
    ImGui::TreePop();
    if (layoutRecording && !layoutGroups.empty()){
        layoutGroups.pop_back();
    }
}

void editor::InspectorWindow::separatorText(const char* label){
    ImGui::SeparatorText(label);
    if (layoutRecording){
        if (layoutGroups.empty()){
            layoutGroups.emplace_back(label);
        }else{
            layoutGroups.back() = label;
        }
    }
}

void editor::InspectorWindow::beginLayoutComponent(ComponentType cpType){
    layoutRecording = true;
    layoutComponent = cpType;
    layoutGroups.clear();
}

void editor::InspectorWindow::endLayoutComponent(){
    layoutRecording = false;
    layoutGroups.clear();
}

const editor::InspectorLayout& editor::InspectorWindow::getLastLayout() const{
    return layoutLast;
}

const char* editor::InspectorWindow::rowPropertyTypeName(RowPropertyType type){
    switch (type){
        case RowPropertyType::Label: return "Label";
        case RowPropertyType::Bool: return "Bool";
        case RowPropertyType::String: return "String";
        case RowPropertyType::MultilineString: return "MultilineString";
        case RowPropertyType::Float: return "Float";
        case RowPropertyType::Double: return "Double";
        case RowPropertyType::FloatPositive: return "FloatPositive";
        case RowPropertyType::DoublePositive: return "DoublePositive";
        case RowPropertyType::Float_0_1: return "Float_0_1";
        case RowPropertyType::Vector2: return "Vector2";
        case RowPropertyType::Vector3: return "Vector3";
        case RowPropertyType::Vector4: return "Vector4";
        case RowPropertyType::Quat: return "Quat";
        case RowPropertyType::Color3L: return "Color3L";
        case RowPropertyType::Color4L: return "Color4L";
        case RowPropertyType::Int: return "Int";
        case RowPropertyType::UInt: return "UInt";
        case RowPropertyType::Material: return "Material";
        case RowPropertyType::Texture: return "Texture";
        case RowPropertyType::TextureCube: return "TextureCube";
        case RowPropertyType::HalfCone: return "HalfCone";
        case RowPropertyType::UIntSlider: return "UIntSlider";
        case RowPropertyType::IntSlider: return "IntSlider";
        case RowPropertyType::Direction: return "Direction";
        case RowPropertyType::Enum: return "Enum";
        case RowPropertyType::StringSet: return "StringSet";
        case RowPropertyType::Ease: return "Ease";
        case RowPropertyType::Custom: return "Custom";
        case RowPropertyType::LocalEntity: return "LocalEntity";
        case RowPropertyType::ExternalEntity: return "ExternalEntity";
        case RowPropertyType::Font: return "Font";
        case RowPropertyType::Asset: return "Asset";
        case RowPropertyType::LayerMask: return "LayerMask";
        case RowPropertyType::Curve: return "Curve";
        case RowPropertyType::Gradient: return "Gradient";
    }
    return "Custom";
}

namespace {

    bool floatsDiffer(const float* a, const float* b, size_t lanes){
        for (size_t i = 0; i < lanes; i++){
            if (std::fabs(a[i] - b[i]) > 1e-4f){
                return true;
            }
        }
        return false;
    }

    // Two values of one property differ the way the Inspector shows a mixed value
    bool propertyValueDiffers(const editor::PropertyData& a, const editor::PropertyData& b){
        using editor::PropertyType;
        if (!a.ref || !b.ref || a.type != b.type){
            return a.type != b.type;
        }
        switch (a.type){
            case PropertyType::Bool: return *static_cast<bool*>(a.ref) != *static_cast<bool*>(b.ref);
            case PropertyType::Int:
            case PropertyType::UInt:
            case PropertyType::Enum: return editor::readPropertyInteger(a, a.ref) != editor::readPropertyInteger(b, b.ref);
            case PropertyType::Entity: return *static_cast<unsigned int*>(a.ref) != *static_cast<unsigned int*>(b.ref);
            case PropertyType::Float: return floatsDiffer(static_cast<float*>(a.ref), static_cast<float*>(b.ref), 1);
            case PropertyType::Double: return std::fabs(*static_cast<double*>(a.ref) - *static_cast<double*>(b.ref)) > 1e-4;
            case PropertyType::Vector2: return floatsDiffer(static_cast<float*>(a.ref), static_cast<float*>(b.ref), 2);
            case PropertyType::Vector3: return floatsDiffer(static_cast<float*>(a.ref), static_cast<float*>(b.ref), 3);
            case PropertyType::Vector4: return floatsDiffer(static_cast<float*>(a.ref), static_cast<float*>(b.ref), 4);
            case PropertyType::Quat: return floatsDiffer(&static_cast<Quaternion*>(a.ref)->w, &static_cast<Quaternion*>(b.ref)->w, 4);
            case PropertyType::String: return *static_cast<std::string*>(a.ref) != *static_cast<std::string*>(b.ref);
            case PropertyType::Asset: return static_cast<AssetRef*>(a.ref)->path != static_cast<AssetRef*>(b.ref)->path;
            case PropertyType::Shader: return static_cast<ShaderRef*>(a.ref)->path != static_cast<ShaderRef*>(b.ref)->path;
            case PropertyType::Curve: return *static_cast<Curve*>(a.ref) != *static_cast<Curve*>(b.ref);
            case PropertyType::Gradient: return *static_cast<Gradient*>(a.ref) != *static_cast<Gradient*>(b.ref);
            case PropertyType::Texture: return *static_cast<Texture*>(a.ref) != *static_cast<Texture*>(b.ref);
            case PropertyType::Font: return *static_cast<FontArray*>(a.ref) != *static_cast<FontArray*>(b.ref);
            case PropertyType::Ease: return *static_cast<Ease*>(a.ref) != *static_cast<Ease*>(b.ref);
            case PropertyType::Material: return *static_cast<Material*>(a.ref) != *static_cast<Material*>(b.ref);
            case PropertyType::EntityReference:
                return static_cast<EntityReference*>(a.ref)->entity != static_cast<EntityReference*>(b.ref)->entity ||
                       static_cast<EntityReference*>(a.ref)->sceneId != static_cast<EntityReference*>(b.ref)->sceneId;
            case PropertyType::Custom: return false;
        }
        return false;
    }

}

bool editor::InspectorWindow::propertyValuesDiffer(SceneProject* sceneProject, ComponentType cpType, const std::string& id, const std::vector<Entity>& entities){
    if (!sceneProject || !sceneProject->scene || entities.size() < 2){
        return false;
    }
    // a field of the component's table: compared as the default Inspector compares (lane by lane,
    // arrays by length then elements); a property outside it (a script's) by its value
    if (const reflect::ComponentDesc* desc = reflect::find(cpType)){
        if (reflect::findField(*desc, id)){
            std::vector<void*> comps;
            for (Entity entity : entities){
                comps.push_back(desc->find(sceneProject->scene, entity));
            }
            return reflect::mixedValues(*desc, comps, id).any;
        }
    }
    const PropertyData first = Catalog::findProperty(sceneProject->scene, entities[0], cpType, id);
    for (size_t i = 1; i < entities.size(); i++){
        if (propertyValueDiffers(first, Catalog::findProperty(sceneProject->scene, entities[i], cpType, id))){
            return true;
        }
    }
    return false;
}

void editor::InspectorWindow::recordLayoutRow(RowPropertyType type, ComponentType cpType, const std::string& id, const std::string& label,
                                              SceneProject* sceneProject, const std::vector<Entity>& entities, bool visible){
    if (!layoutRecording){
        return;
    }
    InspectorLayoutRow row;
    row.component = cpType;
    row.path = id;
    row.label = label;
    row.kind = rowPropertyTypeName(type);
    row.group = layoutGroups.empty() ? std::string() : layoutGroups.back();
    row.mixed = propertyValuesDiffer(sceneProject, cpType, id, entities);
    row.readOnly = (ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;
    row.visible = visible;
    layoutDrawing.rows.push_back(std::move(row));
}

void editor::InspectorWindow::drawAtmosphereDiagnostics(SceneProject* sceneProject, Entity entity, bool volumeSetup, bool tableRow){
    // what the Game view (the frame's own view while playing) ran last: get_atmosphere_info's default
    AtmosphereDiagnosticsInput input;
    input.scene = sceneProject->scene;
    input.info = &sceneProject->scene->getSystem<RenderSystem>()->getAtmosphereInfo(sceneProject->playState == ScenePlayState::STOPPED ? GAME_VIEW_ID : 0);
    input.sceneViewFogDisabled = sceneProject->displaySettings.disableFog;
    input.camera = project->getGameCamera(sceneProject->id);
    const AtmosphereReport report = AtmosphereDiagnostics::run(input);
    for (const AtmosphereDiagnostic& diagnostic : report.diagnostics){
        const bool setup = diagnostic.code == "fog_missing" || diagnostic.code == "volumetric_needs_height" || diagnostic.code == "volumetric_quality_off";
        if (diagnostic.entity != entity && !(volumeSetup && setup))
            continue;
        if (tableRow){
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(1);
        }
        if (diagnostic.severity == AtmosphereSeverity::Info)
            ImGui::TextDisabled(ICON_FA_CIRCLE_INFO);
        else
            ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION);
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextWrapped("%s", diagnostic.message.c_str());
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", diagnostic.fix.c_str());
        ImGui::PopStyleColor();
        ImGui::EndGroup();
    }
}

void editor::InspectorWindow::drawFogComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    FogComponent& fog = sceneProject->scene->getComponent<FogComponent>(entities[0]);
    const bool height = fog.type == FogType::HEIGHT;
    // what the look rows show: the Fog's own fields under its profile's (docs/specs/S101-vapor.md R24)
    const std::shared_ptr<const FogProfileData> linked = FogProfileLibrary::getRef(fog.profile);
    const FogComponent shown = LinkFogProfileCmd::resolvedLook(fog, linked.get());

    RowSettings settingsFogType;
    settingsFogType.enumEntries = &entriesFogType;
    settingsFogType.help = "Linear, Exponential, Exponential Squared: fog by distance. Height: physically based fog, dense up to the Base Height and "
                           "thinning above it, lit by the sun, with an optional volumetric part.";

    RowSettings settingsFloat;
    settingsFloat.secondColSize = 6 * ImGui::GetFontSize();

    RowSettings settingsDensity = settingsFloat;
    settingsDensity.stepSize = 0.001f;
    settingsDensity.format = "%.4f";

    const float labelSize = getLabelSize("Directional Inscattering");

    // the Profile row, for every type (R23: it replaces the Presets menu)
    drawFogProfileRow(cpType, sceneProject, entities);
    beginFogLookRows(sceneProject, entities);

    beginTable(cpType, labelSize);
    propertyRow(RowPropertyType::Enum, cpType, "type", "Type", sceneProject, entities, settingsFogType);
    if (!height){
        fogLookRow(FogField::Color, RowPropertyType::Color3L, "Color", sceneProject, entities);
        if (fog.type == FogType::LINEAR) {
            fogLookRow(FogField::LinearStart, RowPropertyType::Float, "Linear Start", sceneProject, entities, settingsFloat);
            fogLookRow(FogField::LinearEnd, RowPropertyType::Float, "Linear End", sceneProject, entities, settingsFloat);
        } else {
            fogLookRow(FogField::Density, RowPropertyType::Float, "Density", sceneProject, entities, settingsDensity);
        }
        // the volumetric fog is a part of the height fog
        ImGui::BeginDisabled();
        RowSettings settingsVolumetric;
        settingsVolumetric.help = "Volumetric fog needs a Fog of Type Height.";
        propertyRow(RowPropertyType::Bool, cpType, "volumetric", "Volumetric", sceneProject, entities, settingsVolumetric);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Volumetric fog needs a Fog of Type Height.");
        endTable();
        drawFogLookSectionButtons(sceneProject, "fog_distance");
        drawAtmosphereDiagnostics(sceneProject, entities[0], false);
        return;
    }
    endTable();
    drawAtmosphereDiagnostics(sceneProject, entities[0], false);

    const AtmosphereInfo& info = sceneProject->scene->getSystem<RenderSystem>()->getAtmosphereInfo(0);

    if (beginFoldout("Height Fog")){
        // the tooltips of the reflected fields (editor/reflect/components/LightingReflect.cpp)
        const reflect::ComponentDesc* fogDesc = reflect::find(cpType);
        auto reflectedHelp = [fogDesc](const char* id){
            const reflect::FieldDesc* field = fogDesc ? reflect::findField(*fogDesc, id) : nullptr;
            return field ? reflect::tooltip(*field) : std::string();
        };
        RowSettings settingsColorMode;
        settingsColorMode.enumEntries = &entriesFogColorMode;
        settingsColorMode.help = reflectedHelp("colorMode");
        // the Lit colour mode's rows (docs/specs/S101-vapor.md R30); its Color is unused
        const bool lit = shown.colorMode == FogColorMode::LIT;
        RowSettings settingsAlbedo;
        settingsAlbedo.help = reflectedHelp("albedo");
        RowSettings settingsAmbientMultiplier = settingsFloat;
        settingsAmbientMultiplier.help = reflectedHelp("ambientMultiplier");
        RowSettings settingsEmissive;
        settingsEmissive.colorHdr = true;
        settingsEmissive.help = reflectedHelp("emissive");
        RowSettings settingsAttenuation = settingsFloat;
        settingsAttenuation.help = "The distance (m) light travels in the fog below the Base Height before 63% of it is absorbed. Smaller: denser fog.";
        RowSettings settingsBase = settingsFloat;
        settingsBase.help = "The fog is uniform below this height (m) and thins above it.";
        RowSettings settingsMaximum = settingsFloat;
        settingsMaximum.help = "The height (m) where the fog has thinned to a thousandth of its density.";
        RowSettings settingsStart = settingsFloat;
        settingsStart.help = "No fog nearer the camera than this (m).";
        RowSettings settingsMaxDistance = settingsFloat;
        settingsMaxDistance.help = "No more fog past this distance (m) from the camera.";
        RowSettings settingsOpacity = settingsFloat;
        settingsOpacity.help = "The most the fog hides of what is behind it (0..1).";

        beginTable(cpType, labelSize, "height_fog");
        fogLookRow(FogField::ColorMode, RowPropertyType::Enum, "Color Mode", sceneProject, entities, settingsColorMode);
        if (lit){
            fogLookRow(FogField::Albedo, RowPropertyType::Color3L, "Albedo", sceneProject, entities, settingsAlbedo);
            fogLookRow(FogField::AmbientMultiplier, RowPropertyType::FloatPositive, "Ambient Multiplier", sceneProject, entities, settingsAmbientMultiplier);
            fogLookRow(FogField::Emissive, RowPropertyType::Color3L, "Emissive", sceneProject, entities, settingsEmissive);
        }else{
            fogLookRow(FogField::Color, RowPropertyType::Color3L, "Color", sceneProject, entities);
        }
        fogLookRow(FogField::AttenuationDistance, RowPropertyType::FloatPositive, "Attenuation Distance", sceneProject, entities, settingsAttenuation);
        fogLookRow(FogField::BaseHeight, RowPropertyType::Float, "Base Height", sceneProject, entities, settingsBase);
        fogLookRow(FogField::MaximumHeight, RowPropertyType::Float, "Maximum Height", sceneProject, entities, settingsMaximum);
        fogLookRow(FogField::StartDistance, RowPropertyType::FloatPositive, "Start Distance", sceneProject, entities, settingsStart);
        fogLookRow(FogField::MaxFogDistance, RowPropertyType::FloatPositive, "Max Fog Distance", sceneProject, entities, settingsMaxDistance);
        fogLookRow(FogField::MaxOpacity, RowPropertyType::Float_0_1, "Max Opacity", sceneProject, entities, settingsOpacity);
        endTable();
        drawFogLookSectionButtons(sceneProject, "height_fog");
        endFoldout();
    }

    if (beginFoldout("Directional Inscattering")){
        RowSettings settingsIntensity = settingsFloat;
        settingsIntensity.help = "How much of the main directional light the fog scatters towards the camera.";
        RowSettings settingsAnisotropy = settingsFloat;
        settingsAnisotropy.help = "-1 scatters the light back towards the sun, 0 evenly, 1 forward (a glow around the sun).";
        beginTable(cpType, labelSize, "fog_inscattering");
        fogLookRow(FogField::DirectionalInscattering, RowPropertyType::FloatPositive, "Intensity", sceneProject, entities, settingsIntensity);
        fogLookRow(FogField::Anisotropy, RowPropertyType::Float, "Anisotropy", sceneProject, entities, settingsAnisotropy);
        endTable();
        drawFogLookSectionButtons(sceneProject, "fog_inscattering");
        endFoldout();
    }

    if (beginFoldout("Sky")){
        RowSettings settingsFill;
        settingsFill.help = "The sky takes the fog's colour near the horizon, so the fogged ground meets it without a seam.";
        RowSettings settingsAngle = settingsFloat;
        settingsAngle.help = "How far above the horizon (degrees) the sky fill reaches.";
        beginTable(cpType, labelSize, "fog_sky");
        fogLookRow(FogField::SkyFill, RowPropertyType::Bool, "Sky Fill", sceneProject, entities, settingsFill);
        ImGui::BeginDisabled(!shown.skyFill);
        fogLookRow(FogField::SkyFillAngle, RowPropertyType::FloatPositive, "Sky Fill Angle", sceneProject, entities, settingsAngle);
        ImGui::EndDisabled();
        endTable();
        drawFogLookSectionButtons(sceneProject, "fog_sky");
        endFoldout();
    }

    if (beginFoldout("Volumetric Fog")){
        RowSettings settingsEnabled;
        settingsEnabled.help = "Raymarches the fog near the camera, with the sun's shadows (light shafts), Local Volumetric Fog volumes and a density "
                               "noise. The main camera only; off at Atmosphere Quality Off.";
        RowSettings settingsDistance = settingsFloat;
        settingsDistance.help = "How far from the camera (m) the fog is raymarched; the analytic fog continues beyond.";
        RowSettings settingsShafts;
        settingsShafts.help = "Shadows darken the fog behind objects (light shafts): the main directional light's and those of the point and "
                              "spot lights the fog scatters. Each light needs its shadows on.";
        RowSettings settingsNoise = settingsFloat;
        settingsNoise.help = "How much a 3D noise varies the fog's density (0..1), fading out towards the Distance.";
        RowSettings settingsNoiseScale = settingsFloat;
        settingsNoiseScale.help = "The size (m) of the noise's features.";
        RowSettings settingsWind;
        settingsWind.help = "The speed (m/s) the noise drifts at.";
        RowSettings settingsQuality;
        settingsQuality.enumEntries = &editor::inspectorwindow::entriesAtmosphereQualityOverride;
        settingsQuality.help = "Caps this fog's tier below the project's Atmosphere Quality (never raises it).";

        beginTable(cpType, labelSize, "fog_volumetric");
        propertyRow(RowPropertyType::Bool, cpType, "volumetric", "Enabled", sceneProject, entities, settingsEnabled);
        ImGui::BeginDisabled(!fog.volumetric);
        propertyRow(RowPropertyType::FloatPositive, cpType, "volumetricDistance", "Distance", sceneProject, entities, settingsDistance);
        propertyRow(RowPropertyType::Bool, cpType, "lightShafts", "Light Shafts", sceneProject, entities, settingsShafts);
        fogLookRow(FogField::NoiseIntensity, RowPropertyType::Float_0_1, "Noise Intensity", sceneProject, entities, settingsNoise);
        fogLookRow(FogField::NoiseScale, RowPropertyType::FloatPositive, "Noise Scale", sceneProject, entities, settingsNoiseScale);
        fogLookRow(FogField::Wind, RowPropertyType::Vector3, "Wind", sceneProject, entities, settingsWind);
        propertyRow(RowPropertyType::Enum, cpType, "qualityOverride", "Quality Override", sceneProject, entities, settingsQuality);
        ImGui::EndDisabled();
        endTable();
        ImGui::BeginDisabled(!fog.volumetric);
        drawFogLookSectionButtons(sceneProject, "fog_volumetric");
        ImGui::EndDisabled();
        if (fog.volumetric){
            std::string running;
            if (info.volumetricActive){
                running = std::string("Running: ") + AtmosphereTiers::getName(info.quality) + " \xC2\xB7 " + std::to_string(info.fogWidth) + "\xC3\x97" +
                          std::to_string(info.fogHeight) + " \xC2\xB7 " + std::to_string(info.fogSteps) + " steps \xC2\xB7 " +
                          (info.floatTargets ? "RGBA16F" : "RGBA8");
                if (info.forcedDepthPrePass)
                    running += " \xC2\xB7 depth pre-pass";
            }else{
                running = std::string("Not running (Atmosphere Quality ") + AtmosphereTiers::getName(info.quality) + ")";
            }
            ImGui::TextDisabled("%s", running.c_str());
        }
        endFoldout();
    }
}

void editor::InspectorWindow::drawUIDocumentComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    UIDocumentComponent& document = sceneProject->scene->getComponent<UIDocumentComponent>(entities[0]);
    UIDocumentSystem* documents = sceneProject->scene->getSystem<UIDocumentSystem>().get();

    RowSettings sourceSettings;
    sourceSettings.help = "HTML file of the document, relative to the assets folder (e.g. ui/menu.html).";

    RowSettings sortSettings;
    sortSettings.help = "Documents with a higher sort order draw on top of the scene's other documents.";

    RowSettings interactiveSettings;
    interactiveSettings.help = "Receives pointer, keyboard and text input. Off: the game gets every event.";

    RowSettings menuSettings;
    menuSettings.help = "Back goes here first; opening it releases the game's held input; Pause On Focus Loss does not fire while it shows.";
    RowSettings cursorSettings;
    cursorSettings.help = "While the player uses a gamepad, the stick moves a pointer over this document.";

    RowSettings modeSettings;
    modeSettings.enumEntries = &entriesUIDocumentRenderMode;
    modeSettings.help = "Screen: drawn over the scene. Texture: rendered into a texture that a material, Mesh or Image shows. "
                        "World Space: drawn as a quad at this GameObject, hidden behind what is in front of it.";

    RowSettings updateSettings;
    updateSettings.enumEntries = &entriesUIDocumentUpdateMode;
    updateSettings.help = "Unscaled Time: animations run while the game is paused or slowed. Game Time: they follow Time Scale and stop with the game.";

    RowSettings ppuSettings;
    ppuSettings.secondColSize = 6 * ImGui::GetFontSize();
    ppuSettings.help = "Texture pixels per world unit: the quad is Texture Width x Height / Pixels Per Unit.";

    RowSettings billboardSettings;
    billboardSettings.help = "Turns the quad to the camera.";

    RowSettings sizeSettings;
    sizeSettings.intMin = 1;
    sizeSettings.intMax = 8192;
    sizeSettings.secondColSize = 6 * ImGui::GetFontSize();

    RowSettings surfaceSettings;
    surfaceSettings.help = "Mesh whose surface receives the pointer (hit test on its UVs). None: this GameObject's own mesh.";

    RowSettings ratioSettings;
    ratioSettings.secondColSize = 6 * ImGui::GetFontSize();
    ratioSettings.stepSize = 0.05f;
    // ImGui prints a format without a conversion as it is
    ratioSettings.format = (document.pixelRatio == 0.0f) ? "Auto" : "%.2f";
    ratioSettings.help = "Document pixels per CSS pixel. 0 = Auto: the canvas-to-screen scale (1 in Texture mode).";

    // S92 R18: a texture-mode document has a context and target of its own
    static std::vector<EnumEntry> msaaEntries = {{0, "Scene Default"}, {1, "Disabled"}, {2, "2x"}, {4, "4x"}, {8, "8x"}};
    RowSettings msaaSettings;
    msaaSettings.enumEntries = &msaaEntries;
    msaaSettings.help = "Multisampling of this document's texture. Scene Default: the scene's HTML UI Anti-aliasing (MSAA). "
                        "Screen documents share the scene's target, so the scene setting decides for them.";

    beginTable(cpType, getLabelSize("Anti-aliasing (MSAA)"));

    if (entities.size() == 1) {
        Entity entity = entities[0];

        auto setDocumentFilename = [&](const std::filesystem::path& selectedPath) -> bool {
            std::filesystem::path assetsPath = std::filesystem::absolute(project->getAssetsPath()).lexically_normal();
            std::filesystem::path filePath = std::filesystem::absolute(project->resolveAssetPath(selectedPath)).lexically_normal();

            std::error_code errorCode;
            std::filesystem::path relative = std::filesystem::relative(filePath, assetsPath, errorCode);
            const std::string relativePath = relative.generic_string();
            if (errorCode || relative.empty() || *relative.begin() == "..") {
                ImGui::OpenPopup("HTML Document Error");
                return false;
            }
            if (!Util::isHtmlFile(relativePath)) {
                return false;
            }

            CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(
                new PropertyCmd<std::string>(project, sceneProject->id, entity, cpType, "filename", relativePath)
            );
            return true;
        };

        const std::string currentPath = document.filename;

        prefabRowProperty = "filename";
        if (propertyHeader("Source", -1, !currentPath.empty())) {
            CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(
                new PropertyCmd<std::string>(project, sceneProject->id, entity, cpType, "filename", "")
            );
        }

        const std::string displayName = currentPath.empty() ? "< Not set >" : std::filesystem::path(currentPath).filename().string();
        const float availWidth = ImGui::GetContentRegionAvail().x;
        const float buttonWidth = ImGui::CalcTextSize(ICON_FA_FOLDER_OPEN).x + ImGui::GetStyle().FramePadding.x * 2;

        ImGui::BeginGroup();

        ImGui::PushStyleColor(ImGuiCol_ChildBg, Theme::Colors::filenameLabel);
        ImGui::BeginChild("uidocumentfilename", ImVec2(availWidth - buttonWidth - ImGui::GetStyle().ItemSpacing.x, ImGui::GetFrameHeight()),
            false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        const float textWidth = ImGui::CalcTextSize(displayName.c_str()).x;
        const float childAvail = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(std::max(0.0f, childAvail - textWidth - 2));
        ImGui::SetCursorPosY(ImGui::GetStyle().FramePadding.y);
        if (currentPath.empty())
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        ImGui::Text("%s", displayName.c_str());
        if (currentPath.empty())
            ImGui::PopStyleColor();
        ImGui::EndChild();
        if (!currentPath.empty()){
            ImGui::SetItemTooltip("%s", currentPath.c_str());
        }
        ImGui::PopStyleColor();

        ImGui::SameLine();

        if (ImGui::Button(ICON_FA_FOLDER_OPEN "##uidocument_load")) {
            std::string path = editor::FileDialogs::openFileDialog(project->getAssetsPath().string(), FILE_DIALOG_HTML);
            if (!path.empty()) {
                setDocumentFilename(path);
            }
        }

        ImGui::EndGroup();

        if (sceneProject->playState == ScenePlayState::STOPPED) {
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files", ImGuiDragDropFlags_AcceptBeforeDelivery)) {
                    std::vector<std::string> receivedStrings = editor::Util::getStringsFromPayload(payload);
                    if (!receivedStrings.empty()) {
                        std::filesystem::path droppedPath(receivedStrings[0]);
                        std::filesystem::path filePath = project->resolveAssetPath(droppedPath);
                        std::error_code errorCode;
                        std::filesystem::path relative = std::filesystem::relative(std::filesystem::absolute(filePath), std::filesystem::absolute(project->getAssetsPath()), errorCode);
                        if (!errorCode && Util::isHtmlFile(relative.generic_string()) && payload->IsDelivery()) {
                            if (setDocumentFilename(droppedPath)) {
                                ImGui::SetWindowFocus(InspectorWindow::WINDOW_NAME);
                            }
                        }
                    }
                }
                ImGui::EndDragDropTarget();
            }
        }

        if (EditorModal::begin("HTML Document Error", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("Selected file must be an .html, .htm or .rml file within the assets directory.");
            EditorModal::message("Selected file must be an .html, .htm or .rml file within the assets directory.");
            ImGui::Separator();
            const float buttonModalWidth = 120;
            ImGui::SetCursorPosX((ImGui::GetWindowSize().x - buttonModalWidth) * 0.5f);
            if (EditorModal::button("OK", "ok", ImVec2(buttonModalWidth, 0))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        // Open in the code editor, Reload keeping the document's state
        propertyHeader("");
        ImGui::BeginDisabled(currentPath.empty());
        if (ImGui::Button(ICON_FA_FILE_CODE " Open##uidocument_open")) {
            if (CodeEditor* codeEditor = Backend::getApp().getCodeEditor())
                codeEditor->openFile((project->getAssetsPath() / currentPath).string(), true);
        }
        ImGui::SetItemTooltip("Edit the document in the code editor");
        ImGui::SameLine();
        if (ImGui::Button(ICON_FA_ROTATE " Reload##uidocument_reload")) {
            if (documents) documents->reloadDocument(entity, true);
            sceneProject->needUpdateRender = true;
        }
        ImGui::SetItemTooltip("Patch the document with its file: elements, Lua handles, listeners, form values, scroll and focus stay "
                              "(saved files reload by themselves; the component menu's Reload (Rebuild) loads it again)");
        ImGui::EndDisabled();
    }else{
        propertyRow(RowPropertyType::Asset, cpType, "filename", "Source", sceneProject, entities, sourceSettings);
    }

    propertyRow(RowPropertyType::Int, cpType, "sortOrder", "Sort Order", sceneProject, entities, sortSettings);
    propertyRow(RowPropertyType::Bool, cpType, "interactive", "Interactive", sceneProject, entities, interactiveSettings);
    propertyRow(RowPropertyType::Enum, cpType, "updateMode", "Update Mode", sceneProject, entities, updateSettings);
    propertyRow(RowPropertyType::Bool, cpType, "isMenu", "Is Menu", sceneProject, entities, menuSettings);
    propertyRow(RowPropertyType::Bool, cpType, "gamepadCursor", "Gamepad Cursor", sceneProject, entities, cursorSettings);
    propertyRow(RowPropertyType::Enum, cpType, "renderMode", "Render Mode", sceneProject, entities, modeSettings);
    if (rendersToTexture(document.renderMode)) {
        propertyRow(RowPropertyType::Int, cpType, "textureWidth", "Texture Width", sceneProject, entities, sizeSettings);
        propertyRow(RowPropertyType::Int, cpType, "textureHeight", "Texture Height", sceneProject, entities, sizeSettings);
    }
    if (document.renderMode == UIDocumentRenderMode::TEXTURE) {
        propertyRow(RowPropertyType::LocalEntity, cpType, "inputSurface", "Input Surface", sceneProject, entities, surfaceSettings);
        propertyRow(RowPropertyType::Enum, cpType, "msaaSamples", "Anti-aliasing (MSAA)", sceneProject, entities, msaaSettings);
    }
    if (document.renderMode == UIDocumentRenderMode::WORLD) {
        propertyRow(RowPropertyType::FloatPositive, cpType, "pixelsPerUnit", "Pixels Per Unit", sceneProject, entities, ppuSettings);
        propertyRow(RowPropertyType::Bool, cpType, "billboard", "Billboard", sceneProject, entities, billboardSettings);
    }
    propertyRow(RowPropertyType::FloatPositive, cpType, "pixelRatio", "Pixel Ratio", sceneProject, entities, ratioSettings);

    endTable();

    if (entities.size() != 1 || !documents) {
        return;
    }
    const Entity entity = entities[0];

    // the RmlUi debugger is global: showing it here hides it in the scene that had it
    const bool debuggerShown = documents->isDebuggerVisible();
    if (ImGui::Button(debuggerShown ? ICON_FA_BUG " Hide HTML UI Debugger##uidocument_debugger" : ICON_FA_BUG " Show HTML UI Debugger##uidocument_debugger")) {
        documents->setDebuggerVisible(!debuggerShown);
        sceneProject->needUpdateRender = true;
    }
    ImGui::SetItemTooltip("RmlUi's element inspector and log, drawn over this scene's documents");

    // remote URLs (imports) and the compat diagnostics of the document
    htmlui::HtmlUiImportPanel::draw(project, sceneProject, entity, document.filename, documents);

    // in Play: its keyed elements, literal text and misses (game-ui-localization.md R32)
    drawUIDocumentLocalization(sceneProject, entity);

    // what RmlUi said while loading this document (and since), with the file and line it gave
    const std::vector<HtmlUIMessage>& messages = documents->getDocumentMessages(entity);
    std::string header = "Messages";
    if (!messages.empty()) header += " (" + std::to_string(messages.size()) + ")";
    separatorText(header.c_str());
    if (messages.empty()) {
        ImGui::TextDisabled(document.filename.empty() ? "No document" : (documents->isDocumentLoaded(entity) ? "No warnings or errors" : "Not loaded yet"));
        return;
    }

    const float lineHeight = ImGui::GetTextLineHeightWithSpacing();
    const float height = std::min((float)messages.size(), 8.0f) * lineHeight + ImGui::GetStyle().WindowPadding.y * 2.0f;
    ImGui::BeginChild("##uidocument_messages", ImVec2(0, height), ImGuiChildFlags_Borders);
    for (const HtmlUIMessage& message : messages) {
        const bool error = message.level == HtmlUIMessageLevel::Error;
        ImGui::PushStyleColor(ImGuiCol_Text, error ? Theme::Colors::ErrorText : Theme::Colors::WarningText);
        ImGui::TextUnformatted(error ? ICON_FA_CIRCLE_EXCLAMATION : ICON_FA_TRIANGLE_EXCLAMATION);
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::TextWrapped("%s", message.text.c_str());
        if (!message.file.empty() && ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s:%d", message.file.c_str(), message.line);
        }
    }
    ImGui::EndChild();
}

void editor::InspectorWindow::drawReflectionProbeComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    ReflectionProbeComponent& probe = sceneProject->scene->getComponent<ReflectionProbeComponent>(entities[0]);

    RowSettings modeSettings;
    modeSettings.enumEntries = &entriesReflectionProbeMode;
    RowSettings updateSettings;
    updateSettings.enumEntries = &entriesReflectionProbeUpdateMode;
    RowSettings resolutionSettings;
    resolutionSettings.sliderValues = &probeResolutionValues;
    RowSettings floatSettings;
    floatSettings.secondColSize = 6 * ImGui::GetFontSize();
    RowSettings boxOffsetSettings;
    boxOffsetSettings.help = "Moves the influence box in local space; the cubemap is still captured at the GameObject's origin. Large offsets can increase box-projection distortion near the volume edges.";
    RowSettings blendSettings = floatSettings;
    blendSettings.help = "Runtime blending is limited to the influence box's smallest world-space half-extent. The authored value is preserved so later box or scale changes can restore it.";

    beginTable(cpType, getLabelSize("Update Interval"), "reflection_probe_main");
    propertyRow(RowPropertyType::Enum, cpType, "mode", "Mode", sceneProject, entities, modeSettings);
    if (probe.mode == ReflectionProbeMode::DYNAMIC){
        propertyRow(RowPropertyType::Enum, cpType, "updateMode", "Update", sceneProject, entities, updateSettings);
        if (probe.updateMode == ReflectionProbeUpdateMode::INTERVAL){
            propertyRow(RowPropertyType::FloatPositive, cpType, "updateInterval", "Update Interval", sceneProject, entities, floatSettings);
        }
    }else if (probe.mode == ReflectionProbeMode::BAKED){
        // docs/specs/baked-probes-and-indirect.md R50: the cube the scene's bake captured (read only)
        RowSettings bakedSettings;
        bakedSettings.help = "The cube texture Generate Lighting or Bake captured for this probe from the static scene "
                             "(Contribute Baked Lighting meshes with Render in Probes). Not edited by hand.";
        ImGui::BeginDisabled();
        propertyRow(RowPropertyType::TextureCube, cpType, "bakedTexture", "Baked Texture", sceneProject, entities, bakedSettings);
        ImGui::EndDisabled();
    }else{
        propertyRow(RowPropertyType::TextureCube, cpType, "texture", "Cubemap", sceneProject, entities);
    }
    propertyRow(RowPropertyType::FloatPositive, cpType, "intensity", "Intensity", sceneProject, entities, floatSettings);
    propertyRow(RowPropertyType::Int, cpType, "priority", "Priority", sceneProject, entities);
    if (probe.mode == ReflectionProbeMode::BAKED && entities.size() == 1)
        drawBakedReflectionProbeStatus(sceneProject, entities[0]);
    endTable();

    separatorText("Influence");
    beginTable(cpType, getLabelSize("Blend Distance"), "reflection_probe_influence");
    propertyRow(RowPropertyType::Vector3, cpType, "boxOffset", "Box Offset", sceneProject, entities, boxOffsetSettings);
    propertyRow(RowPropertyType::Vector3, cpType, "boxSize", "Box Size", sceneProject, entities);
    propertyRow(RowPropertyType::FloatPositive, cpType, "blendDistance", "Blend Distance", sceneProject, entities, blendSettings);
    endTable();

    if (entities.size() == 1){
        Transform* transform = sceneProject->scene->findComponent<Transform>(entities[0]);
        if (transform){
            Vector3 half(
                std::fabs(probe.boxSize.x * transform->worldScale.x) * 0.5f,
                std::fabs(probe.boxSize.y * transform->worldScale.y) * 0.5f,
                std::fabs(probe.boxSize.z * transform->worldScale.z) * 0.5f);
            float maxBlendDistance = std::max(0.0f, std::min(half.x, std::min(half.y, half.z)));
            if (probe.blendDistance > maxBlendDistance + 0.0001f){
                ImGui::TextDisabled("Effective blend distance: %.2f (limited by box size)", maxBlendDistance);
            }
        }
    }

    separatorText("Capture");
    beginTable(cpType, std::max(getLabelSize("Resolution"), getLabelSize("Culling Mask")), "reflection_probe_capture");
    propertyRow(RowPropertyType::UIntSlider, cpType, "resolution", "Resolution", sceneProject, entities, resolutionSettings);
    propertyRow(RowPropertyType::FloatPositive, cpType, "nearClip", "Near", sceneProject, entities, floatSettings);
    propertyRow(RowPropertyType::FloatPositive, cpType, "farClip", "Far", sceneProject, entities, floatSettings);
    propertyRow(RowPropertyType::Bool, cpType, "includeSky", "Include Skybox", sceneProject, entities);
    propertyRow(RowPropertyType::LayerMask, cpType, "cullingMask", "Culling Mask", sceneProject, entities);
    endTable();

    if (entities.size() == 1 && ImGui::Button(ICON_FA_ARROWS_ROTATE " Refresh Probe", ImVec2(ImGui::GetContentRegionAvail().x, 0))){
        probe.needUpdate = true;
        probe.captureRevision++;
    }
}

void editor::InspectorWindow::revealAssetInProject(const std::filesystem::path& absolutePath){
    if (ProjectWindow* projectWindow = Backend::getApp().getProjectWindow()) {
        projectWindow->revealAsset(absolutePath);
    }
}

// ---------------------------------------------------------------- Lattice (spec §9.1)

void editor::InspectorWindow::runDeferredCommands(){
    std::vector<std::function<void()>> commands;
    commands.swap(deferredCommands);
    for (const std::function<void()>& command : commands) {
        command();
    }
}

namespace {

    // #610 follow-up: the Inspector shows a selected UI element's stored layout (the project
    // canvas) while the views lay it out at the Game view's canvas. The scene is laid out at the
    // stored reference only when something changed since the last time (an edit, the selection,
    // either canvas): its selected values are kept and put in place for the Inspector's draw,
    // then the view's are put back. An edit made in the draw is settled in the stored layout.
    struct InspectorStoredValues {
        Entity entity = NULL_ENTITY;
        RectTransformComponent rect;
        Transform transform;
    };

    struct InspectorStoredCache {
        Scene* scene = nullptr;
        uint64_t signature = 0;
        std::vector<InspectorStoredValues> values;
    };

    InspectorStoredCache& inspectorStoredCache() {
        static InspectorStoredCache cache;
        return cache;
    }

    bool inspectorSameLayout(const RectTransformComponent& a, const RectTransformComponent& b) {
        return a.width == b.width && a.height == b.height && a.anchorPointLeft == b.anchorPointLeft && a.anchorPointTop == b.anchorPointTop &&
               a.anchorPointRight == b.anchorPointRight && a.anchorPointBottom == b.anchorPointBottom &&
               a.anchorOffsetLeft == b.anchorOffsetLeft && a.anchorOffsetTop == b.anchorOffsetTop &&
               a.anchorOffsetRight == b.anchorOffsetRight && a.anchorOffsetBottom == b.anchorOffsetBottom &&
               a.positionOffset == b.positionOffset && a.pivot == b.pivot && a.anchorPreset == b.anchorPreset && a.usingAnchors == b.usingAnchors;
    }

    bool inspectorSameTransform(const Transform& a, const Transform& b) {
        return a.position == b.position && a.rotation == b.rotation && a.scale == b.scale && a.parent == b.parent;
    }

    // what the layout depends on and gives, for the scene's UI elements, the selection and both canvases
    uint64_t inspectorLayoutSignature(Scene* scene, UISystem* ui, const std::vector<Entity>& selection) {
        uint64_t hash = 1469598103934665603ull;
        auto mix = [&hash](const void* data, size_t size) {
            const unsigned char* bytes = static_cast<const unsigned char*>(data);
            for (size_t i = 0; i < size; i++) {
                hash ^= bytes[i];
                hash *= 1099511628211ull;
            }
        };
        auto rects = scene->getComponentArray<RectTransformComponent>();
        for (size_t i = 0; i < rects->size(); i++) {
            const Entity entity = rects->getEntity(i);
            const RectTransformComponent& r = rects->getComponentFromIndex(i);
            const int ints[] = {(int)r.width, (int)r.height, r.anchorOffsetLeft, r.anchorOffsetTop, r.anchorOffsetRight, r.anchorOffsetBottom,
                                (int)r.anchorPreset, r.usingAnchors ? 1 : 0};
            const float floats[] = {r.anchorPointLeft, r.anchorPointTop, r.anchorPointRight, r.anchorPointBottom,
                                    r.positionOffset.x, r.positionOffset.y, r.pivot.x, r.pivot.y};
            mix(&entity, sizeof(entity));
            mix(ints, sizeof(ints));
            mix(floats, sizeof(floats));
            if (const Transform* transform = scene->findComponent<Transform>(entity)) {
                const float t[] = {transform->position.x, transform->position.y, transform->position.z, transform->rotation.w,
                                   transform->rotation.x, transform->rotation.y, transform->rotation.z, transform->scale.x,
                                   transform->scale.y, transform->scale.z};
                mix(t, sizeof(t));
                mix(&transform->parent, sizeof(transform->parent));
            }
        }
        for (Entity entity : selection) mix(&entity, sizeof(entity));
        const Vector2 sizes[] = {ui->getViewReferenceSize(), ui->getStoredReferenceSize()};
        mix(sizes, sizeof(sizes));
        return hash;
    }

    class InspectorStoredLayout {
    public:
        InspectorStoredLayout(Scene* scene, UISystem* ui, const std::vector<Entity>& selection): scene(scene), ui(ui) {
            InspectorStoredCache& cache = inspectorStoredCache();
            const uint64_t signature = inspectorLayoutSignature(scene, ui, selection);
            if (cache.scene != scene || cache.signature != signature) {
                // something changed: the stored layout of the selection, laid out once
                cache.values.clear();
                ui->pushStoredLayout();
                for (Entity entity : selection) {
                    const RectTransformComponent* rect = scene->findComponent<RectTransformComponent>(entity);
                    const Transform* transform = scene->findComponent<Transform>(entity);
                    if (rect && transform) cache.values.push_back({entity, *rect, *transform});
                }
                ui->popStoredLayout();
                cache.scene = scene;
                cache.signature = inspectorLayoutSignature(scene, ui, selection);
            }
            // the stored values in place for the draw; the view's kept to put back
            for (const InspectorStoredValues& stored : cache.values) {
                RectTransformComponent* rect = scene->findComponent<RectTransformComponent>(stored.entity);
                Transform* transform = scene->findComponent<Transform>(stored.entity);
                if (!rect || !transform) continue;
                view.push_back({stored.entity, *rect, *transform});
                shown.push_back(stored);
                *rect = stored.rect;
                *transform = stored.transform;
            }
        }

        ~InspectorStoredLayout() {
            bool edited = false;
            for (const InspectorStoredValues& stored : shown) {
                const RectTransformComponent* rect = scene->findComponent<RectTransformComponent>(stored.entity);
                const Transform* transform = scene->findComponent<Transform>(stored.entity);
                edited = edited || !rect || !transform || !inspectorSameLayout(*rect, stored.rect) || !inspectorSameTransform(*transform, stored.transform);
            }
            if (edited) {
                // an edit in the stored layout: settled there, then the view's laid out again
                ui->pushStoredLayout();
                ui->popStoredLayout();
                inspectorStoredCache().scene = nullptr;
                return;
            }
            for (const InspectorStoredValues& kept : view) {
                *scene->findComponent<RectTransformComponent>(kept.entity) = kept.rect;
                *scene->findComponent<Transform>(kept.entity) = kept.transform;
            }
        }

        InspectorStoredLayout(const InspectorStoredLayout&) = delete;
        InspectorStoredLayout& operator=(const InspectorStoredLayout&) = delete;

    private:
        Scene* scene;
        UISystem* ui;
        std::vector<InspectorStoredValues> view;     // the view's values, put back after the draw
        std::vector<InspectorStoredValues> shown;    // the stored values the draw showed
    };

}

void editor::InspectorWindow::show(){
    // A held comparison is valid only while its button is still drawn and held. This also
    // releases it on early returns for closed tabs, selection changes and collapsed windows.
    struct FinishSSAOCompare {
        InspectorWindow* inspector;
        ~FinishSSAOCompare() {
            const int held = inspector->ssaoCompare.frame;
            if (held >= 0 && held != ImGui::GetFrameCount()) inspector->stopSSAOCompare();
        }
    } finishCompare{this};
    runDeferredCommands();
    if (materialAsset && !materialAsset->path.empty() && ImGui::GetFrameCount() > materialAssetFrame + 1) {
        leaveMaterialAsset();
    }

    // Flush any debounced material file writes
    flushDirtyMaterials(ImGui::GetIO().DeltaTime);

    trackInspectedObject();
    closeIdleVideoPreview();

    // fluid previews keep their Scene view redrawing; they and the Paint Dye brush end with
    // what they work on (FluidEditorTools)
    FluidEditorTools::update(project);
    // UI tests: what the last frame named (UIProbe, JASPER_UI_PROBE only)
    UIProbe::flush();

    if (!windowOpen) {
        return;
    }

    if (focusRequested) {
        ImGui::SetNextWindowFocus();
        focusRequested = false;
    }

    bool wasOpen = windowOpen;

    if (!ImGui::Begin(InspectorWindow::WINDOW_NAME, &windowOpen)) {
        ImGui::End();
        if (wasOpen && !windowOpen) {
            setOpen(false);
        }
        return;
    }
    if (nameFocusFrames > 0) nameFocusFrames--;
    if (UIProbe::enabled()) {
        // what shows of the window, wherever it is scrolled
        const ImRect inner = ImGui::GetCurrentWindow()->InnerClipRect;
        UIProbe::rect("inspector", inner.Min.x, inner.Min.y, inner.Max.x, inner.Max.y);
        // and how far it is scrolled (UI tests scroll it with the mouse wheel)
        UIProbe::scroll("inspector");
    }
    const bool openAddComponent = std::exchange(addComponentRequested, false);

    // this frame's rows replace the last frame's when the window is done
    layoutDrawing = InspectorLayout();
    layoutDrawing.frame = ImGui::GetFrameCount();
    struct LayoutFinish{
        InspectorWindow* window;
        ~LayoutFinish(){
            window->layoutRecording = false;
            window->layoutLast = std::move(window->layoutDrawing);
        }
    } layoutFinish{this};
    // texture files selected in the Project window: their import settings (S14 R22), read only
    // while someone else holds their lock (S29 R28)
    if (!project->getInspectedAssets().empty()) {
        if (!textureImporter) textureImporter = std::make_unique<TextureImporterView>(project);
        if (!modelImporter) modelImporter = std::make_unique<ModelImporterView>(project);
        const bool assetsLocked = drawVcsLockBanner(project->getInspectedAssets());
        if (assetsLocked) ImGui::BeginDisabled(true);
        // model files: their import settings (S53 R16), the Animation tab their clip table
        if (modelImporter->draw(project->getInspectedAssets(), [this](const std::string& relative) {
                drawModelClipsAsset(project->getAssetsPath() / FileUtils::pathFromUtf8(relative), relative);
            })) {
            if (assetsLocked) ImGui::EndDisabled();
            ImGui::End();
            return;
        }
        // one image that is a generated sprite normal map or the source of one: upstream's asset
        // view of it (its recipe, stale line, Regenerate), above the import settings
        const std::vector<std::filesystem::path>& inspectedFiles = project->getInspectedAssets();
        const std::filesystem::path inspectedImage = inspectedFiles.size() == 1
            ? (inspectedFiles[0].is_absolute() ? inspectedFiles[0] : project->getProjectPath() / inspectedFiles[0]).lexically_normal()
            : std::filesystem::path();
        // a sheet named <name>@WxH.png: the Create Bitmap Font banner (S51 R24)
        if (!inspectedImage.empty() && Util::isImageFile(inspectedImage.string()) && BitmapFontInspector::drawFontSheetBanner(project, inspectedImage)) {
            ImGui::Separator();
        }
        if (!inspectedImage.empty() && Util::isImageFile(inspectedImage.string()) && drawSpriteNormalsAsset(inspectedImage)) {
            ImGui::Separator();
        }
        // a PNG a Procedural Material baked: where from, and whether the graph changed since (S90 R16)
        if (!inspectedImage.empty() && Util::isImageFile(inspectedImage.string())) {
            if (const std::optional<procmat::BakeStatus> bake = procmat::cachedBakeStatus(project->getProjectPath(), inspectedImage)) {
                ImGui::TextWrapped("Baked from %s: %s, %d px, seed %u, %s (%s).", bake->recipe.graphPath.c_str(), bake->recipe.output.c_str(),
                                   bake->recipe.size, bake->recipe.seed, bake->recipe.tier.c_str(), bake->recipe.device.c_str());
                if (bake->state != procmat::BakeState::Fresh) {
                    ImGui::PushStyleColor(ImGuiCol_Text, Theme::Colors::WarningText);
                    ImGui::TextWrapped("Stale: %s. Bake it again.", bake->reason.c_str());
                    ImGui::PopStyleColor();
                    UIProbe::rect("inspector.procmatStale", ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x,
                                  ImGui::GetItemRectMax().y);
                }
                ImGui::Separator();
            }
        }
        bool drewAssets = textureImporter->draw(project->getInspectedAssets());
        // .aseprite files: the Aseprite Importer (S44 R30)
        if (!drewAssets) {
            if (!asepriteImporter) asepriteImporter = std::make_unique<AsepriteImporterView>(project);
            drewAssets = asepriteImporter->draw(project->getInspectedAssets());
        }
        if (!drewAssets) {
            // S45: a .spriteatlas
            if (!spriteAtlasInspector) spriteAtlasInspector = std::make_shared<SpriteAtlasInspector>(project);
            drewAssets = spriteAtlasInspector->draw(project->getInspectedAssets());
        }
        if (!drewAssets) {
            if (!inputRecordingInspector) inputRecordingInspector = std::make_shared<recordinput::InputRecordingInspector>(project);
            drewAssets = inputRecordingInspector->draw(project->getInspectedAssets());
        }
        if (assetsLocked) ImGui::EndDisabled();
        if (drewAssets) {
            ImGui::End();
            return;
        }
    }
    // a state, transition or layer clicked in the Animator window: drawn instead of the scene
    // selection until the selection or the inspected asset changes (S21 R23)
    if (animatorEditorHooks().drawSelection && animatorEditorHooks().drawSelection()) {
        stopSoundPreview();
        stopActionPreviewIfActive();
        ImGui::End();
        return;
    }
    // and a node clicked in a graph window (S90 R26): its parameters
    if (graphEditorHooks().drawSelection && graphEditorHooks().drawSelection()) {
        stopSoundPreview();
        stopActionPreviewIfActive();
        ImGui::End();
        return;
    }
    // the inspected .anim (or model clips) the Project window's last click chose: drawn instead of
    // the scene selection, never touching a scene (R30)
    if (drawInspectedAsset()) {
        stopSoundPreview();
        stopActionPreviewIfActive();
        stopVertexAnimatorPreview();
        // a .shake's Test preview belongs to the inspected asset
        syncCameraShakePreview(project->getSelectedScene(), {});
        syncSpriteFxPreview(project->getSelectedScene(), {});
        ImGui::End();
        return;
    }

    uint32_t propertiesSceneId = project->getSelectedSceneForProperties();
    SceneProject* sceneProject = project->getScene(propertiesSceneId);
    if (!sceneProject) {
        sceneProject = project->getSelectedScene();
    }
    if (!sceneProject) {
        stopTransientPreviews();
        ImGui::End();
        return;
    }

    std::vector<Entity> entities = project->getSelectedEntities(sceneProject->id);
    // #610: a UI element's rows show what the scene holds (its layout at the project canvas, as a
    // save writes it), not the Game view's layout, and an edit here is made in that layout
    std::optional<InspectorStoredLayout> storedLayout;
    if (sceneProject->playState == ScenePlayState::STOPPED && sceneProject->scene) {
        UISystem* ui = sceneProject->scene->findSystem<UISystem>().get();
        const bool layoutSelected = std::any_of(entities.begin(), entities.end(), [&](Entity entity) {
            return sceneProject->scene->findComponent<RectTransformComponent>(entity) != nullptr;
        });
        if (ui && layoutSelected && ui->storedLayoutDiffers()) storedLayout.emplace(sceneProject->scene, ui, entities);
    }
    layoutDrawing.sceneId = sceneProject->id;
    layoutDrawing.entities = entities;

    // S29 R28: the open document's lock; another user's makes the Inspector read only
    bool documentLocked = false;
    {
        std::filesystem::path document = sceneProject->filepath;
        if (const PrefabStage* stage = project->getPrefabStage(sceneProject->id)) document = stage->assetPath;
        if (!document.empty()) {
            if (document.is_relative()) document = project->getProjectPath() / document;
            documentLocked = drawVcsLockBanner({document});
        }
    }

    if (updateInspectedParticleAsset(sceneProject, entities)) {
        stopTransientPreviews();
        drawParticleAssetInspector();
        ImGui::End();
        if (wasOpen && !windowOpen) {
            setOpen(false);
        }
        return;
    }

    const bool previewSelectionMatches = actionPreviewing
            && sceneProject->id == actionPreviewSceneId
            && sceneProject->playState == ScenePlayState::STOPPED
            && entities.size() == 1
            && entities[0] == actionPreviewEntity;
    // the Vertex Animator preview belongs to the shown GameObject too
    syncVertexAnimatorPreview(sceneProject, entities);
    // and the Camera Shaker's Test preview
    syncCameraShakePreview(sceneProject, entities);
    // and a sprite material's Pixel FX Preview (S48 R37)
    syncSpriteFxPreview(sceneProject, entities);
    if (actionPreviewing && !previewSelectionMatches) {
        stopActionPreviewIfActive();
    }

    std::vector<ComponentType> components;
    Scene* scene = sceneProject->scene;

    if (entities.size() > 0){

        // to change component view order, need change ComponentType
        std::string names;
        bool isFirstEntity = true;
        for (Entity& entity : entities){
            std::vector<ComponentType> newComponents = Catalog::findComponents(scene, entity);

            if (!std::is_sorted(newComponents.begin(), newComponents.end())) {
                std::sort(newComponents.begin(), newComponents.end());
            }

            if (isFirstEntity) {
                components = newComponents;
                isFirstEntity = false;
            } else {
                std::vector<ComponentType> intersection;
                intersection.reserve(std::min(components.size(), newComponents.size()));

                std::set_intersection(
                    components.begin(), components.end(),
                    newComponents.begin(), newComponents.end(),
                    std::back_inserter(intersection));

                components = std::move(intersection);

                names += ", ";
            }

            names += scene->getEntityName(entity);
        }

        // Stop destroys what the running scene made, so while playing only authored entities are editable
        const std::vector<Entity>& authored = sceneProject->entities;
        const bool isRuntimeSelection = sceneProject->playState != ScenePlayState::STOPPED &&
            std::any_of(entities.begin(), entities.end(), [&authored](Entity entity) {
                return std::find(authored.begin(), authored.end(), entity) == authored.end();
            });

        drawGameObjectHeader(sceneProject, entities, names, isRuntimeSelection || documentLocked);

        ImGui::Dummy(ImVec2(0.0f, ImGui::GetStyle().ItemSpacing.y * 0.5f));

        // GameObjects of prefab instances (their roots included: the real root is the prefab's
        // root GameObject) among the selection: their edits are overrides (Unity)
        bool isPrefab = false;
        for (Entity entity : entities) {
            PrefabObjectRef ref;
            if (project->findPrefabObject(sceneProject->id, entity, ref)) {
                isPrefab = true;
                break;
            }
        }

        for (ComponentType& cpType : components){
            if (isFoldedIntoTextMesh(scene, entities, cpType))
                continue;

            // Context menu and body disabled for a runtime selection, or a document locked by someone else
            const bool compReadOnly = isRuntimeSelection || documentLocked;
            bool headerOpen = drawComponentHeader(sceneProject, entities, cpType, isPrefab, compReadOnly);

            if (headerOpen){
                beginPrefabComponent(sceneProject, entities, cpType, compReadOnly);
                // Disable non-script components while playing
                if (compReadOnly) ImGui::BeginDisabled(true);
                beginLayoutComponent(cpType);

                // its own drawer, or the rows of its reflection table (InspectorDefault.cpp)
                if (cpType == ComponentType::VideoPlayerComponent){
                    // its playback bar (Play) is no edit: it works on a read-only player too
                    if (compReadOnly) ImGui::EndDisabled();
                    drawVideoPlayerComponent(cpType, sceneProject, entities, compReadOnly);
                    if (compReadOnly) ImGui::BeginDisabled(true);
                }else if (cpType == ComponentType::TextEffectComponent){
                    // upstream's (SYNC#4) component drawers
                    drawTextEffectComponent(cpType, sceneProject, entities);
                }else if (cpType == ComponentType::SafeAreaComponent){
                    drawSafeAreaComponent(cpType, sceneProject, entities);
                }else if (cpType == ComponentType::CameraShakerComponent){
                    drawCameraShakerComponent(cpType, sceneProject, entities);
                }else if (cpType == ComponentType::CameraFollowComponent){
                    drawCameraFollowComponent(cpType, sceneProject, entities);
                }else if (cpType == ComponentType::FluidSimulationComponent){
                    // its preview bar is no edit: it works on a read-only (play-created) fluid too
                    if (compReadOnly) ImGui::EndDisabled();
                    drawFluidSimulationComponent(cpType, sceneProject, entities, compReadOnly);
                    if (compReadOnly) ImGui::BeginDisabled(true);
                }else if (ComponentDrawer drawer = componentDrawer(cpType)){
                    (this->*drawer)(cpType, sceneProject, entities);
                }else{
                    // (its cost per frame is measured by test_reflection.py, S08 R19)
                    JE_PROFILE_SCOPE("Inspector Default Component");
                    drawDefaultComponent(cpType, sceneProject, entities);
                }

                endLayoutComponent();
                if (compReadOnly) ImGui::EndDisabled();
                endPrefabComponent();
            }
            if (cpType == ComponentType::AudioSourceComponent && entities.size() == 1) {
                drawAudioSourceSlots(sceneProject, entities[0], isRuntimeSelection || documentLocked);
            }
        }
        // slots whose GameObject has no Audio Source of its own come after its components
        if (entities.size() == 1 && !scene->findComponent<AudioSourceComponent>(entities[0])) {
            drawAudioSourceSlots(sceneProject, entities[0], isRuntimeSelection || documentLocked);
        }

        if (isPrefab) {
            drawRemovedPrefabComponents(sceneProject, entities, isRuntimeSelection);
        }

        // S106 R53: the script properties referencing this GameObject (not in Play: runtime objects)
        if (entities.size() == 1 && !isRuntimeSelection) {
            drawReferencedBy(project, sceneProject, entities[0]);
        }

        drawAddComponentButton(sceneProject, entities, isRuntimeSelection, openAddComponent);

    }else{
        // Scene settings: same header shape as a GameObject (icon, full width name)
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(ICON_FA_DISPLAY);
        ImGui::SetItemTooltip("Scene settings, shown while no GameObject is selected");
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::SetNextItemWidth(-1);
        static char nameBuffer[128];
        strncpy(nameBuffer, sceneProject->name.c_str(), sizeof(nameBuffer) - 1);
        nameBuffer[sizeof(nameBuffer) - 1] = '\0';

        bool isMainScene = (sceneProject->id == project->getSelectedSceneId());
        ImGui::BeginDisabled(!isMainScene);
        if (nameFocusFrames > 0 && isMainScene) ImGui::SetKeyboardFocusHere();
        ImGui::InputText("##input_scene_name", nameBuffer, IM_ARRAYSIZE(nameBuffer));
        if (ImGui::IsItemActive()) nameFocusFrames = 0;
        ImGui::EndDisabled();

        if (ImGui::IsItemDeactivatedAfterEdit()) {
            if (isMainScene && nameBuffer[0] != '\0' && strcmp(nameBuffer, sceneProject->name.c_str()) != 0) {
                CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(new SceneNameCmd(project, sceneProject->id, nameBuffer));
            }
        }
        ImGui::Separator();

        if (sceneProject->scene) {
            ImGuiTableFlags tableFlags = ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchSame;
            const float shadowQualityLabelColWidth = getLabelSize("Filter Quality") + ImGui::GetStyle().CellPadding.x * 2.0f;
            const float shadowQualityComboWidth = ImGui::CalcTextSize("Medium").x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f;

            if (ImGui::BeginTable("scene_settings_table", 2, tableFlags)) {
                ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Background"));
                ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

                drawScenePropertyRow<Vector4>(sceneProject, "background_color", "Background", ScenePropertyInputType::ColorRGBA);
                drawScenePropertyRow<LightState>(sceneProject, "light_state", "Lights", ScenePropertyInputType::Combo, 5 * ImGui::GetFontSize());

                ImGui::EndTable();
            }

            if (sceneProject->sceneType != SceneType::SCENE_3D) {
                ImGui::SeparatorText("Ambient Light (2D)");

                if (ImGui::BeginTable("scene_ambient2d_table", 2, tableFlags)) {
                    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Without Lights"));
                    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

                    drawScenePropertyRow<Vector3>(sceneProject, "ambient_light_2d_color", "Color", ScenePropertyInputType::ColorRGB);
                    drawScenePropertyRow<float>(sceneProject, "ambient_light_2d_intensity", "Intensity", ScenePropertyInputType::SliderFloat, -1.0f, 0.0f, 1.0f);
                    drawScenePropertyRow<int>(sceneProject, "light_2d_steps", "Light Steps", ScenePropertyInputType::DragInt, 6 * ImGui::GetFontSize(), 0.0f, 16.0f,
                        "Draws each 2D light in this many hard bands, the stepped look of pixel-art lighting (6 is a common choice). "
                        "Off keeps the light smooth. The ambient is not banded.");
                    drawScenePropertyRow<bool>(sceneProject, "ambient_light_2d_without_lights", "Without Lights", ScenePropertyInputType::Checkbox, -1.0f, 0.0f, 1.0f,
                        "Tints unlit 2D objects with the ambient even when the scene has no Light 2D. "
                        "On in new scenes; scenes saved before it have it off, so they look as they did.");

                    ImGui::EndTable();
                }

                ImGui::SeparatorText("2D Shadows");

                if (ImGui::BeginTable("scene_shadows2d_table", 2, tableFlags)) {
                    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, shadowQualityLabelColWidth);
                    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

                    drawScenePropertyRow<ShadowQuality>(sceneProject, "shadows_2d_quality", "Filter Quality", ScenePropertyInputType::Combo, shadowQualityComboWidth, 0.0f, 1.0f,
                        "Smoothness of 2D light shadow edges. The penumbra width is set per light (Shadow Softness):\n"
                        "- None: 1 sample, no filtering, hard edges (softness is ignored)\n"
                        "- Low: 5 samples\n"
                        "- Medium: 9 samples\n"
                        "- High: 13 samples, smooth even with very wide penumbras\n"
                        "Higher values cost more per lit pixel. Raise it if wide penumbras show banding.");

                    ImGui::EndTable();
                }
            }

            LightState currentLightState = jasperengine::editor::Catalog::getSceneProperty<LightState>(sceneProject->scene, "light_state");
            if (currentLightState != LightState::OFF) {
                ImGui::SeparatorText("Environment Lighting");

                if (ImGui::BeginTable("scene_globalillum_table", 2, tableFlags)) {
                    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Equator Color"));
                    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

                    drawScenePropertyRow<AmbientMode>(sceneProject, "ambient_mode", "Source", ScenePropertyInputType::Combo, 7 * ImGui::GetFontSize(), 0.0f, 1.0f,
                        "Where lit surfaces take their ambient light from:\n"
                        "- Color: the Ambient Color times Intensity; Lit materials under a sky with an image take the image instead "
                        "(image-based lighting)\n"
                        "- Gradient: Sky, Equator and Ground colours by the way a surface faces, on every lit shader. The sky's image "
                        "still gives Lit its reflections. Costs nothing over Color.");
                    if (jasperengine::editor::Catalog::getSceneProperty<AmbientMode>(sceneProject->scene, "ambient_mode") == AmbientMode::GRADIENT) {
                        drawScenePropertyRow<Vector3>(sceneProject, "ambient_sky_color", "Sky Color", ScenePropertyInputType::ColorRGB);
                        drawScenePropertyRow<Vector3>(sceneProject, "ambient_equator_color", "Equator Color", ScenePropertyInputType::ColorRGB);
                        drawScenePropertyRow<Vector3>(sceneProject, "ambient_ground_color", "Ground Color", ScenePropertyInputType::ColorRGB);
                    } else {
                        drawScenePropertyRow<Vector3>(sceneProject, "global_illumination_color", "Ambient Color", ScenePropertyInputType::ColorRGB);
                        drawScenePropertyRow<float>(sceneProject, "global_illumination_intensity", "Intensity", ScenePropertyInputType::SliderFloat, -1.0f, 0.0f, 1.0f);
                    }

                    ImGui::EndTable();
                }

                ImGui::SeparatorText("Lights");

                if (ImGui::BeginTable("scene_lights_table", 2, tableFlags)) {
                    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Max Lights Per Object"));
                    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

                    drawScenePropertyRow<int>(sceneProject, "max_lights_per_object", "Max Lights Per Object", ScenePropertyInputType::DragInt, -1.0f, 1.0f, 16.0f,
                        "How many lights each object is lit by (1-16). The scene can have any number of lights: each object "
                        "takes the ones that reach it and give it the most light, and the others reaching it are folded into "
                        "its ambient light (spherical harmonics), so they still brighten it without popping. More costs more "
                        "per lit pixel; 4, 8 and 16 are the shader tiers.");
                    drawScenePropertyRow<LitQuality>(sceneProject, "lit_quality", "Lit Quality", ScenePropertyInputType::Combo, 7 * ImGui::GetFontSize(), 0.0f, 1.0f,
                        "How the built-in Lit shades (and forks of it):\n"
                        "- Standard: as it always has\n"
                        "- High: specular anti-aliasing (no shimmering highlights on dense normal maps or fine curves) and the "
                        "energy rough metals lose under direct lights given back. A few percent more per lit pixel.\n"
                        "New scenes are High; a scene saved before Lit Quality existed loads as Standard.");
                    drawPhysicalLightExposureRow(sceneProject);

                    ImGui::EndTable();
                }

                ImGui::SeparatorText("Shadows");
                drawSceneShadows(sceneProject);

                ImGui::SeparatorText("Mesh Detail (LOD)");

                if (ImGui::BeginTable("scene_lod_settings_table", 2, tableFlags)) {
                    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Cross-fade Duration"));
                    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

                    drawScenePropertyRow<bool>(sceneProject, "mesh_lod_enabled", "Enabled", ScenePropertyInputType::Checkbox, -1.0f, 0.0f, 1.0f,
                        "Draw simplified versions of meshes when their detail no longer shows on screen. Off: every mesh draws at full detail and no levels are built.");
                    if (jasperengine::editor::Catalog::getSceneProperty<bool>(sceneProject->scene, "mesh_lod_enabled")) {
                        drawScenePropertyRow<float>(sceneProject, "mesh_lod_threshold", "Threshold", ScenePropertyInputType::SliderFloat, -1.0f, 0.25f, 8.0f,
                            "Screen pixels of geometric error a simplified mesh may show. Lower keeps more detail.");
                        drawScenePropertyRow<bool>(sceneProject, "mesh_lod_cross_fade", "Cross Fade", ScenePropertyInputType::Checkbox, -1.0f, 0.0f, 1.0f,
                            "Blend between detail levels with a short dithered fade instead of switching at once: fading objects draw twice for the duration. "
                            "Off: no fade shaders are built or shipped.");
                        if (jasperengine::editor::Catalog::getSceneProperty<bool>(sceneProject->scene, "mesh_lod_cross_fade")) {
                            drawScenePropertyRow<float>(sceneProject, "mesh_lod_cross_fade_duration", "Cross-fade Duration", ScenePropertyInputType::SliderFloat, -1.0f, 0.05f, 2.0f,
                                "Seconds a level change fades over (Unity's LODGroup.crossFadeAnimationDuration): fading objects draw twice for the duration.");
                        }
                    }

                    ImGui::EndTable();
                }

                ImGui::SeparatorText("Depth Prepass");

                if (ImGui::BeginTable("scene_prepass_settings_table", 2, tableFlags)) {
                    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Enabled"));
                    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

                    drawScenePropertyRow<bool>(sceneProject, "depth_prepass_enabled", "Enabled", ScenePropertyInputType::Checkbox, -1.0f, 0.0f, 1.0f,
                        "Write depth before the opaque color pass so each pixel is shaded once. Pays off with heavy overdraw (dense foliage); costs an extra geometry pass.");

                    ImGui::EndTable();
                }

                ImGui::SeparatorText("Scene Color");

                if (ImGui::BeginTable("scene_color_settings_table", 2, tableFlags)) {
                    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("In Use"));
                    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

                    const float sceneColorScaleComboWidth = ImGui::CalcTextSize("Half").x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f;
                    drawScenePropertyRow<SceneColorScale>(sceneProject, "scene_color_scale", "Scale", ScenePropertyInputType::Combo, sceneColorScaleComboWidth, 0.0f, 1.0f,
                        "Resolution of the copy of the opaque scene and sky that shaders reading the scene colour (glass, heat haze, refraction) sample, taken once per camera pass that draws such a shader. "
                        "Half (default): a quarter of the pixels to copy and keep, slightly blurred (each texel averages 2x2 pixels), right for distortion and on mobile. "
                        "Full: sharp, for clear glass seen up close, at four times the copy's bandwidth and memory.");

                    // what the last frame made for the draws reading the scene (depth too: no table of its own)
                    const uint32_t sceneInputsInUse = jasperengine::editor::Catalog::getSceneInputsInUse(sceneProject->scene);
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextUnformatted("In Use");
                    ImGui::TableSetColumnIndex(1);
                    if (sceneInputsInUse) {
                        const std::string label = jasperengine::editor::Catalog::getSceneInputsLabel(sceneInputsInUse);
                        ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_GAUGE_HIGH " %c%s", (char)std::toupper((unsigned char)label[0]), label.c_str() + 1);
                    } else {
                        ImGui::TextDisabled("None");
                    }
                    if (ImGui::IsItemHovered()) {
                        const std::string help = sceneInputsInUse
                            ? "What the last frame made for the shaders reading the scene " + jasperengine::editor::Catalog::getSceneInputsLabel(sceneInputsInUse) +
                              " in the cameras and views drawing one: " + jasperengine::editor::Catalog::getSceneInputsCost(sceneInputsInUse, true) + "."
                            : std::string("What the last frame made for shaders reading the scene depth or colour: nothing, no visible draw reads them, so they cost nothing.");
                        ImGui::BeginTooltip();
                        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
                        ImGui::TextUnformatted(help.c_str());
                        ImGui::PopTextWrapPos();
                        ImGui::EndTooltip();
                    }

                    ImGui::EndTable();
                }

                drawScenePlanarReflections(sceneProject, tableFlags);
                drawSceneWaterWakes(sceneProject, tableFlags);
            }

            drawSceneSSAO(sceneProject, tableFlags);

            if (currentLightState != LightState::OFF) {
                ImGui::SeparatorText("Reflections (SSR)");

                if (ImGui::BeginTable("scene_ssr_settings_table", 2, tableFlags)) {
                    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Max Distance"));
                    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

                    drawScenePropertyRow<bool>(sceneProject, "ssr_enabled", "Enabled", ScenePropertyInputType::Checkbox);

                    if (jasperengine::editor::Catalog::getSceneProperty<bool>(sceneProject->scene, "ssr_enabled")) {
                        drawScenePropertyRow<float>(sceneProject, "ssr_max_distance", "Max Distance", ScenePropertyInputType::SliderFloat, -1.0f, 1.0f, 50.0f);
                        drawScenePropertyRow<float>(sceneProject, "ssr_thickness", "Thickness", ScenePropertyInputType::SliderFloat, -1.0f, 0.05f, 4.0f);
                        drawScenePropertyRow<float>(sceneProject, "ssr_intensity", "Intensity", ScenePropertyInputType::SliderFloat, -1.0f, 0.0f, 2.0f);
                        drawScenePropertyRow<float>(sceneProject, "ssr_blur", "Glossy Blur", ScenePropertyInputType::SliderFloat, -1.0f, 0.0f, 1.0f);

                        // Debug View: visualize the SSR G-buffer channels (centralized in the composite)
                        {
                            const char* ssrDebugNames[] = { "Off", "Reflection", "Normal", "Roughness", "Metallic", "Albedo",
                                                            "Environment Specular", "Reflection Source", "Occlusion" };
                            int debugMode = jasperengine::editor::Catalog::getSceneProperty<int>(sceneProject->scene, "ssr_debug_mode");
                            int debugModeDefault = jasperengine::editor::Catalog::getScenePropertyDefault<int>("ssr_debug_mode");
                            ImGui::TableNextRow();
                            ImGui::TableSetColumnIndex(0);
                            ImGui::Text("Debug View");
                            if (debugMode != debugModeDefault) {
                                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2, ImGui::GetStyle().ItemSpacing.y));
                                ImGui::SameLine();
                                ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
                                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, ImGui::GetStyle().FramePadding.y));
                                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
                                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
                                if (ImGui::Button(ICON_FA_ROTATE_LEFT"##reset_ssr_debug_mode")) {
                                    Command* resetCmd = new ScenePropertyCmd<int>(project, sceneProject->id, "ssr_debug_mode", debugModeDefault);
                                    CommandHandle::get(sceneProject->id)->addCommandNoMerge(resetCmd);
                                }
                                ImGui::PopStyleColor(2);
                                ImGui::PopStyleVar(3);
                            }
                            ImGui::TableSetColumnIndex(1);
                            ImGui::SetNextItemWidth(8 * ImGui::GetFontSize());
                            if (ImGui::Combo("##ssr_debug_mode", &debugMode, ssrDebugNames, IM_ARRAYSIZE(ssrDebugNames))) {
                                Command* cmd = new ScenePropertyCmd<int>(project, sceneProject->id, "ssr_debug_mode", debugMode);
                                CommandHandle::get(sceneProject->id)->addCommand(cmd);
                            }
                            ImGui::SetItemTooltip("Reflection Source colours what SSR swaps against: blue the sky, red/green/yellow/cyan "
                                                  "a reflection probe's slot, orange a probe without a slot (no SSR), grey the ambient, "
                                                  "magenta added only, black none. Occlusion shows what the swap is weighed by.");
                        }
                    }

                    ImGui::EndTable();
                }
            }

            if (sceneProject->sceneType != SceneType::SCENE_UI) {
                ImGui::SeparatorText("Physics");

                if (ImGui::BeginTable("scene_physics_table", 2, tableFlags)) {
                    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Max Rotation Per Step"));
                    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

                    // S96: a physics world setting's row (physicsWorldSettingFields), one undo step each
                    auto physicsWorldRow = [&](const PhysicsWorldSettingField& field) {
                        switch (field.type) {
                            case PhysicsWorldSettingField::Type::Float:
                                drawScenePropertyRow<float>(sceneProject, field.snakeName, field.label, ScenePropertyInputType::DragFloat,
                                                            6 * ImGui::GetFontSize(), field.minValue, field.maxValue, field.help);
                                break;
                            case PhysicsWorldSettingField::Type::Int:
                                drawScenePropertyRow<int>(sceneProject, field.snakeName, field.label, ScenePropertyInputType::DragInt,
                                                          6 * ImGui::GetFontSize(), field.minValue, field.maxValue, field.help);
                                break;
                            case PhysicsWorldSettingField::Type::Bool:
                                drawScenePropertyRow<bool>(sceneProject, field.snakeName, field.label, ScenePropertyInputType::Checkbox,
                                                           -1.0f, 0.0f, 1.0f, field.help);
                                break;
                        }
                    };
                    // the solver tuning of a world, folded: its defaults are what most games want
                    auto physicsWorldFoldout = [&](bool is3D) {
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        const bool open = ImGui::TreeNodeEx(is3D ? "World##physics_3d_world" : "World##physics_2d_world", ImGuiTreeNodeFlags_SpanAvailWidth);
                        ImGui::SetItemTooltip("The solver's tuning (Unity's Physics settings): iterations, bounce and sleep thresholds, stiffness");
                        if (!open) return;
                        for (const PhysicsWorldSettingField& field : physicsWorldSettingFields()) {
                            if (field.is3D == is3D && field.advanced) physicsWorldRow(field);
                        }
                        ImGui::TreePop();
                    };

                    if (sceneProject->sceneType == SceneType::SCENE_3D) {
                        drawScenePropertyRow<Vector3>(sceneProject, "physics_gravity_3d", "Gravity", ScenePropertyInputType::DragFloat, -1.0f, 0.0f, 1.0f,
                            "Gravity applied to 3D physics bodies (meters/s^2).");
                    } else {
                        drawScenePropertyRow<Vector2>(sceneProject, "physics_gravity_2d", "Gravity", ScenePropertyInputType::DragFloat, -1.0f, 0.0f, 1.0f,
                            "Gravity applied to 2D physics bodies (meters/s^2).");
                    }
                    drawScenePropertyRow<bool>(sceneProject, "physics_interpolation", "Interpolate", ScenePropertyInputType::Checkbox, -1.0f, 0.0f, 1.0f,
                        "Draws bodies between their last two fixed steps, so they move smoothly at any frame rate (a frame behind the simulation by up to one step). Bodies moved by a script or an animation keep the pose they were given.");
                    if (sceneProject->sceneType != SceneType::SCENE_3D) {
                        drawScenePropertyRow<int>(sceneProject, "physics_2d_sub_steps", "Sub Steps", ScenePropertyInputType::DragInt, 6 * ImGui::GetFontSize(), 1.0f, 16.0f,
                            "Box2D solver sub-steps of each fixed step (1-16, default 4). More sub-steps make joint chains, stacks and stiff springs steadier, at a cost.");
                        for (const PhysicsWorldSettingField& field : physicsWorldSettingFields()) {
                            if (!field.is3D && !field.advanced) physicsWorldRow(field);
                        }
                        physicsWorldFoldout(false);
                    } else {
                        physicsWorldFoldout(true);
                    }

                    ImGui::EndTable();
                }
            }

            // S95 REQ-13: the fixed step while this is the main scene (Project Settings > Time otherwise)
            ImGui::SeparatorText("Time");

            if (ImGui::BeginTable("scene_time_table", 2, tableFlags)) {
                ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Fixed Timestep"));
                ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

                float step = Catalog::getSceneProperty<float>(sceneProject->scene, "fixed_timestep");
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::Text("Fixed Timestep");
                if (step != 0.0f) {
                    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2, ImGui::GetStyle().ItemSpacing.y));
                    ImGui::SameLine();
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, ImGui::GetStyle().FramePadding.y));
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
                    if (ImGui::Button(ICON_FA_ROTATE_LEFT"##reset_fixed_timestep")) {
                        CommandHandle::get(sceneProject->id)->addCommandNoMerge(new ScenePropertyCmd<float>(project, sceneProject->id, "fixed_timestep", 0.0f));
                    }
                    ImGui::PopStyleColor(2);
                    ImGui::PopStyleVar(3);
                }
                ImGui::TableSetColumnIndex(1);
                ImGui::SetNextItemWidth(5 * ImGui::GetFontSize());
                if (ImGui::InputFloat("##fixed_timestep", &step, 0.0f, 0.0f, "%.4f s")) {
                    step = step <= 0.0f ? 0.0f : std::clamp(step, (float)Project::minFixedTimestep, (float)Project::maxFixedTimestep);
                    CommandHandle::get(sceneProject->id)->addCommand(new ScenePropertyCmd<float>(project, sceneProject->id, "fixed_timestep", step));
                }
                if (step == 0.0f) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("Project's");
                }
                ImGui::SetItemTooltip("Seconds per fixed step (onFixedUpdate, physics) while this is the main scene: a load into it "
                                      "applies it, a load into a scene without one brings Project Settings > Time back. 0 = the project's.");

                ImGui::EndTable();
            }

            // the UI's own space: a UI scene's native UI and every scene's screen HTML documents
            ImGui::SeparatorText("Canvas Scaler");

            if (ImGui::BeginTable("scene_canvas_scaler_table", 2, tableFlags)) {
                ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Reference Resolution"));
                ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

                using jasperengine::editor::SceneCanvasScaler;
                const SceneCanvasScaler scaler = jasperengine::editor::Catalog::getSceneProperty<SceneCanvasScaler>(sceneProject->scene, "canvas_scaler");

                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("Use Project Default");
                ImGui::SetItemTooltip("Project Settings > Graphics > UI Scale applies. Off: this scene's own Canvas Scaler.");
                ImGui::TableSetColumnIndex(1);
                bool useDefault = scaler.useProjectDefault;
                if (ImGui::Checkbox("##canvas_scaler_default", &useDefault)) {
                    SceneCanvasScaler changed = scaler;
                    changed.useProjectDefault = useDefault;
                    // the scene's own settings start from the project's
                    if (!useDefault && scaler.settings == CanvasScalerSettings())
                        changed.settings = project->getUIScale();
                    Command* cmd = new ScenePropertyCmd<SceneCanvasScaler>(project, sceneProject->id, "canvas_scaler", changed);
                    CommandHandle::get(sceneProject->id)->addCommandNoMerge(cmd);
                }
                if (useDefault) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", canvasScalerModeLabel(project->getUIScale().mode));
                } else {
                    CanvasScalerSettings edited = scaler.settings;
                    bool editFinished = false;
                    if (drawCanvasScalerFields("##scene_canvas_scaler", edited, &editFinished)) {
                        SceneCanvasScaler changed = scaler;
                        changed.settings = edited;
                        cmd = new ScenePropertyCmd<SceneCanvasScaler>(project, sceneProject->id, "canvas_scaler", changed);
                        CommandHandle::get(sceneProject->id)->addCommand(cmd);
                    }
                    // a drag is one undo step
                    if (editFinished && cmd) {
                        cmd->setNoMerge();
                        cmd = nullptr;
                    }
                }

                const CanvasScalerSettings& effective = useDefault ? project->getUIScale() : scaler.settings;
                if (effective.mode != UIScaleMode::FollowGameCanvas) {
                    float viewWidth = 0.0f, viewHeight = 0.0f, dpi = 0.0f;
                    project->getEditViewSize(viewWidth, viewHeight, dpi);
                    int gameCanvasWidth = 0, gameCanvasHeight = 0;
                    Rect viewRect;
                    Engine::computeViewLayout((int)viewWidth, (int)viewHeight, (int)project->getCanvasWidth(), (int)project->getCanvasHeight(),
                                              project->getScalingMode(), gameCanvasWidth, gameCanvasHeight, viewRect);
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextDisabled("%s", canvasScalerPreview(effective, viewRect.getWidth(), viewRect.getHeight(),
                                                                  (float)gameCanvasWidth, (float)gameCanvasHeight, dpi).c_str());
                    ImGui::SetItemTooltip("For the Game view's current resolution; the Scene view lays the UI out at this size.");
                }

                ImGui::EndTable();
            }

            // every scene type: its screen documents and the String Tables of its texts
            drawSceneHtmlUi(sceneProject, tableFlags);
            drawSceneStringTablesRows(project, sceneProject, tableFlags);

            ImGui::SeparatorText("Fixed Resolution");
            // R4: a Pixel Perfect Camera on the main camera drives the target instead
            if (const std::string note = pixelart::fixedResolutionNote(sceneProject); !note.empty())
                ImGui::TextDisabled("%s", note.c_str());

            if (ImGui::BeginTable("scene_fixed_resolution_table", 2, tableFlags)) {
                ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, getLabelSize("Enabled"));
                ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

                drawScenePropertyRow<bool>(sceneProject, "fixed_resolution_enabled", "Enabled", ScenePropertyInputType::Checkbox, -1.0f, 0.0f, 1.0f,
                    "Renders the main camera at a fixed resolution and upscales it to the view.\n"
                    "Applies only in play mode and when this scene is the main scene; layer\n"
                    "scenes stay at native resolution on top. Letterbox/crop still follows the\n"
                    "project canvas and scaling mode.");

                if (jasperengine::editor::Catalog::getSceneProperty<bool>(sceneProject->scene, "fixed_resolution_enabled")) {
                    drawScenePropertyRow<int>(sceneProject, "fixed_resolution_width", "Width", ScenePropertyInputType::DragInt, 6 * ImGui::GetFontSize(), 1.0f, 8192.0f);
                    drawScenePropertyRow<int>(sceneProject, "fixed_resolution_height", "Height", ScenePropertyInputType::DragInt, 6 * ImGui::GetFontSize(), 1.0f, 8192.0f);
                    drawScenePropertyRow<TextureFilter>(sceneProject, "fixed_resolution_filter", "Filter", ScenePropertyInputType::Combo, 7 * ImGui::GetFontSize(), 0.0f, 1.0f,
                        "How the low-resolution image is sampled when upscaled:\n"
                        "- Nearest: crisp pixels (pixel-art look)\n"
                        "- Linear: smooth interpolation");
                }

                ImGui::EndTable();
            }

            // The engine's post-processing of the main camera (effects, presets, cost), then the
            // ordered user passes run after the scene color (and SSR) pass: each one a library
            // post-process shader or a fork whose uniforms become rows here.
            if (sceneProject->sceneType != SceneType::SCENE_UI) {
                ImGui::SeparatorText("Post-processing");
                drawScenePostProcessing(sceneProject);
                ImGui::Spacing();
                ImGui::SeparatorText("Custom Passes");
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextDisabled("Fullscreen shaders of the library or your own, run in order after the scene is drawn (before "
                                    "the uber pass): each costs one more pass at the scene's resolution.");
                ImGui::PopTextWrapPos();
                drawScenePostProcess(sceneProject);
            }

            // Scene default shaders: used by components of each type whose customShader is
            // empty (priority: component shader > scene default > built-in).
            ImGui::SeparatorText("Default Shaders");

            // each type in a table of its own, with the properties of a set default under it:
            // the scene's values, inherited by the objects without a shader of their own
            if (sceneProject->sceneType != SceneType::SCENE_UI) {
                drawSceneDefaultShader(sceneProject, ShaderType::MESH, "default_mesh_shader", "Mesh");
                if (sceneProject->sceneType == SceneType::SCENE_3D)
                    drawSceneDefaultShader(sceneProject, ShaderType::SKYBOX, "default_sky_shader", "Skybox");
            }
            drawSceneDefaultShader(sceneProject, ShaderType::UI, "default_ui_shader", "UI");
            if (sceneProject->sceneType != SceneType::SCENE_UI) {
                drawSceneDefaultShader(sceneProject, ShaderType::POINTS, "default_points_shader", "Points");
                drawSceneDefaultShader(sceneProject, ShaderType::LINES, "default_lines_shader", "Lines");
            }
        }

        thumbnailTextures.clear();
    }

    // Clean up unused material renders
    for (auto it = materialRenders.begin(); it != materialRenders.end(); ) {
        if (usedPreviewIds.find(it->first) == usedPreviewIds.end()) {
            if (!Engine::isSceneRunning(it->second.getScene())){
                it = materialRenders.erase(it);
            } else {
                // Its one-shot render is still queued (a frame that drew nothing, e.g. a
                // minimized window): drop it on a later frame. Without advancing here the
                // loop never ended and froze the editor.
                ++it;
            }
        } else {
            ++it;
        }
    }

    // Clean up unused direction renders
    for (auto it = directionRenders.begin(); it != directionRenders.end(); ) {
        if (usedPreviewIds.find(it->first) == usedPreviewIds.end()) {
            if (!Engine::isSceneRunning(it->second.getScene())){
                it = directionRenders.erase(it);
            } else {
                // Its one-shot render is still queued (a frame that drew nothing, e.g. a
                // minimized window): drop it on a later frame. Without advancing here the
                // loop never ended and froze the editor.
                ++it;
            }
        } else {
            ++it;
        }
    }
    usedPreviewIds.clear();

    scriptCreateDialog.show();
    shaderForkDialog.show();
    RagdollWizardDialog::instance().show();
    textureSlicerToolDialog.show();

    ImGui::End();

    if (wasOpen && !windowOpen) {
        setOpen(false);
    }
}

// ---------------------------------------------------------------- Grid and Tilemap Layer (S50)
// The Grid and Tilemap Layer Inspectors, and the legacy Free Tilemap's conversion (docs/specs/
// S50-grid-tilemap.md R68, R69, R72). Their component fields are drawn from their reflection
// tables through propertyRow (undo, prefab overrides, multi-edit come with it); the layer list,
// the import rows and the buttons are single-selection.

// (here, not in a unit of their own: every Inspector unit includes the Mesh component through
// InspectorWindow.h, and one more would rebuild with it: tools/check_fanout.py)
