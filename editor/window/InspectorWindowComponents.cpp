// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "InspectorWindowHelpers.h"

#include "util/CppIdentifier.h"
#include "util/TextFit.h"
#include "lighting/ExtractSun.h"
#include "component/RectTransformComponent.h"
#include "subsystem/UISystem.h"
#include "component/TilemapComponent.h"
#include "component/InputFieldComponent.h"
#include "component/LayoutGroupComponent.h"
#include "component/TextEffectComponent.h"
#include "component/TextComponent.h"
#include "component/TextMeshComponent.h"
#include "component/TitleArtRendererComponent.h"
#include "EditorModal.h"
#include "InspectorWindow.h"
#include "window/SoundBrowserWindow.h"
#include "reflect/Reflect.h"
#include "reflect/Enums.h"
#include "script/ScriptRuntime.h"
#include "imgui_internal.h"
#include "util/Util.h"
#include "util/FileDialogs.h"
#include "script/ScriptScheduler.h"
#include "util/FileUtils.h"
#include "window/CodeEditor.h"
#include "window/ScriptValueEditor.h"
#include "component/ButtonComponent.h"
#include "util/UIProbe.h"
#include "util/ScriptFieldInfo.h"
#include "component/ScriptComponent.h"
#include "external/IconsFontAwesome6.h"
#include "command/CommandHandle.h"
#include "command/type/PropertyCmd.h"
#include "command/type/MultiPropertyCmd.h"
#include "command/type/CreateEntityCmd.h"
#include "component/AudioSourceComponent.h"
#include "App.h"
#include "Backend.h"
#include "Theme.h"
#include "Platform.h"
#include "Screen.h"
#include "window/DeviceProfiles.h"
#include "audio/AudioMixer.h"
#include "component/ActionComponent.h"
#include "component/AudioSnapshotComponent.h"
#include "util/ProjectUtils.h"
#include "Out.h"
#include "subsystem/AudioSystem.h"
#include "pose/PoseAnimatorRuntime.h"
#include "pose/PoseInspectorHooks.h"
#include "window/InspectorVatBake.h"
#include "command/CommandHistory.h"
#include "soloud.h"
#include "soloud_wav.h"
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
#include "component/ImageComponent.h"
#include "component/UIComponent.h"
#include "component/TextComponent.h"
#include "component/LightComponent.h"
#include "component/PoseAnimatorComponent.h"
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
#include <variant>
#include <vector>

using namespace jasperengine;

bool editor::InspectorWindow::ensureSoundPreviewInitialized() {
    SoundPreviewRuntime& ap = soundPreviewRuntime;
    if (!AudioSystem::init()) {
        ap.error = "Failed to initialize audio preview output.";
        return false;
    }

    return true;
}

void editor::InspectorWindow::stopSoundPreview(bool unload) {
    SoundPreviewRuntime& ap = soundPreviewRuntime;
    if (ap.handle != 0) {
        AudioSystem::getSoloud().stop(ap.handle);
    }

    ap.active = false;
    ap.playing = false;
    ap.handle = 0;
    ap.time = 0.0;

    if (unload) {
        ap.loaded = false;
        ap.filename.clear();
        ap.length = 0.0;
        ap.entity = NULL_ENTITY;
        ap.sceneId = 0;
    }
}

void editor::InspectorWindow::applySoundPreviewSettings(const AudioSourceComponent& audio) {
    SoundPreviewRuntime& ap = soundPreviewRuntime;
    if (!ap.active || ap.handle == 0) {
        return;
    }

    SoLoud::Soloud& soloud = AudioSystem::getSoloud();
    soloud.setVolume(ap.handle, static_cast<float>(audio.volume));
    soloud.setRelativePlaySpeed(ap.handle, audio.speed);
    soloud.setPan(ap.handle, audio.pan);
    // Preview should always terminate even if the runtime sound is configured to loop.
    soloud.setLooping(ap.handle, false);
    soloud.setLoopPoint(ap.handle, audio.loopingPoint);
    soloud.setProtectVoice(ap.handle, audio.protectVoice);
    soloud.setInaudibleBehavior(ap.handle, audio.inaudibleBehaviorMustTick, audio.inaudibleBehaviorKill);
}

bool editor::InspectorWindow::loadSoundPreview(SceneProject* sceneProject, Entity entity, const AudioSourceComponent& audio) {
    SoundPreviewRuntime& ap = soundPreviewRuntime;
    if (audio.filename.empty()) {
        ap.error = "Select an audio clip before previewing.";
        return false;
    }

    if (!ensureSoundPreviewInitialized()) {
        return false;
    }

    if (ap.loaded && ap.sceneId == sceneProject->id && ap.entity == entity && ap.filename == audio.filename) {
        return true;
    }

    stopSoundPreview(true);

    std::filesystem::path audioPath = project->resolveAssetPath(audio.filename);
    SoLoud::result result = ap.sample.load(audioPath.string().c_str());
    if (result != SoLoud::SOLOUD_ERRORS::SO_NO_ERROR) {
        ap.error = "Failed to load audio preview file:\n" + audioPath.string();
        return false;
    }

    ap.sample.setVolume(1.0f);
    ap.loaded = true;
    ap.sceneId = sceneProject->id;
    ap.entity = entity;
    ap.filename = audio.filename;
    ap.length = ap.sample.getLength();
    ap.error.clear();

    return true;
}

// the preview plays through the source's mixer group (its id, else its name; Master when neither is in the mixer)
static unsigned int playPreviewVoice(SoLoud::AudioSource& sample, const AudioSourceComponent& audio) {
    std::string group = audio.outputGroup.empty() ? "" : AudioMixer::findGroupId(audio.outputGroup);
    if (!audio.outputGroupName.empty()) {
        const std::string byName = AudioMixer::findGroupId(audio.outputGroupName);
        if (!byName.empty()) group = byName;
    }
    const unsigned int handle = AudioMixer::play(group, sample, false, Vector3(0, 0, 0), static_cast<float>(audio.volume), false, 0.0);
    return handle;
}

bool editor::InspectorWindow::startSoundPreview(SceneProject* sceneProject, Entity entity, const AudioSourceComponent& audio) {
    if (!loadSoundPreview(sceneProject, entity, audio)) {
        return false;
    }

    SoundPreviewRuntime& ap = soundPreviewRuntime;
    if (ap.active && ap.handle != 0) {
        AudioSystem::getSoloud().setPause(ap.handle, false);
        ap.playing = true;
        applySoundPreviewSettings(audio);
        return true;
    }

    ap.handle = playPreviewVoice(ap.sample, audio);
    if (ap.handle == 0) {
        ap.error = "Failed to start audio preview.";
        return false;
    }

    ap.active = true;
    ap.playing = true;
    ap.time = 0.0;
    applySoundPreviewSettings(audio);
    AudioSystem::getSoloud().setPause(ap.handle, false);

    return true;
}

void editor::InspectorWindow::pauseSoundPreview() {
    SoundPreviewRuntime& ap = soundPreviewRuntime;
    if (!ap.active || ap.handle == 0) {
        return;
    }

    AudioSystem::getSoloud().setPause(ap.handle, true);
    ap.playing = false;
}

bool editor::InspectorWindow::seekSoundPreview(SceneProject* sceneProject, Entity entity, const AudioSourceComponent& audio, double time) {
    if (!loadSoundPreview(sceneProject, entity, audio)) {
        return false;
    }

    SoundPreviewRuntime& ap = soundPreviewRuntime;
    bool shouldKeepPlaying = ap.active && ap.playing;
    if (!ap.active || ap.handle == 0) {
        ap.handle = playPreviewVoice(ap.sample, audio);
        if (ap.handle == 0) {
            ap.error = "Failed to start audio preview.";
            return false;
        }
        ap.active = true;
        ap.playing = false;
        shouldKeepPlaying = false;
    }

    SoLoud::Soloud& soloud = AudioSystem::getSoloud();
    SoLoud::result result = soloud.seek(ap.handle, time);
    if (result != SoLoud::SOLOUD_ERRORS::SO_NO_ERROR) {
        ap.error = "Failed to seek audio preview.";
        return false;
    }

    ap.time = time;
    ap.playing = shouldKeepPlaying;
    soloud.setPause(ap.handle, !shouldKeepPlaying);
    applySoundPreviewSettings(audio);

    return true;
}

void editor::InspectorWindow::updateSoundPreview(const AudioSourceComponent& audio) {
    SoundPreviewRuntime& ap = soundPreviewRuntime;
    if (!ap.active || ap.handle == 0) {
        return;
    }

    SoLoud::Soloud& soloud = AudioSystem::getSoloud();
    if (!soloud.isValidVoiceHandle(ap.handle)) {
        stopSoundPreview();
        return;
    }

    applySoundPreviewSettings(audio);
    ap.time = soloud.getStreamPosition(ap.handle);
}

void editor::InspectorWindow::dragDropResourcesFont(ComponentType cpType, std::string id, size_t slot, SceneProject* sceneProject, std::vector<Entity> entities){
    // Block DnD while playing for non-script components
    if (sceneProject && sceneProject->playState != ScenePlayState::STOPPED) {
        return;
    }

    if (ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_Disabled) {
        return;
    }

    const std::string slotId = id + "#" + std::to_string(slot);

    auto markTextDirty = [sceneProject, cpType](Entity entity){
        if (cpType == ComponentType::TextComponent){
            sceneProject->scene->getComponent<TextComponent>(entity).needReloadAtlas = true;
            sceneProject->scene->getComponent<TextComponent>(entity).needUpdateText = true;
        }
    };

    if (ImGui::BeginDragDropTarget()){

        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files", ImGuiDragDropFlags_AcceptBeforeDelivery)) {
            std::vector<std::string> receivedStrings = editor::Util::getStringsFromPayload(payload);
            if (receivedStrings.size() > 0){
                const bool insideAssets = project->isInsideAssetsPath(receivedStrings[0]);
                const std::string droppedRelativePath = editor::inspectorwindow::droppedAssetPath(project, receivedStrings[0], insideAssets);

                bool isFont = Util::isFontFile(droppedRelativePath);

                if (isFont) {
                    if (!hasFontDrag.count(slotId)){
                        hasFontDrag.insert(slotId);
                        for (Entity& entity : entities){
                            FontArray* valueRef = Catalog::getPropertyRef<FontArray>(sceneProject->scene, entity, cpType, id);
                            if (!valueRef)
                                continue;
                            originalFont[slotId][entity] = *valueRef;
                            if ((*valueRef)[slot] != droppedRelativePath){
                                (*valueRef)[slot] = droppedRelativePath;
                                markTextDirty(entity);
                            }
                        }
                    }
                    if (payload->IsDelivery()){
                        for (Entity& entity : entities){
                            FontArray* valueRef = Catalog::getPropertyRef<FontArray>(sceneProject->scene, entity, cpType, id);
                            if (!valueRef)
                                continue;
                            *valueRef = originalFont[slotId][entity];
                            if (!insideAssets){
                                markTextDirty(entity);
                                continue;
                            }
                            FontArray newValue = originalFont[slotId][entity];
                            newValue[slot] = droppedRelativePath;
                            cmd = new PropertyCmd<FontArray>(project, sceneProject->id, entity, cpType, id, newValue);
                            CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
                            if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)){
                                finishProperty = true;
                            }
                        }

                        if (!insideAssets){
                            Backend::getApp().registerOutsideAssetsAlert(receivedStrings[0]);
                        }

                        ImGui::SetWindowFocus(InspectorWindow::WINDOW_NAME);
                        hasFontDrag.erase(slotId);
                        originalFont.erase(slotId);
                    }
                }
            }
        }
        ImGui::EndDragDropTarget();
    }else{
        if (hasFontDrag.count(slotId)){
            for (Entity& entity : entities){
                FontArray* valueRef = Catalog::getPropertyRef<FontArray>(sceneProject->scene, entity, cpType, id);
                if (!valueRef)
                    continue;
                if (*valueRef != originalFont[slotId][entity]){
                    *valueRef = originalFont[slotId][entity];
                    markTextDirty(entity);
                }
            }

            hasFontDrag.erase(slotId);
            originalFont.erase(slotId);
        }
    }
}

// The Catalog property is the whole array, so a slot edit commits a modified copy of it
void editor::InspectorWindow::setFontSlot(ComponentType cpType, const std::string& id, size_t slot, const std::string& path, SceneProject* sceneProject, std::vector<Entity>& entities, std::function<void()> onValueChanged){
    for (Entity& entity : entities){
        FontArray* valueRef = Catalog::getPropertyRef<FontArray>(sceneProject->scene, entity, cpType, id);
        if (!valueRef || (*valueRef)[slot] == path)
            continue;

        FontArray newValue = *valueRef;
        newValue[slot] = path;

        cmd = new PropertyCmd<FontArray>(project, sceneProject->id, entity, cpType, id, newValue, onValueChanged);
        CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
        finishProperty = true;
    }
}

void editor::InspectorWindow::drawFontSlot(ComponentType cpType, const std::string& id, size_t slot, bool dif, const FontArray& value, SceneProject* sceneProject, std::vector<Entity>& entities, std::function<void()> onValueChanged, float width, const std::function<void(const ImVec2&)>& extraButton){
    ImGui::BeginGroup();
    ImGui::PushID(("font_" + id + "_" + std::to_string(slot)).c_str());

    ImGui::PushStyleColor(ImGuiCol_ChildBg, Theme::Colors::filenameLabel);

    // reserve room for the action buttons, with one gap between each item and a trailing one
    ImVec2 fontButtonSize = ImGui::CalcItemSize(ImVec2(0, 0), ImGui::GetFrameHeight(), ImGui::GetFrameHeight());
    int fontButtonCount = extraButton ? 3 : 2;
    float fontButtonsReserve = fontButtonSize.x * fontButtonCount + ImGui::GetStyle().ItemSpacing.x * (fontButtonCount + 1);

    // a fill width cannot be measured by an auto sized window, those pass an explicit one
    float frameWidth = (width > 0.0f) ? std::max(1.0f, width - fontButtonsReserve) : -fontButtonsReserve;

    ImGui::BeginChild("fontframe", ImVec2(frameWidth, ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.y * 2),
        false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    std::string fontName = value[slot];
    std::error_code ec;
    if (std::filesystem::exists(fontName, ec)) {
        fontName = std::filesystem::path(fontName).filename().string();
    }
    if (fontName.empty()) {
        // the main slot's default: Project Settings > UI > Default Font (#984), else the engine font
        const std::string& projectDefault = project->getUIDefaultFont();
        fontName = (slot != 0) ? "< Not set >"
                 : projectDefault.empty() ? "< Default >"
                 : "Default (" + FileUtils::pathToUtf8(FileUtils::pathFromUtf8(projectDefault).filename()) + ")";
    }

    float textWidth = ImGui::CalcTextSize(fontName.c_str()).x;
    float availWidth = ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorPosX(availWidth - textWidth - 2);
    ImGui::SetCursorPosY(ImGui::GetStyle().FramePadding.y);
    if (dif)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::Text("%s", fontName.c_str());
    if (dif)
        ImGui::PopStyleColor();

    ImGui::EndChild();
    if (!value[slot].empty()){
        ImGui::SetItemTooltip("%s", value[slot].c_str());
    }

    ImGui::PopStyleColor();

    ImGui::SameLine();

    // no horizontal frame padding so the icons fit centered in the square buttons
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, ImGui::GetStyle().FramePadding.y));

    if (ImGui::Button(ICON_FA_FOLDER_OPEN, fontButtonSize)) {
        std::string path = editor::FileDialogs::openFileDialog(project->getAssetsPath().string(), FILE_DIALOG_FONT);
        if (!path.empty()) {
            std::filesystem::path assetsPath = project->getAssetsPath();
            std::filesystem::path filePath = std::filesystem::absolute(path);

            // References are stored relative to the assets root
            auto relative = std::filesystem::relative(filePath, assetsPath, ec);
            if (ec || relative.empty() || *relative.begin() == "..") {
                ImGui::OpenPopup("File Import Error");
            }else{
                setFontSlot(cpType, id, slot, FileUtils::pathToGenericUtf8(relative), sceneProject, entities, onValueChanged);
            }
        }
    }
    ImGui::SetItemTooltip("Font file");

    ImGui::SameLine();

    ImGui::BeginDisabled(value[slot].empty());
    if (ImGui::Button(ICON_FA_XMARK, fontButtonSize)) {
        setFontSlot(cpType, id, slot, "", sceneProject, entities, onValueChanged);
    }
    ImGui::EndDisabled();
    if (!value[slot].empty()){
        ImGui::SetItemTooltip(slot == 0 ? "Use the built-in font" : "Clear this font");
    }

    if (extraButton){
        ImGui::SameLine();
        extraButton(fontButtonSize);
    }

    ImGui::PopStyleVar();

    // Error popup modal
    if (EditorModal::begin("File Import Error", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Selected file must be within the assets directory.");
        EditorModal::message("Selected file must be within the assets directory.");
        ImGui::Separator();

        float buttonWidth = 120;
        float windowWidth = ImGui::GetWindowSize().x;
        ImGui::SetCursorPosX((windowWidth - buttonWidth) * 0.5f);
        if (EditorModal::button("OK", "ok", ImVec2(120, 0))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    ImGui::PopID();
    ImGui::EndGroup();

    dragDropResourcesFont(cpType, id, slot, sceneProject, entities);
}

void editor::InspectorWindow::drawFontFallbacksPopup(const char* popupId, ComponentType cpType, const std::string& id, SceneProject* sceneProject, std::vector<Entity>& entities, std::function<void()> onValueChanged){
    const float slotWidth = 16 * ImGui::GetFontSize();
    const float labelWidth = getLabelSize("Fallback 1");

    ImGui::SetNextWindowSizeConstraints(ImVec2(labelWidth + slotWidth + ImGui::GetStyle().WindowPadding.x * 2 + ImGui::GetStyle().CellPadding.x * 2, 0), ImVec2(FLT_MAX, FLT_MAX));
    if (!ImGui::BeginPopup(popupId))
        return;

    // first selected entity is the representative state, like the texture settings popup
    PropertyData fontProp = Catalog::getProperty(sceneProject->scene, entities.front(), cpType, id);
    FontArray* current = static_cast<FontArray*>(fontProp.ref);
    if (!current){
        ImGui::EndPopup();
        return;
    }
    const FontArray defaults = fontProp.def ? *static_cast<FontArray*>(fontProp.def) : FontArray();

    ImGui::Text("Additional fonts");
    ImGui::SameLine();
    helpMarker("Used, in order, for the characters the main font does not have.");
    ImGui::Separator();

    beginTable(cpType, labelWidth, "fontfallbacks_" + id);

    for (size_t slot = 1; slot < current->size(); slot++){
        bool dif = false;
        for (Entity& entity : entities){
            FontArray* valueRef = Catalog::getPropertyRef<FontArray>(sceneProject->scene, entity, cpType, id);
            if (valueRef && (*valueRef)[slot] != (*current)[slot])
                dif = true;
        }

        std::string label = "Fallback " + std::to_string(slot);
        if (propertyHeader(label, slotWidth, (*current)[slot] != defaults[slot], false)){
            setFontSlot(cpType, id, slot, defaults[slot], sceneProject, entities, onValueChanged);
        }

        drawFontSlot(cpType, id, slot, dif, *current, sceneProject, entities, onValueChanged, slotWidth);
    }

    endTable();

    ImGui::EndPopup();
}

void editor::InspectorWindow::drawUIComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    // a Button writes the colour and/or the texture from its state (its transition): those rows
    // are read-only, the Button's Normal values are what to edit
    bool colorByButton = !entities.empty();
    bool textureByButton = !entities.empty();
    for (Entity entity : entities){
        const ButtonComponent* button = sceneProject->scene->findComponent<ButtonComponent>(entity);
        colorByButton = colorByButton && button && UISystem::buttonOwnsUIColor(*button);
        textureByButton = textureByButton && button && UISystem::buttonOwnsUITexture(*button);
    }
    // S81 R2: a Title Art Renderer lends the Image its picture and, with a Live Effect, its shader
    const bool driven = std::any_of(entities.begin(), entities.end(), [&](Entity entity) {
        return sceneProject->scene->isComponentRegistered<TitleArtRendererComponent>() &&
               sceneProject->scene->findComponent<TitleArtRendererComponent>(entity) != nullptr;
    });

    // a Text Mesh's texture is its font atlas, and no Canvas Group reaches it (S107 R11)
    const bool textMesh = isFoldedIntoTextMesh(sceneProject->scene, entities, ComponentType::UIComponent);

    beginTable(cpType, getLabelSize("Texture"));
    ImGui::BeginDisabled(colorByButton);
    propertyRow(RowPropertyType::Color4L, cpType, "color", "Color", sceneProject, entities);
    ImGui::EndDisabled();
    if (!textMesh){
        ImGui::BeginDisabled(textureByButton || driven);
        propertyRow(RowPropertyType::Texture, cpType, "texture", "Texture", sceneProject, entities);
        ImGui::EndDisabled();
    }
    endTable();
    if (driven){
        ImGui::TextColored(Theme::Colors::SubtleText, ICON_FA_WAND_MAGIC_SPARKLES " Texture and shader driven by Title Art Renderer");
        return;
    }
    if (colorByButton || textureByButton){
        const char* note = (colorByButton && textureByButton) ? "Color and Texture are set by the Button's transition: edit its Normal Color and Normal Texture"
                         : colorByButton ? "Color is set by the Button's transition: edit its Normal Color"
                                         : "Texture is set by the Button's transition: edit its Normal Texture";
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        ImGui::TextWrapped("%s", note);
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("A Button whose Normal is unset takes these values when it loads; set the Button's Transition to None to edit them yourself");
    }

    drawCustomShaderRow(cpType, ShaderType::UI, sceneProject, entities);

    // what the Canvas Groups above make of the element (ui canvas group spec 7.7)
    if (entities.size() == 1 && !textMesh){
        drawCanvasGroupInheritedLine(sceneProject, entities[0]);
    }
}

bool editor::InspectorWindow::isFoldedIntoTextMesh(Scene* scene, const std::vector<Entity>& entities, ComponentType cpType){
    if (cpType != ComponentType::UIComponent || entities.empty() || !scene->isComponentRegistered<TextMeshComponent>())
        return false;
    return std::all_of(entities.begin(), entities.end(), [scene](Entity entity){
        return scene->findComponent<TextMeshComponent>(entity) && scene->findComponent<UIComponent>(entity);
    });
}

void editor::InspectorWindow::drawTextMeshComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    Scene* scene = sceneProject->scene;
    // the box sizes apply while the Text fixes them (Fixed size Width / Height): greyed out otherwise
    bool fixedWidth = true;
    bool fixedHeight = true;
    for (Entity entity : entities){
        const TextComponent* text = scene->findComponent<TextComponent>(entity);
        fixedWidth = fixedWidth && text && text->fixedWidth;
        fixedHeight = fixedHeight && text && text->fixedHeight;
    }

    RowSettings scale;
    scale.stepSize = 1.0f;
    scale.help = "Text units per metre: at 100, Font Size 20 is 0.2 m tall. Font Size, outline, shadow and the box stay in text units.";
    RowSettings width;
    width.stepSize = 1.0f;
    width.help = "The box width in text units (metres: Width / Pixels Per Unit). Used while the Text's Fixed size Width is on.";
    RowSettings height = width;
    height.help = "The box height in text units (metres: Height / Pixels Per Unit). Used while the Text's Fixed size Height is on.";
    RowSettings priority;
    priority.stepSize = 1.0f;
    priority.intMin = -100;
    priority.intMax = 100;
    priority.help = "Among transparent objects at the same distance, a higher value draws later (on top).";
    RowSettings fog;
    fog.help = "The scene fog applies, as it does to the meshes around it.";

    beginTable(cpType, getLabelSize("Pixels Per Unit"));
    propertyRow(RowPropertyType::FloatPositive, cpType, "pixelsPerUnit", "Pixels Per Unit", sceneProject, entities, scale);
    ImGui::BeginDisabled(!fixedWidth);
    propertyRow(RowPropertyType::UInt, cpType, "width", "Width", sceneProject, entities, width);
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!fixedHeight);
    propertyRow(RowPropertyType::UInt, cpType, "height", "Height", sceneProject, entities, height);
    ImGui::EndDisabled();
    propertyRow(RowPropertyType::Int, cpType, "sortPriority", "Sort Priority", sceneProject, entities, priority);
    propertyRow(RowPropertyType::Bool, cpType, "receiveFog", "Receive Fog", sceneProject, entities, fog);

    // D3: the size in the world, read only: the laid-out box over Pixels Per Unit, before the
    // Transform's scale (as MCP's world_size and Lua's worldSize)
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("World Size");
    ImGui::TableSetColumnIndex(1);
    const TextMeshComponent* first = entities.size() == 1 ? scene->findComponent<TextMeshComponent>(entities[0]) : nullptr;
    if (first && first->layoutWidth > 0 && first->layoutHeight > 0){
        const float pixelsPerUnit = textMeshPixelsPerUnit(*first);
        ImGui::TextDisabled("%.2f x %.2f m", (float)first->layoutWidth / pixelsPerUnit, (float)first->layoutHeight / pixelsPerUnit);
    }else{
        ImGui::TextDisabled("-");
    }
    UIProbe::item("textmesh.worldSize");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The text's box in metres: Width x Height (or the laid-out text's size) / Pixels Per Unit, before the Transform's scale");
    endTable();
    if (!fixedWidth || !fixedHeight)
        ImGui::TextDisabled("Width and Height apply with the Text's Fixed size Width and Height on");

    // its renderer's rows (colour, shader, blend, depth write) under no header of their own
    if (isFoldedIntoTextMesh(scene, entities, ComponentType::UIComponent)){
        separatorText("Rendering");
        drawUIComponent(ComponentType::UIComponent, sceneProject, entities);
    }
}

void editor::InspectorWindow::drawCanvasGroupInheritedLine(SceneProject* sceneProject, Entity entity){
    Scene* scene = sceneProject->scene;
    const CanvasGroupState state = scene->getSystem<UISystem>()->getCanvasGroupState(entity);
    if (state.group == NULL_ENTITY){
        return;
    }

    char alphaText[32];
    snprintf(alphaText, sizeof(alphaText), "%.2f", state.alpha);
    std::string line = std::string("Inherited alpha ") + alphaText;
    if (!state.interactable){
        line += " \xc2\xb7 not interactable";
    }
    if (!state.blocksRaycasts){
        line += " \xc2\xb7 click-through";
    }
    std::string groupName = scene->getEntityName(state.group);
    if (groupName.empty()){
        groupName = "GameObject " + std::to_string(state.group);
    }
    line += " (Canvas Group: " + groupName + ")";

    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::TextWrapped("%s", line.c_str());
    ImGui::PopStyleColor();
    if (state.group != entity){
        ImGui::SameLine();
        if (ImGui::SmallButton(ICON_FA_ARROW_POINTER " Select##canvas_group_select")){
            project->setSelectedSceneForProperties(sceneProject->id);
            project->setSelectedEntity(sceneProject->id, state.group);
        }
        if (ImGui::IsItemHovered()){
            ImGui::SetTooltip("Select the nearest Canvas Group of this element");
        }
    }
}

void editor::InspectorWindow::drawInputFieldComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    RowSettings settings;
    settings.onValueChanged = [sceneProject, entities](){
        for (const Entity& entity : entities){
            if (InputFieldComponent* inputfield = sceneProject->scene->findComponent<InputFieldComponent>(entity)){
                inputfield->needUpdateInputField = true;
            }
        }
    };

    RowSettings settingsFloat;
    settingsFloat.onValueChanged = settings.onValueChanged;

    RowSettings settingsInt;
    settingsInt.stepSize = 1.0f;
    settingsInt.secondColSize = 6 * ImGui::GetFontSize();
    settingsInt.onValueChanged = settings.onValueChanged;

    beginTable(cpType, getLabelSize("Selection"));
    propertyRow(RowPropertyType::LocalEntity, cpType, "text", "Text", sceneProject, entities, settings);
    propertyRow(RowPropertyType::LocalEntity, cpType, "selection", "Selection", sceneProject, entities, settings);
    propertyRow(RowPropertyType::LocalEntity, cpType, "cursor", "Cursor", sceneProject, entities, settings);
    propertyRow(RowPropertyType::Bool, cpType, "disabled", "Disabled", sceneProject, entities, settings);
    propertyRow(RowPropertyType::Bool, cpType, "password", "Password", sceneProject, entities, settings);
    endTable();

    separatorText("Content");
    beginTable(cpType, getLabelSize("Placeholder"), "inputfield_content");
    propertyRow(RowPropertyType::String, cpType, "placeholder", "Placeholder", sceneProject, entities, settings);
    endTable();

    separatorText("Cursor");
    beginTable(cpType, getLabelSize("Cursor Width"), "inputfield_cursor");
    propertyRow(RowPropertyType::Float, cpType, "cursorBlink", "Blink", sceneProject, entities, settingsFloat);
    propertyRow(RowPropertyType::Float, cpType, "cursorWidth", "Width", sceneProject, entities, settingsFloat);
    propertyRow(RowPropertyType::Color4L, cpType, "cursorColor", "Color", sceneProject, entities, settings);
    propertyRow(RowPropertyType::Color4L, cpType, "selectionColor", "Selection Color", sceneProject, entities, settings);
    propertyRow(RowPropertyType::Color4L, cpType, "placeholderColor", "Placeholder Color", sceneProject, entities, settings);
    endTable();

    separatorText("Selection");
    beginTable(cpType, getLabelSize("Selection Anchor"), "inputfield_selection");
    propertyRow(RowPropertyType::Int, cpType, "cursorIndex", "Cursor Index", sceneProject, entities, settingsInt);
    propertyRow(RowPropertyType::Int, cpType, "selectionAnchor", "Selection Anchor", sceneProject, entities, settingsInt);
    endTable();

    if (entities.size() == 1){
        InputFieldComponent* inputfield = sceneProject->scene->findComponent<InputFieldComponent>(entities[0]);
        if (inputfield){
            beginTable(cpType, getLabelSize("Password Char"), "inputfield_password_char");
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Password Char");
            ImGui::TableSetColumnIndex(1);
            char passwordCharBuffer[2] = { inputfield->passwordChar ? inputfield->passwordChar : '*', '\0' };
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputText("##inputfield_password_char", passwordCharBuffer, sizeof(passwordCharBuffer))){
                inputfield->passwordChar = passwordCharBuffer[0] ? passwordCharBuffer[0] : '*';
                settings.onValueChanged();
            }
            endTable();
        }
    }
}

// SYNC4: upstream's Text rows (ui-scaling-text: Outline width/colour, Shadow enabled/colour/offset/softness/dilate,
// Visible Characters) and the RectTransform "Driven by Safe Area" lock (safe-area) were edits to the hand-written
// Text/RectTransform drawers this branch replaced with reflection rows (UIReflect.cpp, InspectorDefault.cpp): they
// belong there. drawTextEffectComponent is the Text Effect component's own drawer.
void editor::InspectorWindow::drawTextEffectComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    static std::vector<editor::EnumEntry> entriesType = {
        { (int)TextEffectType::None, "None" },
        { (int)TextEffectType::Wave, "Wave" },
        { (int)TextEffectType::Bounce, "Bounce" },
        { (int)TextEffectType::Shake, "Shake" },
        { (int)TextEffectType::Pulse, "Pulse" },
        { (int)TextEffectType::Typewriter, "Typewriter" },
        { (int)TextEffectType::FadeIn, "Fade In" },
        { (int)TextEffectType::Grow, "Grow" },
        { (int)TextEffectType::Unfold, "Unfold" },
        { (int)TextEffectType::Rainbow, "Rainbow" },
        { (int)TextEffectType::Gradient, "Gradient" }
    };
    static std::vector<editor::EnumEntry> entriesMix = {
        { (int)TextEffectMix::Multiply, "Multiply" },
        { (int)TextEffectMix::Add, "Add" },
        { (int)TextEffectMix::Replace, "Replace" }
    };

    Scene* scene = sceneProject->scene;
    const Entity entity = entities[0];
    TextEffectComponent* effect = scene->findComponent<TextEffectComponent>(entity);
    if (!effect) return;

    if (!scene->findComponent<TextComponent>(entity)) {
        ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION " Needs a Text on this GameObject");
    }

    // preview in edit mode (TMP Effect runs in the editor), the UI clock
    if (sceneProject->playState == ScenePlayState::STOPPED && entities.size() == 1) {
        if (ImGui::Button(effect->previewInEditor ? ICON_FA_STOP " Stop Preview" : ICON_FA_PLAY " Preview")) {
            effect->previewInEditor = !effect->previewInEditor;
            effect->playing = effect->previewInEditor;
            effect->needRestart = effect->previewInEditor;
            effect->wasActive = false;
            effect->needApply = true;
            sceneProject->needUpdateRender = true;
        }
        ImGui::SameLine();
        if (ImGui::Button(ICON_FA_ROTATE_LEFT " Restart")) {
            effect->previewInEditor = true;
            effect->playing = true;
            effect->needRestart = true;
            effect->wasActive = false;
            sceneProject->needUpdateRender = true;
        }
        if (effect->previewInEditor)
            sceneProject->needUpdateRender = true;
    }

    RowSettings settingsInt;
    settingsInt.stepSize = 1.0f;
    settingsInt.secondColSize = 6 * ImGui::GetFontSize();
    RowSettings settingsLength = settingsInt;
    settingsLength.intMin = -1;
    settingsLength.intMax = 1000000;
    settingsLength.help = "Characters from Start Index; -1 to the end.";
    RowSettings settingsStart = settingsInt;
    settingsStart.intMin = 0;
    settingsStart.intMax = 1000000;
    RowSettings settingsWords;
    settingsWords.help = "Whole words to animate, separated by spaces (TMP ForWords). Overrides the range.";
    RowSettings settingsUnscaled;
    settingsUnscaled.help = "Runs while Engine.timeScale is 0 (pause menus), on the UI clock. Off: game time.";
    RowSettings settingsLoop;
    settingsLoop.help = "One-shot layers (typewriter, fade in, grow, unfold) start again once they all finished.";

    beginTable(cpType, getLabelSize("Unscaled Time"), "text_effect_settings");
    propertyRow(RowPropertyType::Bool, cpType, "autoPlay", "Auto Play", sceneProject, entities);
    propertyRow(RowPropertyType::Bool, cpType, "loop", "Loop", sceneProject, entities, settingsLoop);
    propertyRow(RowPropertyType::Bool, cpType, "useUnscaledTime", "Unscaled Time", sceneProject, entities, settingsUnscaled);
    propertyRow(RowPropertyType::Int, cpType, "startIndex", "Start Index", sceneProject, entities, settingsStart);
    propertyRow(RowPropertyType::Int, cpType, "length", "Length", sceneProject, entities, settingsLength);
    propertyRow(RowPropertyType::String, cpType, "forWords", "For Words", sceneProject, entities, settingsWords);
    endTable();

    // every layer up to the last one in use, and the next empty one (empty layers between
    // used ones stay shown: MCP and Lua may fill any slot)
    int lastUsed = -1;
    for (int i = 0; i < MAX_TEXT_EFFECT_LAYERS; i++) {
        if (effect->layers[i].type != TextEffectType::None) lastUsed = i;
    }
    for (int i = 0; i < MAX_TEXT_EFFECT_LAYERS && i <= lastUsed + 1; i++) {
        const std::string prefix = "layers[" + std::to_string(i) + "].";
        TextEffectLayer& layer = effect->layers[i];

        ImGui::PushID(i);
        ImGui::SeparatorText(("Layer " + std::to_string(i + 1)).c_str());

        RowSettings settingsType;
        settingsType.enumEntries = &entriesType;
        RowSettings settingsF;
        settingsF.stepSize = 0.01f;
        settingsF.secondColSize = 6 * ImGui::GetFontSize();

        beginTable(cpType, getLabelSize("Chars Per Second"), ("text_effect_layer_" + std::to_string(i)).c_str());
        propertyRow(RowPropertyType::Enum, cpType, prefix + "type", "Type", sceneProject, entities, settingsType);
        const TextEffectType type = layer.type;
        if (type != TextEffectType::None) {
            propertyRow(RowPropertyType::Bool, cpType, prefix + "enabled", "Enabled", sceneProject, entities);

            RowSettings amplitude = settingsF;
            amplitude.help = (type == TextEffectType::Pulse) ? "Scale change (0.15 = 15% bigger and smaller)."
                           : (type == TextEffectType::Grow || type == TextEffectType::Unfold) ? "Share of the change (TMP Effect's Amplitude): 1 = the whole glyph, above overshoots."
                           : "Font sizes (em).";
            if (type == TextEffectType::Wave || type == TextEffectType::Bounce || type == TextEffectType::Shake || type == TextEffectType::Pulse ||
                type == TextEffectType::Grow || type == TextEffectType::Unfold)
                propertyRow(RowPropertyType::Float, cpType, prefix + "amplitude", "Amplitude", sceneProject, entities, amplitude);

            RowSettings duration = settingsF;
            duration.help = TextEffects::isOneShot(type) ? "Seconds the effect takes over the whole text." : "Seconds of one period.";
            if (type != TextEffectType::Shake && !(type == TextEffectType::Typewriter && layer.charactersPerSecond > 0.0f))
                propertyRow(RowPropertyType::FloatPositive, cpType, prefix + "duration", "Duration", sceneProject, entities, duration);

            RowSettings spread = settingsF;
            spread.help = "0: one character after the other; 1: all at once (TMP Character Duration Ratio).";
            if (type == TextEffectType::Bounce || type == TextEffectType::Pulse || type == TextEffectType::FadeIn ||
                type == TextEffectType::Grow || type == TextEffectType::Unfold || type == TextEffectType::Gradient)
                propertyRow(RowPropertyType::Float_0_1, cpType, prefix + "spread", "Spread", sceneProject, entities, spread);

            RowSettings phase = settingsF;
            phase.help = "Radians between two characters (Rainbow: of the hue circle).";
            if (type == TextEffectType::Wave || type == TextEffectType::Rainbow)
                propertyRow(RowPropertyType::Float, cpType, prefix + "phaseStep", "Phase Step", sceneProject, entities, phase);

            if (type == TextEffectType::Shake)
                propertyRow(RowPropertyType::FloatPositive, cpType, prefix + "frequency", "Frequency", sceneProject, entities, settingsF);

            if (type == TextEffectType::Typewriter) {
                RowSettings cps = settingsF;
                cps.help = "Characters a second; 0: the whole text over Duration.";
                propertyRow(RowPropertyType::FloatPositive, cpType, prefix + "charactersPerSecond", "Chars Per Second", sceneProject, entities, cps);
                RowSettings fade = settingsF;
                fade.help = "Seconds each character fades in.";
                propertyRow(RowPropertyType::FloatPositive, cpType, prefix + "fadeTime", "Fade Time", sceneProject, entities, fade);
            }

            if (type == TextEffectType::Rainbow || type == TextEffectType::Gradient) {
                RowSettings mix;
                mix.enumEntries = &entriesMix;
                mix.help = "How the colour combines with the text's: Multiply, Add (TMP Effect Add), Replace.";
                propertyRow(RowPropertyType::Enum, cpType, prefix + "mix", "Mix", sceneProject, entities, mix);
            }
            if (type == TextEffectType::Rainbow) {
                propertyRow(RowPropertyType::Float_0_1, cpType, prefix + "saturation", "Saturation", sceneProject, entities, settingsF);
                propertyRow(RowPropertyType::Float_0_1, cpType, prefix + "lightness", "Lightness", sceneProject, entities, settingsF);
            }
        }
        endTable();

        // the gradient's stops (sRGB), one undo step per edit
        if (type == TextEffectType::Gradient && entities.size() == 1) {
            std::vector<TextEffectGradientStop> stops = layer.gradient;
            bool changed = false;
            bool finished = false;
            int remove = -1;
            for (size_t s = 0; s < stops.size(); s++) {
                ImGui::PushID((int)s);
                // the stop's colour through the Color window (sRGB, as stored)
                ui::ColorFieldOptions stopOptions;
                stopOptions.linearStorage = false;
                stopOptions.label = "Gradient Color";
                stopOptions.width = ImGui::GetFontSize() * 4.0f;
                const ui::EditPhase stopPhase = ui::colorField("##stopColor", stops[s].color, stopOptions);
                if (stopPhase == ui::EditPhase::Changing || stopPhase == ui::EditPhase::Cancelled || stopPhase == ui::EditPhase::Applied) changed = true;
                if (stopPhase == ui::EditPhase::Committed || stopPhase == ui::EditPhase::Cancelled || stopPhase == ui::EditPhase::Applied) finished = true;
                ImGui::SameLine();
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
                if (ImGui::SliderFloat("##stopPosition", &stops[s].position, 0.0f, 1.0f, "at %.2f")) changed = true;
                finished |= ImGui::IsItemDeactivatedAfterEdit();
                ImGui::SameLine();
                if (ImGui::SmallButton(ICON_FA_XMARK)) remove = (int)s;
                ImGui::PopID();
            }
            if (remove >= 0) {
                stops.erase(stops.begin() + remove);
                changed = finished = true;
            }
            if (ImGui::SmallButton(ICON_FA_PLUS " Add Color")) {
                TextEffectGradientStop stop;
                stop.position = stops.empty() ? 0.0f : 1.0f;
                stops.push_back(stop);
                changed = finished = true;
            }
            if (changed) {
                cmd = new editor::PropertyCmd<std::vector<TextEffectGradientStop>>(project, sceneProject->id, entity, cpType, prefix + "gradient", stops);
                CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
            }
            if (finished && cmd) {
                cmd->setNoMerge();
                cmd = nullptr;
            }
        }
        ImGui::PopID();
    }
}

void editor::InspectorWindow::drawLayoutGroupComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    std::vector<editor::EnumEntry>& entriesLayoutGroupType = *enumEntries(reflect::enums::kLayoutGroupType);

    RowSettings settingsLayoutGroupType;
    settingsLayoutGroupType.enumEntries = &entriesLayoutGroupType;

    RowSettings settingsCellSize;
    settingsCellSize.stepSize = 1.0f;
    settingsCellSize.secondColSize = 6 * ImGui::GetFontSize();

    RowSettings settingsRect;
    settingsRect.secondColSize = 6 * ImGui::GetFontSize();

    RowSettings settingsLayout;
    settingsLayout.stepSize = 1.0f;
    settingsLayout.secondColSize = 6 * ImGui::GetFontSize();

    unsigned int numBoxes = sceneProject->scene->getComponent<LayoutGroupComponent>(entities[0]).numBoxes;
    for (Entity& entity : entities){
        numBoxes = std::min(numBoxes, sceneProject->scene->getComponent<LayoutGroupComponent>(entity).numBoxes);
    }

    beginTable(cpType, getLabelSize("Num Boxes"));
    propertyRow(RowPropertyType::Enum, cpType, "type", "Type", sceneProject, entities, settingsLayoutGroupType);
    propertyRow(RowPropertyType::Label, cpType, "numBoxes", "Num Boxes", sceneProject, entities, settingsLayout);

    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_GEAR)){
        ImGui::OpenPopup("menusettings_container_boxes");
    }
    ImGui::SetNextWindowSizeConstraints(ImVec2(10 * ImGui::GetFontSize(), 0), ImVec2(FLT_MAX, FLT_MAX));
    if (ImGui::BeginPopup("menusettings_container_boxes")){

        if (numBoxes == 0){
            ImGui::TextDisabled("No boxes available");
        }

        for (unsigned int b = 0; b < numBoxes; b++){
            separatorText(("Box " + std::to_string(b + 1)).c_str());

            beginTable(cpType, getLabelSize("Rect Height"), "box_popup_" + std::to_string(b));

            propertyRow(RowPropertyType::Label, cpType, "boxes["+std::to_string(b)+"].layout", "Layout GameObject", sceneProject, entities, settingsLayout);
            propertyRow(RowPropertyType::Bool, cpType, "boxes["+std::to_string(b)+"].expand", "Expand", sceneProject, entities);

            propertyRow(RowPropertyType::Label, cpType, "boxes["+std::to_string(b)+"].rect.x", "Rect X", sceneProject, entities, settingsRect);
            propertyRow(RowPropertyType::Label, cpType, "boxes["+std::to_string(b)+"].rect.y", "Rect Y", sceneProject, entities, settingsRect);
            propertyRow(RowPropertyType::Label, cpType, "boxes["+std::to_string(b)+"].rect.width", "Rect Width", sceneProject, entities, settingsRect);
            propertyRow(RowPropertyType::Label, cpType, "boxes["+std::to_string(b)+"].rect.height", "Rect Height", sceneProject, entities, settingsRect);

            endTable();
        }

        ImGui::EndPopup();
    }
    endTable();

    bool showWrapSettings = false;
    for (const Entity& entity : entities){
        const LayoutGroupComponent& container = sceneProject->scene->getComponent<LayoutGroupComponent>(entity);
        if (container.type == LayoutGroupType::VERTICAL_WRAP || container.type == LayoutGroupType::HORIZONTAL_WRAP){
            showWrapSettings = true;
        }
    }

    if (showWrapSettings) {
        separatorText("Wrap settings");
        beginTable(cpType, getLabelSize("Use All Space"), "wrap_settings");
        propertyRow(RowPropertyType::Bool, cpType, "useAllWrapSpace", "Use All Space", sceneProject, entities);
        propertyRow(RowPropertyType::UInt, cpType, "wrapCellWidth", "Cell Width", sceneProject, entities, settingsCellSize);
        propertyRow(RowPropertyType::UInt, cpType, "wrapCellHeight", "Cell Height", sceneProject, entities, settingsCellSize);
        endTable();
    }

}

void editor::InspectorWindow::drawSafeAreaComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    Scene* scene = sceneProject->scene;

    // the edges that follow the safe area, in one row (Unity's community SafeArea "Conform X/Y",
    // per edge); an edge turned off stays at the parent's edge
    beginTable(cpType, getLabelSize("Include Extra Insets"));
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Edges");
    ImGui::SetItemTooltip("The edges of the RectTransform that keep inside Screen.safeArea");
    ImGui::TableSetColumnIndex(1);
    const struct { const char* property; const char* label; } edges[] = {
        {"left", "Left"}, {"top", "Top"}, {"right", "Right"}, {"bottom", "Bottom"}};
    for (int i = 0; i < 4; i++){
        bool all = true, any = false;
        for (const Entity& entity : entities){
            PropertyData prop = Catalog::findProperty(scene, entity, cpType, edges[i].property);
            const bool on = prop.ref && *static_cast<bool*>(prop.ref);
            all = all && on;
            any = any || on;
        }
        bool value = all;
        if (i > 0) ImGui::SameLine();
        if (any && !all) ImGui::PushStyleColor(ImGuiCol_CheckMark, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        if (ImGui::Checkbox((std::string(edges[i].label) + "##safearea_" + edges[i].property).c_str(), &value)){
            for (const Entity& entity : entities){
                cmd = new PropertyCmd<bool>(project, sceneProject->id, entity, cpType, edges[i].property, value);
                CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
            }
            if (cmd) cmd->setNoMerge();
        }
        if (any && !all) ImGui::PopStyleColor();
    }
    RowSettings settingsExtra;
    settingsExtra.help = "Screen.setExtraInsets (a banner ad's height) shrinks this panel too";
    propertyRow(RowPropertyType::Bool, cpType, "includeExtraInsets", "Include Extra Insets", sceneProject, entities, settingsExtra);
    endTable();

    bool missingRect = false;
    for (const Entity& entity : entities){
        if (!scene->findComponent<RectTransformComponent>(entity)) missingRect = true;
    }
    if (missingRect){
        ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION " Needs a RectTransform (a UI element) to drive");
    }

    // what it fits to now, in canvas units (the Game view's simulated device in the editor)
    const Rect safe = Screen::getSafeArea();
    const DeviceProfile* device = Platform::getSimulation().device;
    char line[160];
    std::snprintf(line, sizeof(line), "Safe area: x %g, y %g, %g x %g (%s%s)", std::round(safe.getX()), std::round(safe.getY()),
                  std::round(safe.getWidth()), std::round(safe.getHeight()), device ? "simulated: " : "no device simulated",
                  device ? device->name : "");
    ImGui::TextDisabled("%s", line);
    ImGui::SetItemTooltip("Screen.safeArea, canvas units. Pick a phone in the Game view's Device menu to see it with a notch.");
}

void editor::InspectorWindow::drawImageComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    separatorText("Nine-patch rect");

    if (entities.size() == 1) {
        if (UIComponent* ui = sceneProject->scene->findComponent<UIComponent>(entities[0])){
            Texture* thumbTexture = findThumbnail(ui->texture.getPath());
            if (thumbTexture) {
                drawNinePatchesPreview(sceneProject->scene->getComponent<ImageComponent>(entities[0]), &ui->texture, thumbTexture, ImVec2(THUMBNAIL_SIZE, THUMBNAIL_SIZE));
            }
        }
    }

    RowSettings settingsInt;
    settingsInt.stepSize = 1.0f;
    settingsInt.secondColSize = 6 * ImGui::GetFontSize();

    RowSettings settingsTexScale;
    settingsTexScale.secondColSize = 6 * ImGui::GetFontSize();
    settingsTexScale.help = "Increase or decrease texture area by a factor";

    beginTable(cpType, getLabelSize("Margin Bottom"), "nine_margin_table");
    propertyRow(RowPropertyType::UInt, cpType, "patchMarginLeft", "Margin Left", sceneProject, entities, settingsInt);
    propertyRow(RowPropertyType::UInt, cpType, "patchMarginRight", "Margin Right", sceneProject, entities, settingsInt);
    propertyRow(RowPropertyType::UInt, cpType, "patchMarginTop", "Margin Top", sceneProject, entities, settingsInt);
    propertyRow(RowPropertyType::UInt, cpType, "patchMarginBottom", "Margin Bottom", sceneProject, entities, settingsInt);
    endTable();

    // #981: the corners as drawn; #982: what the margins do to the children (a Button never clips
    // its children, so it has no Clip Children row)
    RowSettings settingsMultiplier;
    settingsMultiplier.secondColSize = 6 * ImGui::GetFontSize();
    settingsMultiplier.stepSize = 0.01f;
    settingsMultiplier.help = "The margins cut the texture as they are and draw on screen divided by this: 2 halves the corners, 0.5 doubles them";
    RowSettings settingsInside;
    settingsInside.help = "Children are laid out inside the patch margins. Off (Unity's Image): against the whole rect";
    RowSettings settingsClip;
    settingsClip.help = "Children are cut to the inside of the patch margins. Off (Unity's Image): not cut";
    bool anyButton = false;
    for (Entity entity : entities) {
        anyButton = anyButton || sceneProject->scene->findComponent<ButtonComponent>(entity) != nullptr;
    }

    beginTable(cpType, getLabelSize("Pixels Per Unit Multiplier"));
    propertyRow(RowPropertyType::Float, cpType, "textureScaleFactor", "Texture Scale", sceneProject, entities, settingsTexScale);
    propertyRow(RowPropertyType::Float, cpType, "pixelsPerUnitMultiplier", "Pixels Per Unit Multiplier", sceneProject, entities, settingsMultiplier);
    propertyRow(RowPropertyType::Bool, cpType, "childrenInsideMargins", "Children Inside Margins", sceneProject, entities, settingsInside);
    if (!anyButton) {
        propertyRow(RowPropertyType::Bool, cpType, "clipChildren", "Clip Children", sceneProject, entities, settingsClip);
    }
    endTable();
}

void editor::InspectorWindow::drawAudioSnapshotComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    // a Mixer Snapshot action of an Animation (S40 R18, R22): the snapshot picked from the mixer
    Scene* scene = sceneProject->scene;
    beginTable(cpType, getLabelSize("Revert Transition"));
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Snapshot");
    ImGui::SetItemTooltip("The mixer's snapshot the action moves to when it starts");
    ImGui::TableSetColumnIndex(1);
    std::string current;
    bool mixed = false;
    for (size_t i = 0; i < entities.size(); i++){
        const AudioSnapshotComponent* snapshot = scene->findComponent<AudioSnapshotComponent>(entities[i]);
        const std::string name = snapshot ? snapshot->snapshot : std::string();
        if (i == 0) current = name;
        else if (name != current) mixed = true;
    }
    const std::vector<std::string> snapshots = AudioMixer::getSnapshotNames();
    const bool known = current.empty() || std::find(snapshots.begin(), snapshots.end(), current) != snapshots.end();
    const std::string preview = mixed ? std::string("-") : current.empty() ? std::string("(none)") : known ? current : current + " (missing)";
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo("##audiosnapshot_snapshot", preview.c_str())){
        std::vector<std::string> choices = snapshots;
        choices.insert(choices.begin(), std::string());
        for (const std::string& name : choices){
            if (ImGui::Selectable(name.empty() ? "(none)" : name.c_str(), !mixed && name == current)){
                for (const Entity& entity : entities){
                    cmd = new PropertyCmd<std::string>(project, sceneProject->id, entity, cpType, "snapshot", name);
                    CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
                }
                if (cmd) cmd->setNoMerge();
            }
        }
        ImGui::EndCombo();
    }
    RowSettings seconds;
    seconds.help = "The transition time, in seconds";
    propertyRow(RowPropertyType::FloatPositive, cpType, "seconds", "Transition", sceneProject, entities, seconds);
    propertyRow(RowPropertyType::Bool, cpType, "unscaled", "Unscaled Time", sceneProject, entities);
    RowSettings revert;
    revert.help = "On stop, back to the snapshot shown before it started, if the mixer still shows this one";
    propertyRow(RowPropertyType::Bool, cpType, "revert", "Revert On Stop", sceneProject, entities, revert);
    RowSettings revertSeconds;
    revertSeconds.help = "-1: the same as Transition";
    propertyRow(RowPropertyType::Float, cpType, "revertSeconds", "Revert Transition", sceneProject, entities, revertSeconds);
    endTable();
    if (!known && !mixed){
        ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION " The mixer has no snapshot '%s'", current.c_str());
    }
    if (!scene->findComponent<ActionComponent>(entities.front())){
        ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION " Plays as an Action: add an Action and put it on an Animation's track");
    }
}

void editor::InspectorWindow::drawPoseAnimatorComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    PoseAnimatorComponent& animator = sceneProject->scene->getComponent<PoseAnimatorComponent>(entities[0]);

    RowSettings animationSettings;
    animationSettings.help = "Pose animation file (.poseanim), relative to the assets folder.";

    RowSettings autoplaySettings;
    autoplaySettings.help = "Plays when the game starts. Off: a script calls play() or goToPose().";

    RowSettings speedSettings;
    speedSettings.secondColSize = 6 * ImGui::GetFontSize();
    speedSettings.help = "Playback speed: 1 = authored timing, negative plays backwards.";

    RowSettings weightSettings;
    weightSettings.secondColSize = 6 * ImGui::GetFontSize();
    weightSettings.help = "Blend over the Model's animation clips (or its rest pose): 0 = the clips only, 1 = the pose animation only.";

    beginTable(cpType, getLabelSize("Animation"));

    if (entities.size() == 1) {
        Entity entity = entities[0];

        auto setAnimationPath = [&](const std::filesystem::path& selectedPath) -> bool {
            std::filesystem::path assetsPath = std::filesystem::absolute(project->getAssetsPath()).lexically_normal();
            std::filesystem::path filePath = std::filesystem::absolute(project->resolveAssetPath(selectedPath)).lexically_normal();

            std::error_code errorCode;
            std::filesystem::path relative = std::filesystem::relative(filePath, assetsPath, errorCode);
            const std::string relativePath = relative.generic_string();
            if (errorCode || relative.empty() || *relative.begin() == ".." || !Util::isPoseAnimationFile(relativePath)) {
                ImGui::OpenPopup("Pose Animation Error");
                return false;
            }

            CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(
                new PropertyCmd<std::string>(project, sceneProject->id, entity, cpType, "animation", relativePath)
            );
            return true;
        };

        const std::string currentPath = animator.animation;

        prefabRowProperty = "animation";
        if (propertyHeader("Animation", -1, !currentPath.empty())) {
            CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(
                new PropertyCmd<std::string>(project, sceneProject->id, entity, cpType, "animation", "")
            );
        }

        const std::string displayName = currentPath.empty() ? "< Not set >" : std::filesystem::path(currentPath).filename().string();
        const float availWidth = ImGui::GetContentRegionAvail().x;
        const float buttonWidth = ImGui::CalcTextSize(ICON_FA_FOLDER_OPEN).x + ImGui::GetStyle().FramePadding.x * 2;

        ImGui::BeginGroup();

        ImGui::PushStyleColor(ImGuiCol_ChildBg, Theme::Colors::filenameLabel);
        ImGui::BeginChild("poseanimatorfile", ImVec2(availWidth - buttonWidth - ImGui::GetStyle().ItemSpacing.x, ImGui::GetFrameHeight()),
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

        if (ImGui::Button(ICON_FA_FOLDER_OPEN "##poseanimator_load")) {
            std::string path = editor::FileDialogs::openFileDialog(project->getAssetsPath().string(), FILE_DIALOG_POSE_ANIMATION);
            if (!path.empty()) {
                setAnimationPath(path);
            }
        }

        ImGui::EndGroup();

        if (sceneProject->playState == ScenePlayState::STOPPED) {
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files", ImGuiDragDropFlags_AcceptBeforeDelivery)) {
                    std::vector<std::string> receivedStrings = editor::Util::getStringsFromPayload(payload);
                    if (!receivedStrings.empty() && Util::isPoseAnimationFile(receivedStrings[0]) && payload->IsDelivery()) {
                        if (setAnimationPath(std::filesystem::path(receivedStrings[0]))) {
                            ImGui::SetWindowFocus(InspectorWindow::WINDOW_NAME);
                        }
                    }
                }
                ImGui::EndDragDropTarget();
            }
        }

        if (EditorModal::begin("Pose Animation Error", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("Selected file must be a .poseanim file within the assets directory.");
            EditorModal::message("Selected file must be a .poseanim file within the assets directory.");
            ImGui::Separator();
            const float buttonModalWidth = 120;
            ImGui::SetCursorPosX((ImGui::GetWindowSize().x - buttonModalWidth) * 0.5f);
            if (EditorModal::button("OK", "ok", ImVec2(buttonModalWidth, 0))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }else{
        propertyRow(RowPropertyType::String, cpType, "animation", "Animation", sceneProject, entities, animationSettings);
    }

    propertyRow(RowPropertyType::Bool, cpType, "autoplay", "Autoplay", sceneProject, entities, autoplaySettings);
    propertyRow(RowPropertyType::Float, cpType, "speed", "Speed", sceneProject, entities, speedSettings);
    propertyRow(RowPropertyType::Float_0_1, cpType, "weight", "Weight", sceneProject, entities, weightSettings);
    drawPoseFrameRateRow(cpType, sceneProject, entities, animator.poseFrameRate);

    // Bake (pose baker) and Open (Pose Animation window): shown once the editor tasks hook them in
    const PoseInspectorHooks& hooks = poseInspectorHooks();
    if (entities.size() == 1 && (hooks.bake || hooks.open)) {
        const Entity entity = entities[0];
        const bool stopped = sceneProject->playState == ScenePlayState::STOPPED;
        propertyHeader("");
        ImGui::BeginDisabled(animator.animation.empty());
        if (hooks.open) {
            if (ImGui::Button(ICON_FA_PERSON_RUNNING " Open##poseanimator_open")) {
                hooks.open(project, sceneProject->id, entity, animator.animation);
            }
            ImGui::SetItemTooltip("Edit the pose animation in the Pose Animation window");
            if (hooks.bake) ImGui::SameLine();
        }
        if (hooks.bake) {
            // as the Pose Animation window's Bake: to a shared Animation Clip (primary) or into the scene
            ImGui::BeginDisabled(!stopped);
            if (ImGui::Button(ICON_FA_FILM " Bake " ICON_FA_CARET_DOWN "##poseanimator_bake")) {
                ImGui::OpenPopup("##poseanimator_bake_menu");
            }
            UIProbe::item("poseanimator.bake");
            ImGui::SetItemTooltip("Bake the pose animation to an Animation Clip (.anim, shared) or into the scene (one undo step)");
            if (ImGui::BeginPopup("##poseanimator_bake_menu")) {
                if (hooks.bakeToClip) {
                    if (ImGui::MenuItem(ICON_FA_FILM " Bake to Animation Clip")) {
                        hooks.bakeToClip(project, sceneProject->id, entity, animator.animation);
                    }
                    UIProbe::item("poseanimator.bakeMenu.clip");
                    ImGui::SetItemTooltip("Writes <name>.anim next to the pose animation (baking again updates it) and lists it in the\n"
                                          "Model's Animation Player: one clip any character with the same bones can play.");
                }
                if (ImGui::MenuItem(ICON_FA_DIAGRAM_PROJECT " Bake into Scene")) {
                    hooks.bake(project, sceneProject->id, entity, animator.animation);
                }
                UIProbe::item("poseanimator.bakeMenu.scene");
                ImGui::SetItemTooltip("Bake to an Animation of this Model in the scene (baking again updates it).\n"
                                      "Plays with Model:playAnimation(name) and in the Animation window.");
                VatBakeEntry vatEntry;
                vatEntry.kind = VatBakeEntry::Kind::PoseAnimator;
                vatEntry.sceneId = sceneProject->id;
                vatEntry.entity = entity;
                vatEntry.asset = animator.animation;
                vatbakeentry::menuItem(project, vatEntry, stopped, "poseanimator.bakeMenu.vat");
                ImGui::EndPopup();
            }
            ImGui::EndDisabled();
        }
        ImGui::EndDisabled();
    }

    endTable();

    // what the animator does while playing
    if (entities.size() == 1 && sceneProject->playState != ScenePlayState::STOPPED) {
        const pose::PoseAnimatorRuntime* runtime = animator.runtime.get();
        if (runtime && runtime->failed) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", runtime->error.c_str());
        }else if (runtime && runtime->isLoaded()) {
            ImGui::TextDisabled("%s  %.2f / %.2f s", animator.playing ? "Playing" : (runtime->transitionActive && !runtime->transitionArrived ? "Go to pose" : "Paused"),
                                animator.time, runtime->length);
        }else if (!animator.animation.empty()) {
            ImGui::TextDisabled("Loading...");
        }
    }
}

// The value of a script property of type Prefab (Unity's GameObject field holding a prefab):
// the prefab's name, a drop target for a .prefab from the Project window, and a button back
// to None. Kept by GUID (the path is a hint), so it follows the prefab when it is renamed or
// moved.
static void drawPrefabScriptProperty(editor::Project* project, editor::SceneProject* sceneProject, const std::vector<Entity>& entities,
        editor::ComponentType cpType, const std::string& propertyId,
        const std::function<void()>& onValueChanged, editor::Command*& cmd, bool& finishProperty) {
    using namespace editor;

    std::vector<PrefabAsset*> values;
    for (Entity entity : entities) {
        PropertyData data = Catalog::findProperty(sceneProject->scene, entity, cpType, propertyId);
        if (data.ref) {
            values.push_back(static_cast<PrefabAsset*>(data.ref));
        }
    }
    if (values.empty()) {
        return;
    }
    bool mixed = false;
    for (const PrefabAsset* value : values) {
        if (value->getGuid() != values[0]->getGuid() || value->getPath() != values[0]->getPath()) {
            mixed = true;
        }
    }
    const PrefabAsset& value = *values[0];

    std::string label;
    std::string tooltip;
    if (mixed) {
        label = "-";
    } else if (value.isEmpty()) {
        label = "None (Prefab)";
    } else {
        fs::path resolved = project->resolvePrefabPath(value.getGuid(), value.getPath());
        if (resolved.empty()) {
            label = "Missing (" + value.getName() + ")";
            tooltip = "No prefab has this GUID: " + value.getGuid() + "\nLast path: " + value.getPath();
        } else {
            label = resolved.stem().string();
            tooltip = resolved.generic_string();
        }
    }

    auto assign = [&](const PrefabAsset& newValue) {
        for (Entity entity : entities) {
            cmd = new PropertyCmd<PrefabAsset>(project, sceneProject->id, entity, cpType, propertyId, newValue, onValueChanged);
            CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
        }
        finishProperty = true;
    };

    const float clearWidth = ImGui::GetFrameHeight();
    const float fieldWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x - clearWidth - ImGui::GetStyle().ItemSpacing.x);
    ImGui::PushID(propertyId.c_str());
    ImGui::Button((std::string(ICON_FA_CUBE " ") + label + "##prefab_field").c_str(), ImVec2(fieldWidth, 0));
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tooltip.empty() ? "Drag a prefab here from the Project window" : tooltip.c_str());
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files")) {
            std::vector<std::string> dropped = Util::getStringsFromPayload(payload);
            if (!dropped.empty()) {
                fs::path relative = project->normalizeToProjectRelative(dropped[0]);
                if (!relative.empty() && Util::isPrefabFile(relative.string())) {
                    assign(PrefabAsset(project->getPrefabGuid(relative), relative.generic_string()));
                    ImGui::SetWindowFocus(InspectorWindow::WINDOW_NAME);
                } else {
                    Out::warning("Only a prefab (.prefab) of this project can go in a Prefab property");
                }
            }
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!mixed && value.isEmpty());
    if (ImGui::Button(ICON_FA_XMARK "##prefab_clear", ImVec2(clearWidth, 0))) {
        assign(PrefabAsset());
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Set to None");
    }
    ImGui::EndDisabled();
    ImGui::PopID();
}

// The value of a script property of type Asset (S04): the asset's name, a drop target for a
// file of the property's asset type, and a button back to None. Kept by GUID (the path is a
// hint); a missing asset shows red with its last path, and stays until it is cleared (R28).
static void drawAssetScriptProperty(editor::Project* project, editor::SceneProject* sceneProject, const std::vector<Entity>& entities,
        editor::ComponentType cpType, const std::string& propertyId, const std::string& assetType,
        const std::function<void()>& onValueChanged, editor::Command*& cmd, bool& finishProperty) {
    using namespace editor;

    std::vector<AssetRef*> values;
    for (Entity entity : entities) {
        PropertyData data = Catalog::findProperty(sceneProject->scene, entity, cpType, propertyId);
        if (data.ref && data.type == PropertyType::Asset) {
            values.push_back(static_cast<AssetRef*>(data.ref));
        }
    }
    if (values.empty()) {
        return;
    }
    bool mixed = false;
    for (const AssetRef* value : values) {
        mixed |= *value != *values[0];
    }
    const AssetRef& value = *values[0];
    const AssetType expected = assetTypeFromName(assetType);
    const std::string typeLabel = assetType.empty() ? std::string("Asset") : assetType;

    std::string label;
    std::string tooltip;
    bool missing = false;
    if (mixed) {
        label = "-";
    } else if (!value.isSet()) {
        label = "None (" + typeLabel + ")";
    } else {
        const AssetDatabase::Resolution found = project->getAssetDatabase().resolve(value.guid, value.path, expected, true);
        if (!found.found()) {
            missing = true;
            label = "Missing (" + fs::path(value.path).filename().string() + ")";
            tooltip = "Missing (GUID " + value.guid.str() + ")\nLast path: " + value.path;
        } else {
            label = fs::path(found.path).filename().string();
            tooltip = found.path + "\nGUID " + found.guid.str();
        }
    }

    auto assign = [&](const AssetRef& newValue) {
        for (Entity entity : entities) {
            cmd = new PropertyCmd<AssetRef>(project, sceneProject->id, entity, cpType, propertyId, newValue, onValueChanged);
            CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
        }
        finishProperty = true;
    };

    const float clearWidth = ImGui::GetFrameHeight();
    const float fieldWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x - clearWidth - ImGui::GetStyle().ItemSpacing.x);
    ImGui::PushID(propertyId.c_str());
    if (missing) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.35f, 0.35f, 1.0f));
    }
    ImGui::Button((std::string(ICON_FA_FILE " ") + label + "##asset_field").c_str(), ImVec2(fieldWidth, 0));
    if (missing) {
        ImGui::PopStyleColor();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tooltip.empty() ? ("Drag a " + typeLabel + " here from the Project window").c_str() : tooltip.c_str());
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files")) {
            std::vector<std::string> dropped = Util::getStringsFromPayload(payload);
            if (!dropped.empty()) {
                const std::string relative = project->normalizeToProjectRelative(dropped[0]).generic_string();
                const AssetDatabase::Resolution found = project->getAssetDatabase().lookupPath(relative);
                if (found.found() && (expected == AssetType::Unknown || found.type == expected)) {
                    assign(AssetRef(relative, found.guid));
                    ImGui::SetWindowFocus(InspectorWindow::WINDOW_NAME);
                } else {
                    Out::warning("Only a %s asset of this project can go in this property", typeLabel.c_str());
                }
            }
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!mixed && !value.isSet());
    if (ImGui::Button(ICON_FA_XMARK "##asset_clear", ImVec2(clearWidth, 0))) {
        assign(AssetRef());
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Set to None");
    }
    ImGui::EndDisabled();
    ImGui::PopID();
}

// A list property, or a Data Asset reference (S95 REQ-20, REQ-22): the shared value editor
// (ScriptValueEditor) on the first GameObject's value, set on all of them as one undo step; a drag
// or text edit merges into one step until it ends
static void drawScriptValueProperty(editor::Project* project, editor::SceneProject* sceneProject, const std::vector<Entity>& entities,
        editor::ComponentType cpType, const std::string& propertyId, const ScriptProperty& prop,
        const std::function<void()>& onValueChanged, editor::Command*& cmd, size_t scriptIdx) {
    using namespace editor;

    PropertyData data = Catalog::findProperty(sceneProject->scene, entities.front(), cpType, propertyId);
    if (!data.ref) return;
    ScriptPropertyValue value;
    switch (prop.type) {
        case ScriptPropertyType::List: value = *static_cast<ScriptPropertyList*>(data.ref); break;
        // S106 R115: a ranged number, a multiline string, an enum
        case ScriptPropertyType::Int: value = *static_cast<int*>(data.ref); break;
        case ScriptPropertyType::Float: value = *static_cast<float*>(data.ref); break;
        case ScriptPropertyType::String:
        case ScriptPropertyType::Enum: value = *static_cast<std::string*>(data.ref); break;
        default: value = *static_cast<AssetRef*>(data.ref); break;
    }
    // S106 R114: a list of GameObject references picks each element in the Scene view
    ScriptValuePick pick;
    pick.referrers = entities;
    pick.scriptIndex = static_cast<uint32_t>(scriptIdx);
    pick.property = prop.name;
    const bool pickable = prop.type == ScriptPropertyType::List && prop.elementType == ScriptPropertyType::EntityReference;
    const ScriptValueEdit edit = drawScriptValue(project, sceneProject, prop, value, propertyId, pickable ? &pick : nullptr);
    if (edit.changed) {
        for (Entity entity : entities) {
            if (const ScriptPropertyList* list = std::get_if<ScriptPropertyList>(&value)) {
                cmd = new PropertyCmd<ScriptPropertyList>(project, sceneProject->id, entity, cpType, propertyId, *list, onValueChanged);
            } else if (const AssetRef* ref = std::get_if<AssetRef>(&value)) {
                cmd = new PropertyCmd<AssetRef>(project, sceneProject->id, entity, cpType, propertyId, *ref, onValueChanged);
            } else if (const int* number = std::get_if<int>(&value)) {
                cmd = new PropertyCmd<int>(project, sceneProject->id, entity, cpType, propertyId, *number, onValueChanged);
            } else if (const float* real = std::get_if<float>(&value)) {
                cmd = new PropertyCmd<float>(project, sceneProject->id, entity, cpType, propertyId, *real, onValueChanged);
            } else if (const std::string* text = std::get_if<std::string>(&value)) {
                cmd = new PropertyCmd<std::string>(project, sceneProject->id, entity, cpType, propertyId, *text, onValueChanged);
            } else {
                continue;
            }
            CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
        }
    }
    if (!edit.editing && cmd) {
        cmd->setNoMerge();
        cmd = nullptr;
    }
}

// S106 R115: a script property's declared header (a row above it), its tooltip on the label and R45's
// error mark before the label, which no setting hides
void editor::InspectorWindow::drawScriptPropertyAttributes(const ScriptProperty& prop){
    const ScriptPropertyAttributes& a = prop.attributes;
    if (!a.header.empty()){
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::PushFont(App::getBoldFont(), 0.0f);
        ImGui::TextUnformatted(a.header.c_str());
        ImGui::PopFont();
    }
    propertyLabelTooltip = a.tooltip;
    const std::vector<ScriptPropertyIssue> issues = scriptPropertyIssues(prop);
    if (issues.empty()) return;
    std::string text;
    for (const ScriptPropertyIssue& issue : issues) text += (text.empty() ? "" : "\n") + issue.message + ": " + issue.fix;
    propertyLabelPrefix = [text, name = prop.name]() {
        ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), ICON_FA_CIRCLE_EXCLAMATION);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", text.c_str());
        UIProbe::item("inspector.scriptPropertyError." + name);
    };
}

void editor::InspectorWindow::drawScriptComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    if (entities.empty()) return;

    ScriptComponent& firstScriptComp = sceneProject->scene->getComponent<ScriptComponent>(entities[0]);

    // Identify common scripts by index
    std::vector<size_t> commonIndices;
    for (size_t i = 0; i < firstScriptComp.scripts.size(); i++) {
        const ScriptEntry& refScript = firstScriptComp.scripts[i];
        bool isCommon = true;
        for (size_t e = 1; e < entities.size(); e++) {
            ScriptComponent& otherScriptComp = sceneProject->scene->getComponent<ScriptComponent>(entities[e]);
            if (i >= otherScriptComp.scripts.size()) {
                isCommon = false;
                break;
            }
            const ScriptEntry& otherScript = otherScriptComp.scripts[i];
            // headerPath is where the properties come from, so entries not sharing it differ
            if (refScript.type != otherScript.type ||
                refScript.className != otherScript.className ||
                refScript.path != otherScript.path ||
                refScript.headerPath != otherScript.headerPath) {
                isCommon = false;
                break;
            }
        }
        if (isCommon) {
            commonIndices.push_back(i);
        }
    }

    beginTable(cpType, getLabelSize("Scripts"), "script_component_header");
    prefabRowProperty = "scripts";
    propertyHeader("Scripts", -1, false, false);
    ImGui::Text("%zu", firstScriptComp.scripts.size());
    const bool playing = project->isAnyScenePlaying();
    if (drawSummaryAddButton(ICON_FA_PLUS " Add Script##script_add", 0.0f, !playing, "Stop Play to add scripts")) {
        ImGui::OpenPopup("script_add_menu");
    }
    UIProbe::item("inspector.addScript");
    drawAddScriptPopup(sceneProject, entities);
    endTable();

    if (commonIndices.empty()) {
        if (entities.size() > 1) {
            textfit::wrappedDisabled("Select a single GameObject to view script details");
        }
        return;
    }

    bool removedScriptThisFrame = false;

    for (size_t scriptIdx : commonIndices) {
        if (removedScriptThisFrame) break; // Avoid using invalidated references after removal

        ScriptEntry& script = firstScriptComp.scripts[scriptIdx];

        ImGui::PushID(static_cast<int>(scriptIdx));

        std::string scriptLabel = script.className.empty() ? "Unnamed Script" : script.className;
        std::string typeLabel;
        if (script.type == ScriptType::CPP) {
            typeLabel = " [C++]";
        } else if (script.type == ScriptType::LUA) {
            typeLabel = " [Lua]";
        }

        const float indentation = 10.0f;

        // Indent to show scripts are nested inside ScriptComponent
        ImGui::Indent(indentation);

        // Custom styling for script headers
        ImGui::PushStyleColor(ImGuiCol_Header, Theme::Colors::NestedHeader);
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, Theme::Colors::NestedHeaderHovered);
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, Theme::Colors::NestedHeaderActive);

        // Add icon to distinguish from component headers
        std::string headerText = ICON_FA_FILE_CODE " " + scriptLabel + typeLabel;

        // AllowOverlap so the trailing trash button can receive clicks
        bool headerOpen = ImGui::CollapsingHeader(
            headerText.c_str(),
            ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap);

        const ImVec2 headerMin = ImGui::GetItemRectMin();
        const ImVec2 headerMax = ImGui::GetItemRectMax();
        const ImVec2 cursorAfterHeader = ImGui::GetCursorPos();

        auto removeScriptAtIndex = [&]() {
            for (const Entity& entity : entities) {
                ScriptComponent& sc = sceneProject->scene->getComponent<ScriptComponent>(entity);
                std::vector<ScriptEntry> newScripts = sc.scripts;
                if (scriptIdx < newScripts.size()) {
                    newScripts.erase(newScripts.begin() + scriptIdx);
                    project->updateScriptProperties(sceneProject, entity, newScripts);
                    cmd = new PropertyCmd<std::vector<ScriptEntry>>(project, sceneProject->id, entity, ComponentType::ScriptComponent, "scripts", newScripts);
                    CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
                }
            }
            if (cmd) cmd->setNoMerge();
            removedScriptThisFrame = true;
        };

        // Context menu must run while the header is still the last item
        if (ImGui::BeginPopupContextItem(("script_options_menu_" + std::to_string(scriptIdx)).c_str())) {
            ImGui::TextDisabled("Script options");
            ImGui::Separator();

            bool canMoveUp = scriptIdx > 0;
            if (ImGui::MenuItem(ICON_FA_ARROW_UP " Move Up", nullptr, false, canMoveUp)) {
                for (const Entity& entity : entities) {
                    ScriptComponent& sc = sceneProject->scene->getComponent<ScriptComponent>(entity);
                    std::vector<ScriptEntry> newScripts = sc.scripts;
                    if (scriptIdx < newScripts.size() && scriptIdx > 0) {
                        std::swap(newScripts[scriptIdx], newScripts[scriptIdx - 1]);

                        project->updateScriptProperties(sceneProject, entity, newScripts);

                        cmd = new PropertyCmd<std::vector<ScriptEntry>>(project, sceneProject->id, entity, ComponentType::ScriptComponent, "scripts", newScripts);
                        CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
                    }
                }
                if (cmd) cmd->setNoMerge();
            }

            bool canMoveDown = scriptIdx < firstScriptComp.scripts.size() - 1;
            if (ImGui::MenuItem(ICON_FA_ARROW_DOWN " Move Down", nullptr, false, canMoveDown)) {
                for (const Entity& entity : entities) {
                    ScriptComponent& sc = sceneProject->scene->getComponent<ScriptComponent>(entity);
                    std::vector<ScriptEntry> newScripts = sc.scripts;
                    if (scriptIdx < newScripts.size() - 1) {
                        std::swap(newScripts[scriptIdx], newScripts[scriptIdx + 1]);

                        project->updateScriptProperties(sceneProject, entity, newScripts);

                        cmd = new PropertyCmd<std::vector<ScriptEntry>>(project, sceneProject->id, entity, ComponentType::ScriptComponent, "scripts", newScripts);
                        CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
                    }
                }
                if (cmd) cmd->setNoMerge();
            }

            if (ImGui::MenuItem(ICON_FA_TRASH " Remove")) {
                removeScriptAtIndex();
            }

            ImGui::EndPopup();
        }

        // Trash button overlaid on the right of the collapsing header
        if (!removedScriptThisFrame) {
            const float framePadX = ImGui::GetStyle().FramePadding.x / 4.0f;
            const ImVec2 deleteButtonSize(ImGui::CalcTextSize(ICON_FA_TRASH_CAN).x + framePadX * 2.0f, 0.0f);

            ImGui::SetCursorScreenPos(ImVec2(
                headerMax.x - deleteButtonSize.x,
                headerMin.y + (headerMax.y - headerMin.y - ImGui::GetFrameHeight()) * 0.5f));

            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(framePadX, ImGui::GetStyle().FramePadding.y));
            const bool removeClicked = ImGui::Button(ICON_FA_TRASH_CAN "##delete_script", deleteButtonSize);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Remove script");
            }
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);

            if (removeClicked) {
                removeScriptAtIndex();
            }
        }

        if (headerOpen && !removedScriptThisFrame) {
            ImGui::SetCursorPos(cursorAfterHeader);
            ImGui::Unindent(indentation); // Unindent for content

            beginTable(cpType, getLabelSize("Script", false), "script_" + std::to_string(scriptIdx));

            // Path and enabled status
            propertyHeader("Script");

            // Enabled Checkbox Logic
            bool allEnabled = true;
            bool anyEnabled = false;
            for (const Entity& e : entities) {
                bool en = sceneProject->scene->getComponent<ScriptComponent>(e).scripts[scriptIdx].enabled;
                if (en) anyEnabled = true;
                else allEnabled = false;
            }

            bool enabled = allEnabled;
            bool mixed = anyEnabled && !allEnabled;

            if (mixed) ImGui::PushStyleColor(ImGuiCol_CheckMark, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
            ImGui::Checkbox(("##script_enabled_" + std::to_string(scriptIdx)).c_str(), &enabled);
            UIProbe::item("inspector.scriptEnabled." + std::to_string(scriptIdx));
            if (mixed) ImGui::PopStyleColor();

            if (ImGui::IsItemDeactivatedAfterEdit()) {
                // after this frame's drawing: in Play it runs onEnable / onDisable, which may move
                // the components `script` and the loop below point into (deferredCommands)
                const std::string propName = "scripts[" + std::to_string(scriptIdx) + "].enabled";
                const uint32_t commandSceneId = project->getSelectedSceneId();
                const uint32_t stateSceneId = sceneProject->id;
                const std::vector<Entity> targets = entities;
                deferredCommands.push_back([this, propName, commandSceneId, stateSceneId, targets, enabled]() {
                    if (!project->getScene(stateSceneId)) return;
                    Command* last = nullptr;
                    for (const Entity& entity : targets) {
                        last = new PropertyCmd<bool>(project, stateSceneId, entity, ComponentType::ScriptComponent, propName, enabled);
                        CommandHandle::get(commandSceneId)->addCommand(last);
                    }
                    if (last) last->setNoMerge();
                });
            }

            ImGui::SameLine();
            ImGui::TextUnformatted(script.className.c_str());
            if (script.path.empty() && script.headerPath.empty()) {
                // an entry saved without a file (Add Script made them once): it runs nothing
                ImGui::SameLine();
                ImGui::TextColored(Theme::Colors::WarningText, "No file: pick one or remove the entry");
            }

            // in Play, where the script is in its lifecycle (as get_runtime_entity reports it)
            if (entities.size() == 1 && ScriptRuntime::hasStarted(sceneProject->scene)) {
                const ScriptEntry& live = sceneProject->scene->getComponent<ScriptComponent>(entities[0]).scripts[scriptIdx];
                const ScriptState* state = ScriptRuntime::getState(live.instance);
                const char* status = nullptr;
                const char* help = nullptr;
                if (!live.instance) {
                    status = "not running";
                    help = "No instance: the script failed to load (see the Console) or its C++ class is not built.";
                } else if (state && state->destroyed) {
                    status = "destroyed";
                    help = "onDestroy ran.";
                } else if (!state || !state->initialized) {
                    status = "not initialized";
                    help = "The GameObject has not been active yet: init runs when it is first activated.";
                } else if (state->started) {
                    status = state->enabledLatch ? "started" : "started, inactive";
                    help = state->enabledLatch ? "init, onEnable and start ran." : "start ran; the script is disabled or its GameObject inactive now (onDisable ran).";
                } else if (state->enabledLatch) {
                    status = "waiting to start";
                    help = "onEnable ran; start runs at the beginning of the next frame.";
                } else {
                    status = "initialized";
                    help = "init ran; onEnable and start wait until the script is enabled and its GameObject active.";
                }
                ImGui::SameLine();
                ImGui::TextDisabled("(%s)", status);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", help);
                }
            }

            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x / 3.0, ImGui::GetStyle().FramePadding.y / 2.0));

            if (ImGui::Button((ICON_FA_PEN_TO_SQUARE "##edit_name_" + std::to_string(scriptIdx)).c_str())) {
                ImGui::OpenPopup(("Edit Script##" + std::to_string(scriptIdx)).c_str());
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip(script.type == ScriptType::LUA ? "Edit script details: source file"
                                                                 : "Edit script details: class name, header and source files");
            }

            ImGui::PopStyleVar();

            ImGui::SetNextWindowSizeConstraints(ImVec2(23 * ImGui::GetFontSize(), 0), ImVec2(FLT_MAX, FLT_MAX));
            if (ImGui::BeginPopup(("Edit Script##" + std::to_string(scriptIdx)).c_str())) {
                ImGui::Text("Edit Script Details");
                ImGui::Separator();

                static char nameBuffer[128];
                static char sourceBuffer[256];
                static char headerBuffer[256];

                std::filesystem::path projectPath = project->getProjectPath();
                std::filesystem::path srcPath(script.path);
                std::filesystem::path hdrPath(script.headerPath);
                if (ImGui::IsWindowAppearing()) {
                    strncpy(nameBuffer, script.className.c_str(), sizeof(nameBuffer) - 1);
                    nameBuffer[sizeof(nameBuffer) - 1] = '\0';

                    strncpy(sourceBuffer, srcPath.filename().string().c_str(), sizeof(sourceBuffer) - 1);
                    sourceBuffer[sizeof(sourceBuffer) - 1] = '\0';

                    strncpy(headerBuffer, hdrPath.filename().string().c_str(), sizeof(headerBuffer) - 1);
                    headerBuffer[sizeof(headerBuffer) - 1] = '\0';
                }

                bool changed = false;
                float secondColSize = 15 * ImGui::GetFontSize();

                beginTable(cpType, getLabelSize("Source Path"), "edit_script_details");

                if (script.type == ScriptType::LUA) {
                    // a Lua script's name is its file name: it follows the Source File
                    propertyHeader("Module", secondColSize);
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
                    ImGui::InputText("##new_name", nameBuffer, sizeof(nameBuffer), ImGuiInputTextFlags_ReadOnly);
                    ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("The module name is the file name: pick another Source File to change it");
                    }
                } else {
                    propertyHeader("Class Name", secondColSize);
                    if (ImGui::InputText("##new_name", nameBuffer, sizeof(nameBuffer),
                            ImGuiInputTextFlags_CallbackCharFilter,
                            ScriptCreateDialog::classNameCharFilter)) {
                        // Edit happening
                    }
                    if (ImGui::IsItemDeactivatedAfterEdit()) {
                        changed = true;
                    }
                }

                float openBtnWidth = ImGui::CalcTextSize(ICON_FA_FOLDER_OPEN).x + ImGui::GetStyle().FramePadding.x * 2.0f;
                float clearBtnWidth = ImGui::CalcTextSize(ICON_FA_XMARK).x + ImGui::GetStyle().FramePadding.x * 2.0f;
                float btnSpacing = ImGui::GetStyle().ItemSpacing.x;

                // Header Path
                if (script.type != ScriptType::LUA) {
                    propertyHeader("Header File", secondColSize);
                    ImGui::SetNextItemWidth(secondColSize - openBtnWidth - clearBtnWidth - btnSpacing * 2.0f);

                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
                    ImGui::InputText("##new_header", headerBuffer, sizeof(headerBuffer), ImGuiInputTextFlags_ReadOnly);
                    ImGui::PopStyleColor();
                    if (!hdrPath.empty() && ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("%s", hdrPath.string().c_str());
                    }

                    ImGui::SameLine();
                    if (ImGui::Button(ICON_FA_FOLDER_OPEN "##header_btn")) {
                        fs::path startDirectory = projectPath;
                        if (!script.headerPath.empty()) {
                            fs::path fullHdrPath(script.headerPath);
                            if (fullHdrPath.is_relative()) fullHdrPath = projectPath / fullHdrPath;
                            startDirectory = fullHdrPath.parent_path();
                        }
                        std::string selected = FileDialogs::openFileDialog(
                            startDirectory.string(), FILE_DIALOG_SCRIPT);
                        if (!selected.empty()) {
                            std::filesystem::path p(selected);
                            if (!Util::isHeaderFile(p.string())) {
                                Backend::getApp().registerAlert("Error", "Select a C++ header file.");
                            } else if (!Util::isInsidePath(p, projectPath)) {
                                Backend::getApp().registerAlert("Error", "File must be inside project directory.");
                            } else {
                                std::error_code ec;
                                std::filesystem::path rel = std::filesystem::relative(p, projectPath, ec);
                                if (!ec) {
                                    hdrPath = rel;
                                    strncpy(headerBuffer, rel.filename().string().c_str(), sizeof(headerBuffer) - 1);
                                    headerBuffer[sizeof(headerBuffer) - 1] = '\0';
                                    changed = true;
                                } else {
                                    Backend::getApp().registerAlert("Error", "File must be inside project directory.");
                                }
                            }
                        }
                    }
                    ImGui::SameLine();
                    ImGui::BeginDisabled(hdrPath.empty());
                    if (ImGui::Button(ICON_FA_XMARK "##header_clear")) {
                        hdrPath = "";
                        headerBuffer[0] = '\0';
                        changed = true;
                    }
                    ImGui::EndDisabled();
                }

                // Source Path
                propertyHeader("Source File", secondColSize);
                ImGui::SetNextItemWidth(secondColSize - openBtnWidth - clearBtnWidth - btnSpacing * 2.0f);

                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
                ImGui::InputText("##new_source", sourceBuffer, sizeof(sourceBuffer), ImGuiInputTextFlags_ReadOnly);
                ImGui::PopStyleColor();
                if (!srcPath.empty() && ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", srcPath.string().c_str());
                }

                ImGui::SameLine();
                if (ImGui::Button(ICON_FA_FOLDER_OPEN "##source_btn")) {
                    const fs::path sourceRoot = script.type == ScriptType::LUA
                        ? project->getLuaPath() : projectPath;
                    fs::path startDirectory = sourceRoot;
                    if (!script.path.empty()) {
                        fs::path fullSrcPath = script.type == ScriptType::LUA
                            ? project->resolveLuaPath(script.path) : projectPath / fs::path(script.path);
                        startDirectory = fullSrcPath.parent_path();
                    }
                    std::string selected = FileDialogs::openFileDialog(
                        startDirectory.string(), FILE_DIALOG_SCRIPT);
                    if (!selected.empty()) {
                        std::filesystem::path p(selected);
                        const bool validType = script.type == ScriptType::LUA
                            ? Util::isLuaFile(p.string())
                            : Util::isSourceFile(p.string());
                        if (!validType) {
                            Backend::getApp().registerAlert("Error", script.type == ScriptType::LUA
                                ? "Select a Lua script file."
                                : "Select a C++ source file.");
                        } else {
                            // Lua sources are stored relative to the Lua root ("lua://")
                            if (!Util::isInsidePath(p, sourceRoot)) {
                                Backend::getApp().registerAlert("Error", script.type == ScriptType::LUA
                                    ? "File must be inside the Lua directory."
                                    : "File must be inside project directory.");
                            } else {
                                std::error_code ec;
                                std::filesystem::path rel = std::filesystem::relative(p, sourceRoot, ec);
                                if (!ec) {
                                    srcPath = rel;
                                    strncpy(sourceBuffer, rel.filename().string().c_str(), sizeof(sourceBuffer) - 1);
                                    sourceBuffer[sizeof(sourceBuffer) - 1] = '\0';
                                    changed = true;
                                } else {
                                    Backend::getApp().registerAlert("Error", "File must be inside project directory.");
                                }
                            }
                        }
                    }
                }
                ImGui::SameLine();
                ImGui::BeginDisabled(srcPath.empty());
                if (ImGui::Button(ICON_FA_XMARK "##source_clear")) {
                    srcPath = "";
                    sourceBuffer[0] = '\0';
                    changed = true;
                }
                ImGui::EndDisabled();

                endTable();

                if (changed) {
                    std::string newName = nameBuffer;
                    std::string newSource = FileUtils::pathToGenericUtf8(srcPath);
                    std::string newHeader = FileUtils::pathToGenericUtf8(hdrPath);

                    // Empty class name falls back to header (or source) filename stem
                    if (newName.empty()) {
                        newName = !hdrPath.empty() ? hdrPath.stem().string() : srcPath.stem().string();
                    }
                    // a Lua module is named by its file (unchanged when the file is cleared)
                    if (script.type == ScriptType::LUA && !srcPath.empty()) {
                        newName = srcPath.stem().string();
                        strncpy(nameBuffer, newName.c_str(), sizeof(nameBuffer) - 1);
                        nameBuffer[sizeof(nameBuffer) - 1] = '\0';
                    }

                    // Normalize to a valid C++ identifier - the same rule the Create
                    // Script dialog uses - since className is emitted verbatim as a
                    // class token by the code generator. Reflect it back in the field.
                    if (!newName.empty() && script.type != ScriptType::LUA) {
                        newName = toIdentifier(newName);
                        strncpy(nameBuffer, newName.c_str(), sizeof(nameBuffer) - 1);
                        nameBuffer[sizeof(nameBuffer) - 1] = '\0';
                    }

                    for (const Entity& entity : entities) {
                        ScriptComponent& sc = sceneProject->scene->getComponent<ScriptComponent>(entity);
                        std::vector<ScriptEntry> newScripts = sc.scripts;
                        if (scriptIdx < newScripts.size()) {
                            newScripts[scriptIdx].className = newName;
                            newScripts[scriptIdx].path = newSource;
                            if (script.type != ScriptType::LUA) {
                                newScripts[scriptIdx].headerPath = newHeader;
                                if (newHeader.empty()) {
                                    newScripts[scriptIdx].properties.clear();
                                }
                            } else {
                                if (newSource.empty()) {
                                    newScripts[scriptIdx].properties.clear();
                                }
                            }

                            const ScriptEntry& updated = newScripts[scriptIdx];
                            bool hasAnyPath = !updated.path.empty() || !updated.headerPath.empty();
                            if (hasAnyPath) {
                                project->updateScriptProperties(sceneProject, entity, newScripts);
                            }

                            cmd = new PropertyCmd<std::vector<ScriptEntry>>(project, sceneProject->id, entity, ComponentType::ScriptComponent, "scripts", newScripts);
                            CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
                        }
                    }
                    if (cmd) cmd->setNoMerge();
                }

                ImGui::EndPopup();
            }

            ImGui::SameLine();

            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x / 3.0, ImGui::GetStyle().FramePadding.y / 2.0));

            // Resolve header path (if present)
            std::filesystem::path projectPath = project->getProjectPath();
            std::filesystem::path hdrPath = script.headerPath;
            bool hasHeader = !script.headerPath.empty();
            if (hasHeader) {
                if (hdrPath.is_relative()) hdrPath = projectPath / hdrPath;
            }
            bool hdrExists = hasHeader && std::filesystem::exists(hdrPath);
            ImGui::BeginDisabled(!hdrExists);
            if (ImGui::Button((ICON_FA_FILE_LINES "##open_hdr_" + std::to_string(scriptIdx)).c_str())) {
                Backend::getApp().getCodeEditor()->openFile(hdrPath.string(), true);
            }
            if (ImGui::IsItemHovered()) {
                if (hdrExists){
                    ImGui::SetTooltip("Header: %s", script.headerPath.c_str());
                } else if (hasHeader) {
                    ImGui::SetTooltip("Header file not found");
                }
            }
            ImGui::EndDisabled();

            ImGui::SameLine();

            // Resolve source path: Lua sources are stored relative to the Lua root
            std::filesystem::path srcPath = script.type == ScriptType::LUA
                ? project->resolveLuaPath(script.path) : std::filesystem::path(script.path);
            if (srcPath.is_relative()) srcPath = projectPath / srcPath;
            bool srcExists = !script.path.empty() && std::filesystem::exists(srcPath);
            ImGui::BeginDisabled(!srcExists);
            if (ImGui::Button((ICON_FA_FILE_CODE "##open_src_" + std::to_string(scriptIdx)).c_str())) {
                Backend::getApp().getCodeEditor()->openFile(srcPath.string(), true);
            }
            if (ImGui::IsItemHovered()) {
                if (srcExists){
                    ImGui::SetTooltip("Source: %s", script.path.c_str());
                } else if (!script.path.empty()) {
                    ImGui::SetTooltip("Source file not found");
                }
            }
            ImGui::EndDisabled();

            ImGui::PopStyleVar();

            // during Play: what the script started and is still running (coroutines, timers)
            if (entities.size() == 1 && script.instance) {
                // the owner: a Lua instance's ref, a C++ script's ScriptBase
                const void* owner = script.type == ScriptType::CPP && script.cppScript ? static_cast<const void*>(script.cppScript) : script.instance;
                const size_t coroutines = ScriptScheduler::coroutineCountOf(owner);
                const size_t timers = ScriptScheduler::timerCountOf(owner);
                if (coroutines > 0 || timers > 0) {
                    propertyHeader("Running");
                    ImGui::TextDisabled("Coroutines: %zu, Timers: %zu", coroutines, timers);
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("Started by this script (self:startCoroutine, self:invoke): coroutines stop when the "
                                          "GameObject is deactivated, timers when it is destroyed");
                    }
                }
            }

            endTable();

            // Display script properties if available
            if (!script.properties.empty()) {
                separatorText("Properties");

                ImGui::BeginDisabled(!enabled && !mixed);

                // Compute dynamic first column width based on longest property label
                float maxPropLabelSize = 0;
                for (const ScriptProperty& prop : script.properties) {
                    std::string displayName = prop.displayName.empty() ? prop.name : prop.displayName;
                    float size = getLabelSize(displayName);
                    if (size > maxPropLabelSize)
                        maxPropLabelSize = size;
                }

                beginTable(cpType, maxPropLabelSize, "script_properties_" + std::to_string(scriptIdx));

                for (size_t propIdx = 0; propIdx < script.properties.size(); propIdx++) {
                    // what the script declares besides the type (S106 R43 to R45), read from the script
                    const ScriptProperty prop = ScriptFieldInfo::withAttributes(project, script, script.properties[propIdx]);

                    std::string propertyId = "scripts[" + std::to_string(scriptIdx) + "]." + prop.name;
                    std::string displayName = prop.displayName.empty() ? prop.name : prop.displayName;
                    // S106 R80: a field of a linked map, read-only (its own drawers too)
                    const bool mapOwnedField = std::any_of(entities.begin(), entities.end(), [&](Entity entity){
                        return tilemapimport::fileOwned(project, sceneProject, entity, cpType, propertyId);
                    });
                    struct MapOwnedField{
                        bool locked;
                        ~MapOwnedField(){ if (locked) ImGui::EndDisabled(); }
                    } mapOwnedFieldLock{mapOwnedField};
                    if (mapOwnedField) ImGui::BeginDisabled(true);
                    drawScriptPropertyAttributes(prop);

                    RowPropertyType propType = scriptPropertyTypeToRowPropertyType(prop.type);

                    RowSettings propSettings;
                    propSettings.onValueChanged = [sceneProject, entities, scriptIdx, propName = prop.name]() {
                        for (const Entity& e : entities) {
                            ScriptComponent& sc = sceneProject->scene->getComponent<ScriptComponent>(e);
                            if (scriptIdx < sc.scripts.size()) {
                                ScriptEntry& se = sc.scripts[scriptIdx];
                                for (ScriptProperty& sp : se.properties) {
                                    if (sp.name == propName) {
                                        sp.syncToMember();
                                        break;
                                    }
                                }
                            }
                        }
                    };

                    if (prop.type == ScriptPropertyType::Prefab) {
                        // the label as the other rows draw it (a prefab instance's overrides shown)
                        prefabRowProperty = propertyId;
                        propertyHeader(displayName, -1, false, false);
                        prefabRowProperty.clear();
                        drawPrefabScriptProperty(project, sceneProject, entities, cpType, propertyId, propSettings.onValueChanged, cmd, finishProperty);
                        continue;
                    }
                    const bool attributeEditor = prop.type == ScriptPropertyType::Enum ||
                        ((prop.type == ScriptPropertyType::Int || prop.type == ScriptPropertyType::Float) &&
                         (prop.attributes.hasRange() || prop.attributes.step > 0.0)) ||
                        (prop.type == ScriptPropertyType::String && prop.attributes.multiline);
                    if (prop.type == ScriptPropertyType::List || prop.isDataAssetReference() || attributeEditor) {
                        prefabRowProperty = propertyId;
                        propertyHeader(displayName, -1, false, false);
                        prefabRowProperty.clear();
                        drawScriptValueProperty(project, sceneProject, entities, cpType, propertyId, prop, propSettings.onValueChanged, cmd, scriptIdx);
                        continue;
                    }
                    if (prop.type == ScriptPropertyType::Asset) {
                        prefabRowProperty = propertyId;
                        propertyHeader(displayName, -1, false, false);
                        prefabRowProperty.clear();
                        drawAssetScriptProperty(project, sceneProject, entities, cpType, propertyId, prop.assetType, propSettings.onValueChanged, cmd, finishProperty);
                        continue;
                    }

                    propertyRow(propType, cpType, propertyId, displayName, sceneProject, entities, propSettings);
                }

                endTable();

                ImGui::EndDisabled();
            }

            ImGui::Indent(indentation); // Re-indent after content
        }

        ImGui::PopStyleColor(3);
        ImGui::Unindent(indentation);

        ImGui::PopID();
    }
}

void editor::InspectorWindow::drawSkyboxComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    beginTable(cpType, getLabelSize("Default sky"), "default_sky");

    bool allDefault = true;
    for (auto& entity : entities){
        PropertyData prop = Catalog::getProperty(sceneProject->scene, entity, cpType, "texture");
        Texture* tex = static_cast<Texture*>(prop.ref);
        if (tex->getId() != "editor:resources:default_sky") {
            allDefault = false;
            break;
        }
    }

    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Default sky");
    ImGui::TableNextColumn();

    if (allDefault) ImGui::BeginDisabled();
    if (ImGui::Button("Apply")){
        for (auto& entity : entities){
            Texture newTex;

            ProjectUtils::setDefaultSkyTexture(newTex);

            cmd = new PropertyCmd<Texture>(project, sceneProject->id, entity, cpType, "texture", newTex, nullptr);
            CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
        }
    }
    if (allDefault) ImGui::EndDisabled();

    endTable();

    drawCustomShaderRow(cpType, ShaderType::SKYBOX, sceneProject, entities);

    separatorText("Skybox Settings");

    beginTable(cpType, getLabelSize("Rotation"), "sky_settings");

    RowSettings visibleSettings;
    visibleSettings.help = "When disabled, the sky is not drawn but still provides image-based lighting to meshes.";
    propertyRow(RowPropertyType::Bool, cpType, "visible", "Visible", sceneProject, entities, visibleSettings);
    propertyRow(RowPropertyType::TextureCube, cpType, "texture", "Texture", sceneProject, entities);
    propertyRow(RowPropertyType::Color4L, cpType, "color", "Color", sceneProject, entities);
    propertyRow(RowPropertyType::Float, cpType, "rotation", "Rotation", sceneProject, entities);

    endTable();

    // S99 R28: the sun of the sky's HDR image as the scene's main Directional Light
    separatorText("Sun");
    beginTable(cpType, getLabelSize("Remove Sun Disc"), "sky_sun");
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Remove Sun Disc");
    ImGui::SetItemTooltip("Also turn on the sky images' Remove Sun Disc import setting: the cook clamps the sun's disc to the sky "
                          "around it, so image-based lighting does not count the sun the light now gives. HDR images only.");
    ImGui::TableNextColumn();
    ImGui::Checkbox("##extract_sun_remove_disc", &extractSunRemoveDisc);
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TableNextColumn();
    if (ImGui::Button(ICON_FA_SUN " Extract Sun")) {
        ExtractSunResult result;
        std::string error;
        extractSunFailed = !ExtractSun::apply(project, sceneProject->id, extractSunRemoveDisc, result, error);
        if (extractSunFailed) {
            extractSunMessage = error;
        } else {
            char text[160];
            std::snprintf(text, sizeof(text), "%s the Directional Light: intensity %.3g%s, the sun %.0fx the sky's mean.",
                          result.created ? "Created" : "Aligned", result.intensity, result.unit == LightUnit::LUX ? " lux" : "",
                          result.peakRatio);
            extractSunMessage = text;
        }
    }
    ImGui::SetItemTooltip("Finds the sun in the sky's HDR image (the brightest spot, at least 20 times the sky's mean) and sets the "
                          "scene's main Directional Light to its direction, colour and intensity, creating one when there is none, "
                          "so the sun casts shadows. One undo step.");
    if (!extractSunMessage.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        if (extractSunFailed)
            ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION " %s", extractSunMessage.c_str());
        else
            ImGui::TextDisabled("%s", extractSunMessage.c_str());
        ImGui::PopTextWrapPos();
    }
    endTable();
}

namespace jasperengine::editor::inspectortilemap {

    // the Grid's layers in draw order: Order in Layer, then the hierarchy's
    std::vector<Entity> gridLayersByOrder(Scene* scene, Entity grid) {
        std::vector<Entity> layers;
        auto system = scene->getSystem<TilemapSystem>();
        auto components = scene->getComponentArray<TilemapLayerComponent>();
        for (size_t i = 0; i < components->size(); i++) {
            if (system && system->findGrid(components->getEntity(i)) == grid) layers.push_back(components->getEntity(i));
        }
        std::stable_sort(layers.begin(), layers.end(), [&](Entity a, Entity b) {
            return tilemapmesh::sortingOrder(scene, a) < tilemapmesh::sortingOrder(scene, b);
        });
        return layers;
    }

    constexpr const char* kLayerRowPayload = "TILEMAP_LAYER_ROW";

}

void editor::InspectorWindow::drawGridComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities) {
    if (entities.empty()) return;
    Scene* scene = sceneProject->scene;
    const reflect::ComponentDesc* desc = reflect::find(cpType);
    RowSettings base;
    if (desc && desc->edited) {
        auto edited = desc->edited;
        base.onValueChanged = [scene, entities, edited]() {
            for (Entity entity : entities) edited(scene, entity);
        };
    }
    RowSettings layout = base;
    layout.enumEntries = enumEntries(reflect::enums::kTileGridLayout);
    RowSettings plane = base;
    plane.enumEntries = enumEntries(reflect::enums::kTileGridPlane);
    plane.help = "XY for 2D, XZ for 3D boards";
    RowSettings axis = base;
    axis.enumEntries = enumEntries(reflect::enums::kStaggerAxis);
    RowSettings index = base;
    index.enumEntries = enumEntries(reflect::enums::kStaggerIndex);
    RowSettings side = base;
    side.help = "The hexagon's side; 0: a regular hexagon in the cell";

    const GridComponent& grid = scene->getComponent<GridComponent>(entities[0]);
    beginTable(cpType, getLabelSize("Hex Side Length"));
    propertyRow(RowPropertyType::Enum, cpType, "layout", "Layout", sceneProject, entities, layout);
    propertyRow(RowPropertyType::Vector2, cpType, "cellSize", "Cell Size", sceneProject, entities, base);
    propertyRow(RowPropertyType::Vector2, cpType, "cellGap", "Cell Gap", sceneProject, entities, base);
    propertyRow(RowPropertyType::Enum, cpType, "plane", "Plane", sceneProject, entities, plane);
    if (grid.layout == TileGridLayout::IsometricStaggered || grid.layout == TileGridLayout::Hexagon) {
        propertyRow(RowPropertyType::Enum, cpType, "staggerAxis", "Stagger Axis", sceneProject, entities, axis);
        propertyRow(RowPropertyType::Enum, cpType, "staggerIndex", "Stagger Index", sceneProject, entities, index);
    }
    if (grid.layout == TileGridLayout::Hexagon) {
        propertyRow(RowPropertyType::FloatPositive, cpType, "hexSideLength", "Hex Side Length", sceneProject, entities, side);
    }
    endTable();

    drawLevelCheckButton(sceneProject, entities);
    if (entities.size() != 1) return;
    const Entity gridEntity = entities[0];
    const uint32_t sceneId = sceneProject->id;
    CommandHistory* history = CommandHandle::get(sceneId);

    // the layer list (R68): add, remove, drag to reorder = Order in Layer
    separatorText("Tilemap Layers");
    std::vector<Entity> layers = inspectortilemap::gridLayersByOrder(scene, gridEntity);
    Entity reorderSource = NULL_ENTITY, reorderTarget = NULL_ENTITY;
    Entity remove = NULL_ENTITY;
    for (size_t i = 0; i < layers.size(); i++) {
        const Entity layer = layers[i];
        ImGui::PushID((int)layer);
        const std::string name = scene->getEntityName(layer);
        const std::string label = std::string(ICON_FA_GRIP_LINES " ") + name + "  (Order " + std::to_string(tilemapmesh::sortingOrder(scene, layer)) + ")";
        // the row spans the width: overlap lets its x button, drawn over it, take the click; a click
        // makes it the Tile Palette's active layer (S106 R95)
        tilemap::TilemapTools& tileTools = tilemap::TilemapTools::get();
        const bool activeLayer = tileTools.activeScene() == sceneId && tileTools.activeLayer() == layer;
        if (ImGui::Selectable(label.c_str(), activeLayer, ImGuiSelectableFlags_AllowOverlap)) {
            tileTools.setActiveLayer(sceneId, layer);
            tileTools.notify("Layer: " + name);
        }
        if (ImGui::BeginDragDropSource()) {
            ImGui::SetDragDropPayload(inspectortilemap::kLayerRowPayload, &layer, sizeof(layer));
            ImGui::TextUnformatted(name.c_str());
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(inspectortilemap::kLayerRowPayload)) {
                reorderSource = *static_cast<const Entity*>(payload->Data);
                reorderTarget = layer;
            }
            ImGui::EndDragDropTarget();
        }
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight());
        if (ImGui::SmallButton(ICON_FA_XMARK "##removeLayer")) remove = layer;
        ImGui::SetItemTooltip("Delete this layer's GameObject");
        ImGui::PopID();
    }
    if (ImGui::Button(ICON_FA_PLUS " Add Layer")) {
        const size_t mark = history->mark();
        auto* create = new CreateEntityCmd(project, sceneId, "Tilemap", EntityCreationType::TILEMAP_LAYER, gridEntity, false);
        history->addCommandNoMerge(create);
        const Entity entity = create->getEntity();
        auto* properties = new MultiPropertyCmd();
        bool any = false;
        std::vector<std::string> tilesets;
        if (!layers.empty()) {
            // the next Order in Layer (R3), the active layer's tileset, else the top layer's (S106 R102)
            if (tilemapmesh::hasMesh(scene, layers.back())) {
                properties->addPropertyCmd<int>(project, sceneId, entity, ComponentType::MeshComponent, "sortingOrder",
                                                (int)tilemapmesh::sortingOrder(scene, layers.back()) + 1);
                any = true;
            }
            const Entity active = tilemap::TilemapTools::get().activeLayer();
            const Entity source = std::find(layers.begin(), layers.end(), active) != layers.end() ? active : layers.back();
            if (const TilemapLayerComponent* sibling = scene->findComponent<TilemapLayerComponent>(source); sibling && !sibling->tileset.path.empty()) {
                properties->addPropertyCmd<AssetRef>(project, sceneId, entity, ComponentType::TilemapLayerComponent, "tileset", sibling->tileset);
                any = true;
            }
        } else {
            // a first layer: the project's only tileset, or a choice of several
            tilesets = tilemap::projectTilesets(*project);
            if (tilesets.size() == 1) {
                properties->addPropertyCmd<AssetRef>(project, sceneId, entity, ComponentType::TilemapLayerComponent, "tileset",
                                                     project->makeAssetRef(tilesets.front(), AssetPathBase::Assets));
                any = true;
            }
        }
        if (any) history->addCommandNoMerge(properties);
        else delete properties;
        history->groupSince(mark, "Add Tilemap Layer");
        project->setSelectedEntity(sceneId, entity);
        if (tilesets.size() > 1) tilemap::CreateTilemapDialog::get().chooseTileset(project, sceneId, entity, tilesets);
    }
    if (remove != NULL_ENTITY) {
        history->addCommandNoMerge(new DeleteEntityCmd(project, sceneId, remove));
    }
    if (reorderSource != NULL_ENTITY && reorderTarget != NULL_ENTITY && reorderSource != reorderTarget) {
        // the dragged layer takes the target's place; orders are renumbered in steps from the lowest
        auto from = std::find(layers.begin(), layers.end(), reorderSource);
        auto to = std::find(layers.begin(), layers.end(), reorderTarget);
        if (from != layers.end() && to != layers.end()) {
            const size_t fromIndex = (size_t)(from - layers.begin()), toIndex = (size_t)(to - layers.begin());
            const Entity moved = layers[fromIndex];
            layers.erase(layers.begin() + (long)fromIndex);
            layers.insert(layers.begin() + (long)toIndex, moved);
            auto* properties = new MultiPropertyCmd();
            bool any = false;
            int order = (int)tilemapmesh::sortingOrder(scene, layers[0]);
            for (size_t i = 0; i < layers.size(); i++, order++) {
                if (tilemapmesh::sortingOrder(scene, layers[i]) != order) {
                    properties->addPropertyCmd<int>(project, sceneId, layers[i], ComponentType::MeshComponent, "sortingOrder", order);
                    any = true;
                }
            }
            if (any) {
                properties->setNoMerge();
                history->addCommandNoMerge(properties);
            } else {
                delete properties;
            }
        }
    }

    // Import Source, Linked, Reimport (R47, R68)
    separatorText("Import");
    RowSettings linked = base;
    linked.help = "The layers are read-only and re-import when the source map changes";
    beginTable(cpType, getLabelSize("Import Source"));
    propertyRow(RowPropertyType::Asset, cpType, "importSource", "Import Source", sceneProject, entities, base);
    propertyRow(RowPropertyType::Bool, cpType, "linked", "Linked", sceneProject, entities, linked);
    endTable();
    ImGui::BeginDisabled(grid.importSource.empty());
    if (ImGui::Button("Reimport")) {
        tilemapimport::ImportResult result = tilemapimport::reimportLinked(project, sceneId, gridEntity);
        if (!result.ok) Out::error("Reimport: %s", result.problem.message.c_str());
    }
    ImGui::EndDisabled();
    if (grid.importSource.empty()) ImGui::SetItemTooltip("This Grid was not imported from a Tiled or LDtk map");
    // S106 R81: an earlier import keeps S50's mapping until it is upgraded (one undo step)
    if (tilemapimport::isEarlierImport(scene, gridEntity)) {
        ImGui::SameLine();
        if (ImGui::Button("Upgrade Import")) {
            const tilemapimport::MapImportResult upgraded = tilemapimport::upgradeImport(project, sceneId, gridEntity);
            if (!upgraded.ok) Out::error("Upgrade Import: %s", upgraded.problem.message.c_str());
            else if (upgraded.root != NULL_ENTITY) project->setSelectedEntity(sceneId, upgraded.root);
        }
        ImGui::SetItemTooltip("Imports the map again with Levels, Values layers and objects (S50's mapping: terrain sets and overlay layers)");
    }
}

void editor::InspectorWindow::drawTilemapLayerComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities) {
    if (entities.empty()) return;
    Scene* scene = sceneProject->scene;
    const reflect::ComponentDesc* desc = reflect::find(cpType);
    RowSettings base;
    if (desc && desc->edited) {
        auto edited = desc->edited;
        base.onValueChanged = [scene, entities, edited]() {
            for (Entity entity : entities) edited(scene, entity);
        };
    }
    RowSettings mode = base;
    mode.enumEntries = enumEntries(reflect::enums::kTilemapRenderMode);
    mode.help = "Individual sorts each tile on its own (characters walk behind tall tiles)";
    RowSettings tileset = base;
    tileset.help = "A .tileset asset";
    RowSettings chunkSize = base;
    chunkSize.help = "8, 16, 32 or 64 cells a side";
    RowSettings dual = base;
    dual.help = "Tiles drawn half a cell down-left, between four logical cells (rectangle and isometric Grids)";

    beginTable(cpType, getLabelSize("Animation Speed"));
    propertyRow(RowPropertyType::Asset, cpType, "tileset", "Tileset", sceneProject, entities, tileset);
    drawTilemapLayerRulesRows(cpType, sceneProject, entities, base);
    propertyRow(RowPropertyType::Color4L, cpType, "tint", "Tint", sceneProject, entities, base);
    propertyRow(RowPropertyType::Material, ComponentType::MeshComponent, "submeshes[0].material", "Material", sceneProject, entities, base);
    drawSortingRows(ComponentType::MeshComponent, sceneProject, entities);
    propertyRow(RowPropertyType::Enum, cpType, "mode", "Mode", sceneProject, entities, mode);
    propertyRow(RowPropertyType::Int, cpType, "chunkSize", "Chunk Size", sceneProject, entities, chunkSize);
    propertyRow(RowPropertyType::Vector2, cpType, "tileAnchor", "Tile Anchor", sceneProject, entities, base);
    propertyRow(RowPropertyType::FloatPositive, cpType, "animationSpeed", "Animation Speed", sceneProject, entities, base);
    propertyRow(RowPropertyType::Bool, cpType, "dualGrid", "Dual Grid", sceneProject, entities, dual);
    propertyRow(RowPropertyType::UInt, cpType, "seed", "Seed", sceneProject, entities, base);
    endTable();

    if (entities.size() != 1) return;
    const Entity layerEntity = entities[0];
    TilemapLayerComponent& layer = scene->getComponent<TilemapLayerComponent>(layerEntity);
    const TileCells& cells = layer.cells.read();
    const CellRect used = cells.usedRect();
    char rect[96] = "(empty)";
    if (!used.isEmpty()) std::snprintf(rect, sizeof(rect), "(%d, %d) to (%d, %d)", used.minX, used.minY, used.maxX, used.maxY);
    separatorText("Cells");
    ImGui::TextDisabled("Used Rect  %s", rect);
    ImGui::TextDisabled("Cells %u   Chunks %u", layer.cellCount, layer.chunkCount);

    const uint32_t sceneId = sceneProject->id;
    auto system = scene->getSystem<TilemapSystem>();
    const Entity gridEntity = system ? system->findGrid(layerEntity) : NULL_ENTITY;
    const GridComponent* grid = gridEntity != NULL_ENTITY ? scene->findComponent<GridComponent>(gridEntity) : nullptr;
    const bool linked = (grid && grid->linked) || tilemapimport::linkedCells(scene, layerEntity);
    if (linked) ImGui::TextColored(Theme::Colors::WarningText, "locked_linked: unlink the import or edit the source map");

    ImGui::BeginDisabled(linked);
    if (ImGui::Button("Clear")) {
        TileCells& store = layer.cells.edit();
        std::vector<CellCoord> used_cells;
        store.forEachUsed([&](CellCoord cell, uint32_t, uint8_t) { used_cells.push_back(cell); });
        tilemap::BrushEdit edit;
        for (const CellCoord& cell : used_cells) {
            edit.patch.setValue(store, cell, 0);
            edit.patch.setTerrainValue(store, cell, TERRAIN_NONE_VALUE);
        }
        // S106 R40: an import's baked tiles go with the cells
        if (layer.tileRules.empty() && layer.bakedTiles.isSet() && !layer.bakedTiles.read().empty()) {
            TileEntries& baked = layer.bakedTiles.edit();
            for (const TileCellEntry& entry : baked.all()) {
                if (baked.at(entry.cell).empty()) continue;
                edit.baked.replaceAt(baked, entry.cell, {});
            }
        }
        CommandHandle::get(sceneId)->addCommandNoMerge(new tilemap::TilemapCellsCmd(project, sceneId, layerEntity, edit.patch.changes(), edit.baked.changes(), "Erase Tiles"));
    }
    ImGui::SameLine();
    if (ImGui::Button("Refresh Autotile")) {
        std::shared_ptr<const TilesetRuntime> runtime = layer.tileset.path.empty() ? nullptr : TilesetPool::get(layer.tileset.path);
        if (runtime && system) {
            const TileGridSpec spec = system->layerSpec(layerEntity, layer);
            tilemap::BrushTarget target{layer.cells.edit(), runtime->data.get(), spec, layer.dualGrid, layer.seed};
            tilemap::BrushEdit edit;
            if (tilemap::refreshTerrain(target, layer.cells.read().usedRectWithTerrain(), edit)) {
                CommandHandle::get(sceneId)->addCommandNoMerge(new tilemap::TilemapCellsCmd(project, sceneId, layerEntity, edit.patch.changes(), "Refresh Autotile"));
            } else {
                Out::warning("Refresh Autotile: %s", edit.error.message.c_str());
            }
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Compress Bounds")) {
        // the cell store is sparse and drops empty chunks, so its bounds are always the tight ones
        Out::info("Compress Bounds: the layer's bounds are already tight (%s)", rect);
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("The store keeps only chunks with cells, so the used rectangle is always tight");
    drawTilemapLayerRulesButtons(sceneProject, layerEntity);
}

// the legacy Free Tilemap's "Convert to Grid Tilemap" (R50, R72), with check()'s result first
void editor::InspectorWindow::drawTilemapConvertSection(SceneProject* sceneProject, Entity entity) {
    const TilemapComponent* tilemap = sceneProject->scene->findComponent<TilemapComponent>(entity);
    if (!tilemap || !tilemapmesh::hasMesh(sceneProject->scene, entity)) return;
    separatorText("Grid Tilemap");
    // drawn every frame; the check reads its textures' files (content-keyed: Inspectors may share it)
    static tilemap::ConvertCheckCache checks;
    const tilemap::ConvertCheck& check = checks.get(*tilemap, tilemapmesh::submeshTextures(sceneProject->scene, entity));
    if (check.ok) {
        ImGui::TextDisabled("Convertible: %d x %d tiles, %d rect(s)", check.tileWidth, check.tileHeight, (int)check.rects.size());
    } else {
        ImGui::TextColored(Theme::Colors::WarningText, "%s", check.problem.message.c_str());
        for (const tilemap::ConvertOffender& offender : check.offenders) {
            ImGui::BulletText("%s: %s", offender.name.c_str(), offender.reason.c_str());
        }
    }
    for (const std::string& warning : check.warnings) ImGui::TextDisabled("%s", warning.c_str());
    ImGui::BeginDisabled(!check.ok);
    if (ImGui::Button("Convert to Grid Tilemap")) {
        const tilemap::ConvertResult result = tilemap::convert(project, sceneProject->id, entity);
        if (!result.ok) Out::error("Convert to Grid Tilemap: %s", result.problem.message.c_str());
        for (const std::string& warning : result.warnings) Out::warning("Convert to Grid Tilemap: %s", warning.c_str());
    }
    ImGui::EndDisabled();
    if (!check.ok) ImGui::SetItemTooltip("%s", check.problem.fix.c_str());
}
