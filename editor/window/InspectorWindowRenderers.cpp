// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "InspectorWindowHelpers.h"

#include "animation/ModelWear.h"
#include "component/AnimatorComponent.h"
#include "util/TextFit.h"
#include "lighting/LightModeRules.h"
#include "Engine.h"
#include "component/CameraComponent.h"
#include "component/ShadowCaster2DComponent.h"
#include "EditorModal.h"
#include "window/TerrainEditWindow.h"
#include "terrainworld/TerrainWorldPanel.h"
#include "component/TerrainWorldComponent.h"
#include "InspectorWindow.h"
#include "component/TerrainComponent.h"
#include "reflect/Reflect.h"
#include "reflect/Enums.h"
#include "imgui_internal.h"
#include "util/Util.h"
#include "util/FileDialogs.h"
#include "util/FileUtils.h"
#include "util/CameraTextureLink.h"
#include "util/UIProbe.h"
#include "external/IconsFontAwesome6.h"
#include "command/CommandHandle.h"
#include "command/type/PropertyCmd.h"
#include "command/type/MultiPropertyCmd.h"
#include "command/type/ModelClearCmd.h"
#include "command/type/ModelLoadCmd.h"
#include "command/type/SetMainCameraCmd.h"
#include "command/type/AtmospherePresetCmd.h"
#include "render/AtmospherePresets.h"
#include "command/type/ScenePropertyCmd.h"
#include "util/Color.h"
#include "util/LightPhotometry.h"
#include "window/ProjectWindow.h"
#include "Backend.h"
#include "Theme.h"
#include "Widgets.h"
#include "component/ActionComponent.h"
#include "component/AnimationComponent.h"
#include "component/KeyframeTracksComponent.h"
#include "component/RotateTracksComponent.h"
#include "component/ScaleTracksComponent.h"
#include "component/TranslateTracksComponent.h"
#include "Stream.h"
#include "Out.h"
#include "animation/PreviewOwner.h"
#include "window/InspectorWindowClips.h"
#include "subsystem/MeshSystem.h"
#include "Catalog.h"
#include "Project.h"
#include "imgui.h"
#include "component/ImageComponent.h"
#include "component/ModelComponent.h"
#include "component/LightComponent.h"
#include "component/VolumetricCloudsComponent.h"
#include "render/SceneRender.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace jasperengine;

static std::vector<editor::EnumEntry>& entriesLightType = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kLightType);

static std::vector<editor::EnumEntry>& entriesShadowCaster2DShape = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kShadowCaster2DShape);

static std::vector<editor::EnumEntry>& entriesLightShading = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kLightShading);

static std::vector<editor::EnumEntry>& entriesAreaLightShape = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kAreaLightShape);

static std::vector<editor::EnumEntry>& entriesLightBakeMode = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kLightBakeMode);

static std::vector<editor::EnumEntry>& entriesLightEffect = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kLightEffect);

static std::vector<editor::EnumEntry>& entriesLightPattern = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kLightPattern);

// a Spot light's patterns: all but Discoball, whose beams need a Point light (S105 R44)
static std::vector<editor::EnumEntry> entriesSpotLightPattern = [](){
    std::vector<editor::EnumEntry> entries;
    for (const editor::EnumEntry& entry : entriesLightPattern){
        if (entry.value != (int)LightPattern::DISCOBALL) entries.push_back(entry);
    }
    return entries;
}();

static std::vector<editor::EnumEntry>& entriesCloudsRendering = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kCloudsRendering);

// full filter set for a texture's minification (mipmap variants trigger mipmap generation)
static std::vector<editor::EnumEntry>& entriesTextureMinFilter = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kTextureFilter);

static std::vector<editor::EnumEntry>& entriesTextureWrap = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kTextureWrap);

static std::vector<editor::EnumEntry>& entriesTextureAlphaBorder = *editor::InspectorWindow::enumEntries(editor::reflect::enums::kTextureAlphaBorder);

Texture* editor::InspectorWindow::findThumbnail(const std::string& path) {
    if (path.empty()) return nullptr;

    std::filesystem::path texPath = project->resolveAssetPath(path);

    if (!texPath.is_absolute()) return nullptr;

    std::error_code ec;
    if (!std::filesystem::exists(texPath, ec) || ec) {
        return nullptr;
    }

    const std::filesystem::path thumbnailPath = project->getThumbnailPath(texPath);
    const std::string thumbPathStr = thumbnailPath.string();

    // Fast path: return from cache if already loaded
    auto thumbIt = thumbnailTextures.find(thumbPathStr);
    if (thumbIt != thumbnailTextures.end() && !thumbIt->second.empty()) {
        return &thumbIt->second;
    }

    std::error_code thumbEc;
    const bool thumbnailExists = std::filesystem::exists(thumbnailPath, thumbEc) && !thumbEc;

    if (thumbnailExists) {
        TextureData thumbData(thumbnailPath.string().c_str());
        if (thumbData.getData() && thumbData.getSize() > 0) {
            Texture thumbTexture(thumbPathStr, thumbData);
            thumbnailTextures[thumbPathStr] = thumbTexture;
            return &thumbnailTextures[thumbPathStr];
        }
    }

    // Thumbnail missing or failed to load — request generation for all file types
    if (ProjectWindow* projectWindow = Backend::getApp().getProjectWindow()) {
        projectWindow->requestThumbnailGeneration(texPath, thumbnailExists);
    }
    return nullptr;
}

void editor::InspectorWindow::drawImageWithBorderAndRounding(Texture* texture, const ImVec2& size, float rounding, ImU32 border_col, float border_thickness, bool flipY) {
    if (!texture) return;

    ImTextureID tex_id = Backend::getImGuiTexture(texture->getRender());
    int texWidth = texture->getWidth();
    int texHeight = texture->getHeight();

    ImVec2 cursor = ImGui::GetCursorScreenPos();

    // Calculate source aspect and target aspect
    float srcAspect = static_cast<float>(texWidth) / texHeight;
    float dstAspect = size.x / size.y;

    // Default UVs (full image)
    ImVec2 uv0(0, 0);
    ImVec2 uv1(1, 1);

    // If aspect ratios differ, calculate the crop
    if (fabs(srcAspect - dstAspect) > 1e-3f) {
        if (srcAspect > dstAspect) {
            // Source is wider; crop left and right
            float newWidth = texHeight * dstAspect;
            float x0 = (texWidth - newWidth) / 2.0f;
            uv0.x = x0 / texWidth;
            uv1.x = (x0 + newWidth) / texWidth;
        } else {
            // Source is taller; crop top and bottom
            float newHeight = texWidth / dstAspect;
            float y0 = (texHeight - newHeight) / 2.0f;
            uv0.y = y0 / texHeight;
            uv1.y = (y0 + newHeight) / texHeight;
        }
    }

    if (flipY) {
        float temp = uv0.y;
        uv0.y = uv1.y;
        uv1.y = temp;
    }

    ImVec2 p_min = cursor;
    ImVec2 p_max = ImVec2(cursor.x + size.x, cursor.y + size.y);

    ImDrawList* draw_list = ImGui::GetWindowDrawList();

    // Draw the cropped image with rounding
    Widgets::addImageRounded(draw_list, tex_id, p_min, p_max, uv0, uv1, IM_COL32_WHITE, rounding, ImDrawFlags_RoundCornersAll);

    // Draw the border
    draw_list->AddRect(p_min, p_max, border_col, rounding, ImDrawFlags_RoundCornersAll, border_thickness);

    // Reserve space for interaction
    ImGui::InvisibleButton("##image", size);
}

void editor::InspectorWindow::applyCameraTexture(Entity cameraEntity, ComponentType cpType, const std::string& id, SceneProject* sceneProject, std::vector<Entity>& entities, std::function<void()> onValueChanged){
    Scene* scene = sceneProject->scene;
    CameraComponent* camera = scene->findComponent<CameraComponent>(cameraEntity);
    if (!camera)
        return;

    Texture texture = CameraTextureLink::make(scene, cameraEntity);

    auto multiCmd = new MultiPropertyCmd();
    if (!camera->renderToTexture) {
        multiCmd->addPropertyCmd<bool>(project, sceneProject->id, cameraEntity, ComponentType::CameraComponent, "renderToTexture", true);
    }
    if (sceneProject->mainCamera == cameraEntity) {
        // a render-to-texture camera cannot be the scene main camera
        multiCmd->addCommand(std::make_unique<SetMainCameraCmd>(project, sceneProject->id, NULL_ENTITY));
    }
    for (Entity& entity : entities){
        multiCmd->addPropertyCmd<Texture>(project, sceneProject->id, entity, cpType, id, texture, onValueChanged);
    }
    cmd = multiCmd;
    CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
    cmd->setNoMerge();
}

// Popup that lets the user configure the sampler settings (min/mag filter, U/V wrap), the
// alpha border fix and the SVG rasterization scale for vector sources of a texture
// property. Laid out with the project's standard "<label> | <input>" property table,
// including the rotate-left reset button when a row differs from the Catalog default. Each
// change commits a PropertyCmd that copies the current per-entity Texture and mutates only
// the chosen field (the sampler is part of the TexturePool key, so a new one is its own texture).
void editor::InspectorWindow::drawTextureSettingsPopup(const char* popupId, ComponentType cpType, const std::string& id, SceneProject* sceneProject, std::vector<Entity>& entities, std::function<void()> onValueChanged){
    ImGui::SetNextWindowSizeConstraints(ImVec2(19 * ImGui::GetFontSize(), 0), ImVec2(FLT_MAX, FLT_MAX));
    if (!ImGui::BeginPopup(popupId))
        return;

    // Applies mutator to a copy of each selected entity's texture and commits a PropertyCmd
    // per entity whose texture actually changed. The mutator returns false to skip an entity.
    auto applyToTextures = [&](const std::function<bool(Texture&)>& mutator){
        for (Entity& entity : entities){
            Texture* valueRef = Catalog::getPropertyRef<Texture>(sceneProject->scene, entity, cpType, id);
            if (!valueRef)
                continue;

            Texture modified = *valueRef;
            if (!mutator(modified) || modified == *valueRef)
                continue;

            cmd = new PropertyCmd<Texture>(project, sceneProject->id, entity, cpType, id, modified, onValueChanged);
            CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
        }
        finishProperty = true;
    };

    // Renders a "<label> | <combo>" property row for an enum-backed sampler field, matching
    // propertyRow's Enum layout, including the rotate-left reset button when the value
    // differs from the default. propertyRow itself can't be used here: it resolves ids
    // through the Catalog and commits PropertyCmd<int>, while these fields live inside the
    // Texture value (private members, not Catalog properties), so the whole Texture must be
    // committed instead. Returns true and sets outValue when the selection changes; a reset
    // click reports the default as the new selection.
    auto comboRow = [this](const char* label, const char* comboId, const std::vector<editor::EnumEntry>& entries, int currentValue, int defaultValue, int& outValue) -> bool {
        int item = 0;
        for (size_t i = 0; i < entries.size(); ++i){
            if (entries[i].value == currentValue){
                item = (int)i;
                break;
            }
        }
        std::vector<const char*> names;
        for (const auto& entry : entries)
            names.push_back(entry.name);

        bool reset = propertyHeader(label, 12 * ImGui::GetFontSize(), currentValue != defaultValue, false);
        if (ImGui::Combo(comboId, &item, names.data(), (int)names.size())){
            outValue = entries[item].value;
            return true;
        }
        if (reset){
            outValue = defaultValue;
            return true;
        }
        return false;
    };

    // Read current values from the first selected entity as the representative state; the
    // Catalog default texture provides the per-field reset targets.
    PropertyData textureProp = Catalog::getProperty(sceneProject->scene, entities.front(), cpType, id);
    Texture* current = static_cast<Texture*>(textureProp.ref);
    if (!current){
        ImGui::EndPopup();
        return;
    }
    const Texture defaults = textureProp.def ? *static_cast<Texture*>(textureProp.def) : Stream::savedTexture();

    // SVG rasterization scale is only relevant for vector sources.
    bool isSvg = TextureData::hasSvgExtension(current->getPath().c_str());
    float svgCurrentScale = current->getSvgScale();

    // setSvgScale re-keys the pool entry (the scale is part of the texture identity) while
    // the sampler fields stay untouched, so a scale change never resets filter/wrap.
    auto applyScale = [&](float scale){
        applyToTextures([scale](Texture& t){
            if (!TextureData::hasSvgExtension(t.getPath().c_str()))
                return false;
            t.setSvgScale(scale);
            return true;
        });
    };

    ImGui::Text("Texture settings");
    ImGui::Separator();

    beginTable(cpType, getLabelSize("Alpha Border"), "texsettings_" + id);

    struct SamplerRow {
        const char* label;
        const char* comboId;
        const std::vector<editor::EnumEntry>* entries;
        int current;
        int def;
        void (*set)(Texture&, int);
    };
    const SamplerRow samplerRows[] = {
        {"Min Filter", "##texset_min", &entriesTextureMinFilter, (int)current->getMinFilter(), (int)defaults.getMinFilter(), [](Texture& t, int v){ t.setMinFilter((TextureFilter)v); }},
        {"Mag Filter", "##texset_mag", &editor::inspectorwindow::entriesTextureFilter, (int)current->getMagFilter(), (int)defaults.getMagFilter(), [](Texture& t, int v){ t.setMagFilter((TextureFilter)v); }},
        {"Wrap U", "##texset_wrapu", &entriesTextureWrap, (int)current->getWrapU(), (int)defaults.getWrapU(), [](Texture& t, int v){ t.setWrapU((TextureWrap)v); }},
        {"Wrap V", "##texset_wrapv", &entriesTextureWrap, (int)current->getWrapV(), (int)defaults.getWrapV(), [](Texture& t, int v){ t.setWrapV((TextureWrap)v); }},
        {"Alpha Border", "##texset_alphaborder", &entriesTextureAlphaBorder, (int)current->getAlphaBorder(), (int)defaults.getAlphaBorder(), [](Texture& t, int v){ t.setAlphaBorder((TextureAlphaBorder)v); }},
    };
    for (const SamplerRow& row : samplerRows){
        int chosen = 0;
        if (comboRow(row.label, row.comboId, *row.entries, row.current, row.def, chosen)){
            applyToTextures([&](Texture& t){ row.set(t, chosen); return true; });
        }
    }

    endTable();

    if (isSvg){
        beginTable(cpType, getLabelSize("Alpha Border"), "texsettings_svg_" + id);

        // "SVG Scale" | drag field; commit only on release so each distinct scale rasterizes
        // a new texture at most once.
        static std::map<std::string, float> svgScaleEditing;
        const std::string editKey = std::to_string(static_cast<int>(cpType)) + ":" + id;
        auto editIt = svgScaleEditing.find(editKey);
        float editScale = (editIt != svgScaleEditing.end()) ? editIt->second : svgCurrentScale;

        float svgDefaultScale = defaults.getSvgScale();

        bool resetScale = propertyHeader("SVG Scale", 6 * ImGui::GetFontSize(), std::fabs(svgCurrentScale - svgDefaultScale) > 1e-4f, false);
        if (ImGui::DragFloat("##texset_svgscale", &editScale, 0.05f, 0.1f, 16.0f, "%.2fx")) {
            svgScaleEditing[editKey] = editScale;
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            svgScaleEditing.erase(editKey);
            applyScale(editScale);
        }
        if (resetScale) {
            svgScaleEditing.erase(editKey);
            applyScale(svgDefaultScale);
        }

        // "Presets" | quick-pick scale buttons (the active scale is highlighted)
        propertyHeader("Presets", -1, false, false);
        struct ScalePreset { const char* label; float value; };
        static const ScalePreset presets[] = {
            {"0.5x", 0.5f}, {"1x", 1.0f}, {"2x", 2.0f}, {"3x", 3.0f}, {"4x", 4.0f}
        };
        for (int i = 0; i < IM_ARRAYSIZE(presets); ++i){
            if (i > 0)
                ImGui::SameLine();
            bool selected = std::fabs(svgCurrentScale - presets[i].value) < 1e-4f;
            if (selected)
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyle().Colors[ImGuiCol_ButtonActive]);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x / 1.4, ImGui::GetStyle().FramePadding.y));
            if (ImGui::SmallButton(presets[i].label)) {
                applyScale(presets[i].value);
            }
            ImGui::PopStyleVar(1);
            if (selected)
                ImGui::PopStyleColor();
        }

        endTable();
    }

    ImGui::EndPopup();
}

Texture editor::InspectorWindow::getMaterialPreview(const Material& material, const std::string id, bool receiveIBL,
                                                   const std::string& meshShader){
    MaterialRender& materialRender = materialRenders[id];

    // drawn again until the sphere has the material's shader variant and textures: a library
    // shader builds off the UI thread, and the first frames would keep the previous image
    const std::string previewShader = material.shader.empty() ? meshShader : std::string();
    if ((materialRender.getMaterial() != material) || materialRender.getMeshShader() != previewShader ||
        materialRender.getReceiveIBL() != receiveIBL || !materialRender.getFramebuffer()->isCreated() ||
        materialRender.isPending()){
        materialRender.setReceiveIBL(receiveIBL);
        materialRender.applyMaterial(material, previewShader);
        Engine::executeSceneOnce(materialRender.getScene());
    }

    usedPreviewIds.insert(id);

    return materialRender.getTexture();
}

Texture editor::InspectorWindow::getDirectionPreview(const Vector3& direction, const std::string id){
    DirectionRender& directionRender = directionRenders[id];

    if ((directionRender.getDirection() != direction) || !directionRender.getFramebuffer()->isCreated()){
        directionRender.setDirection(direction);
        Engine::executeSceneOnce(directionRender.getScene());
    }

    usedPreviewIds.insert(id);

    return directionRender.getTexture();
}

bool editor::InspectorWindow::drawSpriteFramePreview(Texture* texture, const Rect& rect, const ImVec2& size, const char* itemId){
    if (!texture || texture->empty() || !texture->getRender()) {
        return false;
    }

    const float texWidth = static_cast<float>(texture->getWidth());
    const float texHeight = static_cast<float>(texture->getHeight());
    const float rectWidth = rect.getWidth();
    const float rectHeight = rect.getHeight();

    if (texWidth <= 0.0f || texHeight <= 0.0f || rectWidth <= 0.0f || rectHeight <= 0.0f) {
        return false;
    }

    ImVec2 cursor = ImGui::GetCursorScreenPos();
    ImVec2 p_min = cursor;
    ImVec2 p_max = ImVec2(cursor.x + size.x, cursor.y + size.y);

    float srcAspect = rectWidth / rectHeight;
    float dstAspect = size.x / size.y;

    float drawWidth = size.x;
    float drawHeight = size.y;
    if (fabs(srcAspect - dstAspect) > 1e-3f) {
        if (srcAspect > dstAspect) {
            drawHeight = size.x / srcAspect;
        } else {
            drawWidth = size.y * srcAspect;
        }
    }

    ImVec2 imageMin(cursor.x + (size.x - drawWidth) * 0.5f, cursor.y + (size.y - drawHeight) * 0.5f);
    ImVec2 imageMax(imageMin.x + drawWidth, imageMin.y + drawHeight);

    ImVec2 uv0(rect.getX() / texWidth, rect.getY() / texHeight);
    ImVec2 uv1((rect.getX() + rectWidth) / texWidth, (rect.getY() + rectHeight) / texHeight);

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    float rounding = ImGui::GetStyle().FrameRounding;
    ImU32 borderColor = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyle().Colors[ImGuiCol_FrameBg]);

    drawList->AddRectFilled(p_min, p_max, ImGui::GetColorU32(Theme::Colors::filenameLabel), rounding, ImDrawFlags_RoundCornersAll);
    Widgets::addImageRounded(drawList, Backend::getImGuiTexture(texture->getRender()), imageMin, imageMax, uv0, uv1, IM_COL32_WHITE, rounding, ImDrawFlags_RoundCornersAll);
    drawList->AddRect(p_min, p_max, borderColor, rounding, ImDrawFlags_RoundCornersAll, Theme::dpi(1.0f));

    ImGui::InvisibleButton(itemId, size);
    return true;
}

void editor::InspectorWindow::drawNinePatchesPreview(const ImageComponent& img, Texture* texture, Texture* thumbTexture, const ImVec2& size){
    float availWidth = ImGui::GetContentRegionAvail().x;

    float displayWidth = (size.x > 0) ? size.x : thumbTexture->getWidth();
    float displayHeight = (size.y > 0) ? size.y : thumbTexture->getHeight();

    // If only one dimension is specified, maintain aspect ratio
    if (size.x > 0 && size.y <= 0) {
        float aspectRatio = (float)thumbTexture->getHeight() / thumbTexture->getWidth();
        displayHeight = displayWidth * aspectRatio;
    } else if (size.x <= 0 && size.y > 0) {
        float aspectRatio = (float)thumbTexture->getWidth() / thumbTexture->getHeight();
        displayWidth = displayHeight * aspectRatio;
    }

    float xPos = (availWidth - displayWidth) * 0.5f;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + xPos);

    ImVec2 cursor = ImGui::GetCursorScreenPos();

    Widgets::image(Backend::getImGuiTexture(thumbTexture->getRender()), ImVec2(displayWidth, displayHeight));

    ImDrawList* draw_list = ImGui::GetWindowDrawList();

    ImU32 line_color = IM_COL32(255, 0, 0, 255);

    float origWidth = static_cast<float>(texture->getWidth());
    float origHeight = static_cast<float>(texture->getHeight());

    float scaleX = displayWidth / origWidth;
    float scaleY = displayHeight / origHeight;

    float scaledLeftMargin = img.patchMarginLeft * scaleX;
    float scaledRightMargin = img.patchMarginRight * scaleX;
    float scaledTopMargin = img.patchMarginTop * scaleY;
    float scaledBottomMargin = img.patchMarginBottom * scaleY;

    float leftX = cursor.x + scaledLeftMargin;
    draw_list->AddLine(
        ImVec2(leftX, cursor.y),
        ImVec2(leftX, cursor.y + displayHeight),
        line_color, 1.0f
    );

    float rightX = cursor.x + displayWidth - scaledRightMargin;
    draw_list->AddLine(
        ImVec2(rightX, cursor.y),
        ImVec2(rightX, cursor.y + displayHeight),
        line_color, 1.0f
    );

    float topY = cursor.y + scaledTopMargin;
    draw_list->AddLine(
        ImVec2(cursor.x, topY),
        ImVec2(cursor.x + displayWidth, topY),
        line_color, 1.0f
    );

    float bottomY = cursor.y + displayHeight - scaledBottomMargin;
    draw_list->AddLine(
        ImVec2(cursor.x, bottomY),
        ImVec2(cursor.x + displayWidth, bottomY),
        line_color, 1.0f
    );
}

void editor::InspectorWindow::drawModelComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    // V1 R100: the way to vertex colors, which this GameObject holds (never the model's file)
    drawPaintVertexColorsButton(sceneProject, entities);
    if (entities.size() == 1 && sceneProject->sceneType == SceneType::SCENE_3D) editor::inspectorwindow::inspectorBakedAOButton();
    beginTable(cpType, getLabelSize("Model File"));

    prefabRowProperty = "filename";
    propertyHeader("Model File");

    if (entities.size() == 1) {
        Entity entity = entities[0];
        ModelComponent& model = sceneProject->scene->getComponent<ModelComponent>(entity);

        std::string currentPath = model.filename;
        std::string displayName = currentPath.empty() ? "< Not set >" : std::filesystem::path(currentPath).filename().string();

        ImGui::BeginGroup();

        float thumbSize = ImGui::GetFrameHeight() * 3;
        Texture* thumbTexture = findThumbnail(currentPath);
        if (thumbTexture) {
            ImU32 border_col = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyle().Colors[ImGuiCol_FrameBg]);
            drawImageWithBorderAndRounding(thumbTexture, ImVec2(thumbSize, thumbSize), ImGui::GetStyle().FrameRounding, border_col);
            if (ImGui::IsItemHovered()) {
                ImGui::BeginTooltip();
                Widgets::image(Backend::getImGuiTexture(thumbTexture->getRender()), ImVec2(thumbTexture->getWidth(), thumbTexture->getHeight()));
                ImGui::EndTooltip();
            }
        }

        float availWidth = ImGui::GetContentRegionAvail().x;
        float buttonWidth = ImGui::CalcTextSize(ICON_FA_FOLDER_OPEN).x + ImGui::GetStyle().FramePadding.x * 2;
        float clearButtonWidth = ImGui::CalcTextSize(ICON_FA_XMARK).x + ImGui::GetStyle().FramePadding.x * 2;

        ImGui::PushStyleColor(ImGuiCol_ChildBg, Theme::Colors::filenameLabel);

        ImGui::BeginChild("modelfilename", ImVec2(availWidth - buttonWidth - clearButtonWidth - ImGui::GetStyle().ItemSpacing.x * 2, ImGui::GetFrameHeight()),
            false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        float textWidth = ImGui::CalcTextSize(displayName.c_str()).x;
        float childAvail = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(childAvail - textWidth - 2);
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

        if (ImGui::Button(ICON_FA_FOLDER_OPEN "##model_load")) {
            std::string path = editor::FileDialogs::openFileDialog(project->getAssetsPath().string(), FILE_DIALOG_MODEL);
            if (!path.empty()) {
                std::filesystem::path assetsPath = project->getAssetsPath();
                std::filesystem::path filePath = std::filesystem::absolute(path);

                std::error_code ec;
                auto relative = std::filesystem::relative(filePath, assetsPath, ec);
                if (ec || relative.empty() || *relative.begin() == "..") {
                    ImGui::OpenPopup("Model Import Error");
                }else{
                    CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(new ModelLoadCmd(project, sceneProject->id, entity, FileUtils::pathToGenericUtf8(relative)));
                }
            }
        }

        // Unity's None: unloads the model and leaves the Model without a file
        ImGui::SameLine();
        std::string clearReason;
        const bool canClearModel = ModelClearCmd::canClear(project, sceneProject->id, entity, &clearReason);
        ImGui::BeginDisabled(!canClearModel);
        if (ImGui::Button(ICON_FA_XMARK "##model_clear")) {
            CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(new ModelClearCmd(project, sceneProject->id, entity));
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", canClearModel ? "None: unload the model" : clearReason.c_str());
        }

        if (EditorModal::begin("Model Import Error", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("Selected file must be within the assets directory.");
            EditorModal::message("Selected file must be within the assets directory.");
            ImGui::Separator();
            float bw = 120;
            float ww = ImGui::GetWindowSize().x;
            ImGui::SetCursorPosX((ww - bw) * 0.5f);
            if (EditorModal::button("OK", "ok", ImVec2(120, 0))) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        ImGui::EndGroup();

        // Drag and drop model files from Resources
        if (sceneProject && sceneProject->playState == ScenePlayState::STOPPED) {
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files")) {
                    std::vector<std::string> receivedStrings = editor::Util::getStringsFromPayload(payload);
                    if (!receivedStrings.empty()) {
                        const bool insideAssets = project->isInsideAssetsPath(receivedStrings[0]);
                        const std::string droppedRelativePath = editor::inspectorwindow::droppedAssetPath(project, receivedStrings[0], insideAssets);
                        if (Util::isModelFile(droppedRelativePath)) {
                            if (insideAssets) {
                                CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(new ModelLoadCmd(project, sceneProject->id, entity, droppedRelativePath));
                            } else {
                                Backend::getApp().registerOutsideAssetsAlert(receivedStrings[0]);
                            }
                            ImGui::SetWindowFocus(InspectorWindow::WINDOW_NAME);
                        }
                    }
                }
                ImGui::EndDragDropTarget();
            }
        }

    }else{
        ImGui::TextDisabled("Select a single GameObject");
    }

    // Unity's Preserve Hierarchy (S94 F44): the reload that applies it is part of the step
    prefabRowProperty = "preserveHierarchy";
    propertyHeader("Preserve Hierarchy");
    {
        const ModelComponent& first = sceneProject->scene->getComponent<ModelComponent>(entities[0]);
        bool preserve = first.preserveHierarchy;
        bool mixed = false;
        for (Entity entity : entities) {
            const ModelComponent* other = sceneProject->scene->findComponent<ModelComponent>(entity);
            mixed = mixed || (other && other->preserveHierarchy != preserve);
        }
        ImGui::BeginDisabled(sceneProject->playState != ScenePlayState::STOPPED);
        ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, mixed);
        if (ImGui::Checkbox("##model_preserve_hierarchy", &preserve)) {
            auto* multi = new MultiPropertyCmd();
            for (Entity entity : entities) {
                multi->addCommand(std::unique_ptr<Command>(ModelLoadCmd::setLoadOption(project, sceneProject->id, entity, "preserveHierarchy", preserve)));
            }
            multi->setNoMerge();
            CommandHandle::get(project->getSelectedSceneId())->addCommandNoMerge(multi);
        }
        ImGui::PopItemFlag();
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Every node of the file gets a GameObject of its own, and a lone mesh is never merged into the "
                              "Model's. Changing it reloads the model.");
    }

    // Removed Parts (#1061): the file's nodes this model leaves out (Delete on a part, Keep Only This
    // Part); each comes back with the file's values (one undo step). Shown while there are some
    if (entities.size() == 1) {
        const Entity entity = entities[0];
        const ModelComponent& model = sceneProject->scene->getComponent<ModelComponent>(entity);
        if (!model.removedParts.empty()) {
            prefabRowProperty = "removedParts";
            propertyHeader("Removed Parts");
            UIProbe::item("model.removedParts");
            recordLayoutRow(RowPropertyType::Label, cpType, "removedParts", "Removed Parts", sceneProject, entities);
            const MeshSystem::RemovedParts resolved = model.gltfModel ? MeshSystem::resolveRemovedParts(*model.gltfModel, model.removedParts)
                                                                      : MeshSystem::RemovedParts();
            std::vector<std::string> restored;
            bool restore = false;
            ImGui::BeginDisabled(sceneProject->playState != ScenePlayState::STOPPED);
            for (size_t i = 0; i < model.removedParts.size(); i++) {
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::SmallButton("Restore")) {
                    restored = model.removedParts;
                    restored.erase(restored.begin() + static_cast<std::ptrdiff_t>(i));
                    restore = true;
                }
                ImGui::SetItemTooltip("Brings the part back with the file's values");
                ImGui::SameLine();
                const bool inFile = i < resolved.matched.size() && resolved.matched[i] >= 0;
                if (inFile) {
                    ImGui::TextUnformatted(model.removedParts[i].c_str());
                } else {
                    ImGui::TextDisabled("%s (not in the file)", model.removedParts[i].c_str());
                    ImGui::SetItemTooltip("The model's file has no such node: kept, so it is left out again when the file has it");
                }
                recordLayoutRow(RowPropertyType::Label, cpType, "removedParts[" + std::to_string(i) + "]", model.removedParts[i],
                                sceneProject, entities);
                ImGui::PopID();
            }
            if (ImGui::Button("Restore All")) {
                restored.clear();
                restore = true;
            }
            ImGui::EndDisabled();
            if (restore) {
                std::string error;
                Command* command = ModelLoadCmd::setRemovedParts(project, sceneProject->id, entity, restored, error);
                if (command) {
                    CommandHandle::get(sceneProject->id)->addCommandNoMerge(command);
                } else {
                    Out::warning("%s", error.c_str());
                }
            }
        }
    }

    propertyRow(RowPropertyType::LocalEntity, cpType, "skeleton", "Skeleton", sceneProject, entities);

    // Wear on Skeleton (skeleton-sharing-spring-bones-variations.md R11): the character whose bones
    // the skins use, and how many of the skins' joints matched
    {
        // only a GameObject with a Model, never the model itself or one that wears it (R1)
        RowSettings wearSettings;
        wearSettings.entityFilter.set(sceneProject->scene->getComponentId<ModelComponent>());
        wearSettings.excludeEntities = entities;
        Scene* wearScene = sceneProject->scene;
        wearSettings.entityRefusal = [wearScene](Entity edited, Entity value) { return anim::wearSourceError(wearScene, edited, value); };
        propertyRow(RowPropertyType::LocalEntity, cpType, "rootBoneSource", "Root Bone Source", sceneProject, entities, wearSettings);
    }
    if (entities.size() == 1) {
        const ModelComponent& wearer = sceneProject->scene->getComponent<ModelComponent>(entities[0]);
        if (wearer.rootBoneSource != NULL_ENTITY) {
            // what the wear applied (MeshSystem::updateWear); matched again only while it is not applied
            anim::WearMatch match;
            if (wearer.wornSourceLost) {
                match.error = "the Root Bone Source was destroyed: clear the field, then set it again";
            } else if (wearer.wornSource == wearer.rootBoneSource) {
                match.matched = wearer.wornMatched;
                match.total = wearer.wornTotal;
                match.byHumanoid = wearer.wornByHumanoid;
                match.unmatched = wearer.wornUnmatched;
                match.warnings = wearer.wornWarnings;
            } else {
                match = anim::matchWear(sceneProject->scene, entities[0], wearer.rootBoneSource);
            }
            propertyHeader("Matched Bones");
            if (!match.error.empty()) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), ICON_FA_TRIANGLE_EXCLAMATION " %s", match.error.c_str());
            } else {
                const bool warn = !match.unmatched.empty() || !match.warnings.empty();
                if (warn) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1.0f), ICON_FA_TRIANGLE_EXCLAMATION " %d/%d", match.matched, match.total);
                else ImGui::Text("%d/%d", match.matched, match.total);
                UIProbe::item("model.wear.matched");
                std::string tip = std::to_string(match.matched) + " of the skins' " + std::to_string(match.total) + " joints use \"" +
                                  sceneProject->scene->getEntityName(wearer.rootBoneSource) + "\"'s bones";
                if (match.byHumanoid > 0) tip += " (" + std::to_string(match.byHumanoid) + " by humanoid slot)";
                tip += ".";
                if (!match.unmatched.empty()) {
                    tip += "\nUnmatched (they keep this model's own bones): ";
                    for (size_t i = 0; i < match.unmatched.size(); i++) tip += (i ? ", " : "") + match.unmatched[i];
                    tip += "\nRename them like the character's bones, or give both models a humanoid map (Avatar).";
                }
                for (const std::string& warning : match.warnings) tip += "\n" + warning;
                tip += "\nWhile the character is inactive its bones stop moving, and so does what wears them.";
                if (sceneProject->scene->findComponent<AnimatorComponent>(entities[0]))
                    tip += "\nThis model's own Animator no longer moves what it shows: remove it.";
                ImGui::SetItemTooltip("%s", tip.c_str());
            }
        }
    }

    endTable();

    if (entities.size() == 1) drawModelRig(cpType, sceneProject, entities[0]);

    if (entities.size() != 1) {
        separatorText("Animations");
        textfit::wrappedDisabled("Select a single GameObject to edit animations");
        return;
    }

    ModelComponent& model = sceneProject->scene->getComponent<ModelComponent>(entities[0]);

    separatorText("Animations");

    beginTable(cpType, getLabelSize("Animation 00"), "model_animations_header");
    propertyHeader("Animations", -1, false, false);
    ImGui::Text("%zu", model.animations.size());
    // a model played by an Animation Player has no entity animations (R15)
    if (drawSummaryAddButton("Add Animation##model_animations_add", 0.0f, model.animationEntities,
                             "The model is played by an Animation Player (no entity animations)")) {
        MultiPropertyCmd* multiCmd = new MultiPropertyCmd();
        for (Entity entity : entities) {
            if (ModelComponent* modelComp = sceneProject->scene->findComponent<ModelComponent>(entity)) {
                std::vector<Entity> newAnimations = modelComp->animations;
                newAnimations.push_back(NULL_ENTITY);
                multiCmd->addPropertyCmd<std::vector<Entity>>(project, sceneProject->id, entity, cpType, "animations", newAnimations, nullptr);
            }
        }
        multiCmd->setNoMerge();
        CommandHandle::get(project->getSelectedSceneId())->addCommand(multiCmd);
    }
    endTable();

    if (model.animations.empty()) {
        drawModelClipRows(cpType, sceneProject, entities[0], {});
        return;
    }

    // the loader's entities keep duplicate glTF names: the rows show the sub-clip names
    const std::vector<std::string> subClipNames = modelSubClipNames(model.filename);

    // the rows standing for a sub-clip carry its clip buttons (Add to Animation Player, Extract)
    const float clipButtonsWidth = modelRowClipButtonsWidth();
    std::vector<std::string> shownInRows;

    const float animationFirstColSize = getLabelSize("Animation 00");
    const float clearButtonFramePadding = ImGui::GetStyle().FramePadding.x / 4.0f;
    const float deleteButtonWidth = ImGui::CalcTextSize(ICON_FA_TRASH_CAN).x + clearButtonFramePadding * 2.0f;
    const float rowSpacing = ImGui::GetStyle().ItemSpacing.x;
    // the label column beginTable gives the table (Unity's ~40% label width), so the rows' buttons fit
    const float labelColWidth = std::max(animationFirstColSize, std::min(ImGui::GetContentRegionAvail().x * 0.4f, Theme::dpi(180.0f)));
    const float valueColWidth = std::max(0.0f, ImGui::GetContentRegionAvail().x - labelColWidth - ImGui::GetStyle().CellPadding.x * 4.0f);

    beginTable(cpType, animationFirstColSize, "model_animations");

    for (size_t i = 0; i < model.animations.size(); i++) {
        ImGui::PushID((int)i);

        std::string propId = "animations[" + std::to_string(i) + "]";
        Entity animEntity = model.animations[i];
        std::string animationLabel = "Animation " + std::to_string(i);
        std::string rowSubClip;
        std::string rowEntityName;
        if (animEntity != NULL_ENTITY && sceneProject->scene->isEntityCreated(animEntity)) {
            if (sceneProject->scene->findComponent<AnimationComponent>(animEntity)) {
                rowEntityName = sceneProject->scene->getEntityName(animEntity);
                animationLabel = inspectorclips::modelAnimationRowLabel(rowEntityName, subClipNames, i, animationLabel);
                if (i < subClipNames.size() && animationLabel == subClipNames[i] &&
                    std::find(shownInRows.begin(), shownInRows.end(), animationLabel) == shownInRows.end()) {
                    rowSubClip = animationLabel;
                    shownInRows.push_back(rowSubClip);
                }
            }
        }
        const float rowButtons = rowSubClip.empty() ? 0.0f : clipButtonsWidth;

        RowSettings settingsAnimation;
        settingsAnimation.entityFilter.set(sceneProject->scene->getComponentId<AnimationComponent>());
        settingsAnimation.secondColSize = std::max(0.0f, valueColWidth - deleteButtonWidth - rowSpacing - rowButtons);

        propertyRow(RowPropertyType::LocalEntity, cpType, propId, animationLabel, sceneProject, entities, settingsAnimation);

        if (!rowSubClip.empty() && rowButtons > 0.0f) {
            ImGui::SameLine();
            drawModelRowClipButtons(sceneProject, entities[0], rowSubClip, rowEntityName);
        }

        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(clearButtonFramePadding, ImGui::GetStyle().FramePadding.y));
        const size_t animationIndex = i;
        if (ImGui::Button((std::string(ICON_FA_TRASH_CAN) + "##remove_animation").c_str(), ImVec2(deleteButtonWidth, 0))) {
            MultiPropertyCmd* multiCmd = new MultiPropertyCmd();
            for (Entity entity : entities) {
                if (ModelComponent* modelComp = sceneProject->scene->findComponent<ModelComponent>(entity)) {
                    if (animationIndex < modelComp->animations.size()) {
                        std::vector<Entity> newAnimations = modelComp->animations;
                        newAnimations.erase(newAnimations.begin() + (long int)animationIndex);
                        multiCmd->addPropertyCmd<std::vector<Entity>>(project, sceneProject->id, entity, cpType, "animations", newAnimations, nullptr);
                    }
                }
            }
            multiCmd->setNoMerge();
            CommandHandle::get(project->getSelectedSceneId())->addCommand(multiCmd);
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
            ImGui::PopID();
            break;
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Remove animation");
        }

        ImGui::PopID();
    }

    endTable();

    drawModelClipRows(cpType, sceneProject, entities[0], shownInRows);
}

void editor::InspectorWindow::drawTerrainComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    TerrainComponent& terrain = sceneProject->scene->getComponent<TerrainComponent>(entities[0]);

    RowSettings textureSettings;
    textureSettings.secondColSize = -1;

    if (entities.size() == 1){
        if (ImGui::Button(ICON_FA_MOUNTAIN " Edit Terrain", ImVec2(-1, 0))){
            if (TerrainEditWindow* terrainEditWindow = Backend::getApp().getTerrainEditWindow()){
                terrainEditWindow->openForEntity(entities[0], sceneProject->id);
            }
        }
    }

    // T4 R40: a World's maps, sizes and LOD are its tiles' and its asset's
    const bool world = terrain.world != nullptr;
    if (entities.size() == 1 && !world && !sceneProject->scene->findComponent<TerrainWorldComponent>(entities[0])){
        // R33: the Terrain becomes a World at its place; it stays, inactive
        if (ImGui::Button("Convert to Terrain World...", ImVec2(-1, 0))){
            ConvertTerrainWorldDialog::instance().open(project, sceneProject->id, entities[0]);
        }
    }
    if (!world){
        separatorText("Maps");
        beginTable(cpType, getLabelSize("Height Map"), "terrain_maps");
        propertyRow(RowPropertyType::Texture, cpType, "heightMap", "Height Map", sceneProject, entities, textureSettings);
        endTable();
    }

    // The Terrain window owns adding and removing these, so here they are only listed
    if (!terrain.blendMaps.empty() && !world){
        separatorText("Blend Maps");
        beginTable(cpType, getLabelSize("Blend Map 1"), "terrain_blendmaps");
        for (size_t i = 0; i < terrain.blendMaps.size(); i++){
            const std::string property = "blendMaps[" + std::to_string(i) + "]";
            const std::string label = "Blend Map " + std::to_string(i + 1);
            propertyRow(RowPropertyType::Texture, cpType, property, label, sceneProject, entities, textureSettings);
        }
        endTable();
    }

    if (!terrain.surfaceLayers.empty()){
        RowSettings settingsLayerFloat;
        settingsLayerFloat.secondColSize = 6 * ImGui::GetFontSize();

        separatorText("Layers");
        for (size_t i = 0; i < terrain.surfaceLayers.size(); i++){
            const std::string property = "surfaceLayers[" + std::to_string(i) + "]";
            const std::string label = "Layer " + std::to_string(i + 1);
            if (!ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_DefaultOpen)){
                continue;
            }
            ImGui::PushID((int)i);
            beginTable(cpType, getLabelSize("Occlusion Strength"), "terrain_layer");
            propertyRow(RowPropertyType::Bool, cpType, property + ".pbr", "Enable PBR", sceneProject, entities, textureSettings);
            propertyRow(RowPropertyType::Texture, cpType, property + ".colorTexture", "Color", sceneProject, entities, textureSettings);
            // A color layer blends its texture as it is; the rest belongs to PBR layers
            if (terrain.surfaceLayers[i].pbr){
                propertyRow(RowPropertyType::Color4L, cpType, property + ".colorFactor", "Tint", sceneProject, entities, textureSettings);
                propertyRow(RowPropertyType::Texture, cpType, property + ".normalTexture", "Normal", sceneProject, entities, textureSettings);
                propertyRow(RowPropertyType::Float, cpType, property + ".normalStrength", "Normal Strength", sceneProject, entities, settingsLayerFloat);
                propertyRow(RowPropertyType::Texture, cpType, property + ".roughnessTexture", "Roughness", sceneProject, entities, textureSettings);
                propertyRow(RowPropertyType::Float_0_1, cpType, property + ".roughnessFactor", "Roughness Factor", sceneProject, entities, settingsLayerFloat);
                propertyRow(RowPropertyType::Texture, cpType, property + ".metallicTexture", "Metallic", sceneProject, entities, textureSettings);
                propertyRow(RowPropertyType::Float_0_1, cpType, property + ".metallicFactor", "Metallic Factor", sceneProject, entities, settingsLayerFloat);
                propertyRow(RowPropertyType::Texture, cpType, property + ".occlusionTexture", "Occlusion", sceneProject, entities, textureSettings);
                propertyRow(RowPropertyType::Float_0_1, cpType, property + ".occlusionStrength", "Occlusion Strength", sceneProject, entities, settingsLayerFloat);
                propertyRow(RowPropertyType::Texture, cpType, property + ".heightTexture", "Height", sceneProject, entities, textureSettings);
            }
            // Tiling rides on every layer, PBR or not
            propertyRow(RowPropertyType::Vector2, cpType, property + ".uvScale", "UV Scale", sceneProject, entities, settingsLayerFloat);
            propertyRow(RowPropertyType::Vector2, cpType, property + ".uvOffset", "UV Offset", sceneProject, entities, settingsLayerFloat);
            RowSettings settingsStochastic = textureSettings;
            settingsStochastic.help = "Hides the repetition of this layer's tiled maps: hexagonal cells each read them at a random offset "
                                      "and blend at their borders, every map of the layer alike. Up to three reads per map where cells "
                                      "meet. Suits organic textures (grass, rock, sand); bricks and tiles lose their grid.";
            propertyRow(RowPropertyType::Bool, cpType, property + ".stochasticTiling", "Stochastic Tiling", sceneProject, entities, settingsStochastic);
            if (terrain.surfaceLayers[i].stochasticTiling){
                RowSettings settingsParam = settingsLayerFloat;
                settingsParam.indent = true;
                settingsParam.stepSize = 0.01f;
                settingsParam.help = "Width of one cell in texture repeats (0.25-4). Smaller cells hide the repetition better but cut up large features of the texture.";
                // the ranges of the Terrain window and set_terrain_maps: 0.25-4, the others 0-1
                settingsParam.floatMin = 0.25f;
                settingsParam.floatMax = 4.0f;
                settingsParam.logarithmic = true;
                propertyRow(RowPropertyType::FloatPositive, cpType, property + ".stochasticCellSize", "Cell Size", sceneProject, entities, settingsParam);
                settingsParam.floatMin = 0.0f;
                settingsParam.floatMax = 1.0f;
                settingsParam.logarithmic = false;
                settingsParam.help = "How narrow the blend between neighbouring cells is: low blends wide and soft, high keeps more of each cell whole.";
                propertyRow(RowPropertyType::Float_0_1, cpType, property + ".stochasticBlendSharpness", "Blend Sharpness", sceneProject, entities, settingsParam);
                settingsParam.help = "Keeps the texture's contrast where cells blend, which a plain blend washes out. Too high shows the cell borders. 0 blends linearly.";
                propertyRow(RowPropertyType::Float_0_1, cpType, property + ".stochasticContrast", "Contrast", sceneProject, entities, settingsParam);
                settingsParam.help = "Turns each cell by a random angle, up to +-180 degrees at 1. Leave at 0 for textures with a direction (planks, stripes, light baked in).";
                propertyRow(RowPropertyType::Float_0_1, cpType, property + ".stochasticRotation", "Rotation", sceneProject, entities, settingsParam);
                // (a layer's normal map is read by its PBR surface only)
                drawStochasticRotationWarning(cpType, sceneProject, entities, property + ".stochasticRotation", terrain.surfaceLayers[i].stochasticRotation,
                                              terrain.surfaceLayers[i].pbr ? terrain.surfaceLayers[i].normalTexture : Texture(), nullptr);
            }
            // anti-repetition of the flat projection (the side planes stay planar)
            RowSettings settingsHex = settingsLayerFloat;
            settingsHex.help = "Samples the layer's flat projection on three randomly rotated copies on a hex grid, which hides the tiling "
                               "a repeated texture shows from a distance (three taps per map instead of the near and far tiling).";
            propertyRow(RowPropertyType::Bool, cpType, property + ".hexTiling", "Hex Tiling", sceneProject, entities, settingsHex);
            if (terrain.surfaceLayers[i].hexTiling){
                settingsHex.help = "How far a tile may turn: 1 a full turn, 0 none (copies only shifted).";
                propertyRow(RowPropertyType::Float_0_1, cpType, property + ".hexRotation", "Rotation", sceneProject, entities, settingsHex);
            }
            endTable();
            ImGui::PopID();
            ImGui::TreePop();
        }
    }

    RowSettings settingsFloat;
    settingsFloat.secondColSize = 6 * ImGui::GetFontSize();

    RowSettings settingsResolution = settingsFloat;
    settingsResolution.stepSize = 1.0f;
    settingsResolution.format = "%.0f";

    // The engine rounds the resolution to a multiple of 4 and writes it back (see
    // createOrUpdateTerrain), so drag by 4 to not fight the value the row is rebound to.
    RowSettings settingsGridResolution = settingsResolution;
    settingsGridResolution.stepSize = 4.0f;

    RowSettings settingsInt;
    settingsInt.stepSize = 1.0f;
    settingsInt.secondColSize = 6 * ImGui::GetFontSize();

    // Bound the quadtree so it can never request an impossible node allocation
    // (see the MAX_TERRAIN_NODES guard in MeshSystem). rootGridSize^2 must fit in
    // MAX_TERRAINGRID (16 -> max 4); Levels is capped so even at the largest root
    // grid the node count stays within the engine budget, so any value set here
    // always renders instead of tripping the engine's rejection.
    RowSettings settingsRootGrid = settingsInt;
    settingsRootGrid.intMin = 1;
    settingsRootGrid.intMax = 4;

    RowSettings settingsLevels = settingsInt;
    settingsLevels.intMin = 1;
    settingsLevels.intMax = 9;

    if (!world){
        separatorText("Mesh Resolution");
        beginTable(cpType, getLabelSize("Root Grid Size"), "terrain_shape");
        propertyRow(RowPropertyType::FloatPositive, cpType, "terrainSize", "Size", sceneProject, entities, settingsFloat);
        propertyRow(RowPropertyType::FloatPositive, cpType, "maxHeight", "Max Height", sceneProject, entities, settingsFloat);
        propertyRow(RowPropertyType::FloatPositive, cpType, "resolution", "Resolution", sceneProject, entities, settingsGridResolution);
        propertyRow(RowPropertyType::Int, cpType, "rootGridSize", "Root Grid Size", sceneProject, entities, settingsRootGrid);
        propertyRow(RowPropertyType::Int, cpType, "levels", "Levels", sceneProject, entities, settingsLevels);
        propertyRow(RowPropertyType::Vector2, cpType, "offset", "Offset", sceneProject, entities);
        endTable();
    }

    separatorText("Texturing");
    beginTable(cpType, getLabelSize("Detail Tiles"), "terrain_tiling");
    propertyRow(RowPropertyType::FloatPositive, cpType, "textureBaseTiles", "Base Tiles", sceneProject, entities, settingsResolution);
    propertyRow(RowPropertyType::FloatPositive, cpType, "textureDetailTiles", "Detail Tiles", sceneProject, entities, settingsResolution);
    endTable();

    drawTerrainQualitySection(cpType, sceneProject, entities);

    if (world){
        return;
    }
    separatorText("Ranges");
    beginTable(cpType, getLabelSize("Auto Ranges"), "terrain_ranges_auto");
    propertyRow(RowPropertyType::Bool, cpType, "autoSetRanges", "Auto Ranges", sceneProject, entities);
    endTable();

    if (!terrain.autoSetRanges) {
        drawTrackValues<TerrainComponent, float>(cpType, sceneProject, entities, RowPropertyType::FloatPositive, 0.0f, "terrain", &TerrainComponent::ranges, "ranges");
    }
}

void editor::InspectorWindow::drawLightIntensityRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                                    const RowSettings& settingsFloat){
    Scene* scene = sceneProject->scene;
    const LightComponent& light = scene->getComponent<LightComponent>(entities[0]);
    // the unit as it is drawn: one the type cannot take reads as its neighbour (lux and candela,
    // the same number), LightPhotometry::validUnit
    const LightUnit unit = LightPhotometry::validUnit(light.intensityUnit, light.type);
    bool sameUnit = true;
    for (Entity entity : entities){
        const LightComponent& other = scene->getComponent<LightComponent>(entity);
        sameUnit = sameUnit && LightPhotometry::validUnit(other.intensityUnit, other.type) == unit && other.type == light.type;
    }

    RowSettings settings = settingsFloat;
    if (unit != LightUnit::ENGINE)
        settings.help = std::string("In ") + LightPhotometry::getUnitName(unit) + ", drawn through the scene's Physical Light Exposure (EV100, Lighting settings): " +
                        "a 100000 lx sun at EV100 15 is about 2.5 engine units." + (unit == LightUnit::LUMEN ? " A spot's lumens spread over the whole sphere, so its cone does not change its brightness." : "");
    propertyRow(RowPropertyType::Float, cpType, "intensity", "Intensity", sceneProject, entities, settings);

    // the unit, among those of the type; a change keeps the light as bright (its value converted)
    propertyHeader("Unit", -1, unit != LightUnit::ENGINE, false);
    std::vector<LightUnit> units = {LightUnit::ENGINE};
    if (light.type == LightType::DIRECTIONAL){
        units.push_back(LightUnit::LUX);
    }else if (light.type == LightType::AREA){
        units.push_back(LightUnit::NITS);
    }else{
        units.push_back(LightUnit::CANDELA);
        units.push_back(LightUnit::LUMEN);
    }
    ImGui::SetNextItemWidth(settingsFloat.secondColSize > 0 ? settingsFloat.secondColSize : 6 * ImGui::GetFontSize());
    if (ImGui::BeginCombo("##light_unit", sameUnit ? LightPhotometry::getUnitName(unit) : "---")){
        for (LightUnit option : units){
            if (ImGui::Selectable(LightPhotometry::getUnitName(option), sameUnit && option == unit)){
                const float ev100 = scene->getPhysicalLightEV100();
                auto* multi = new MultiPropertyCmd();
                for (Entity entity : entities){
                    LightComponent converted = scene->getComponent<LightComponent>(entity);
                    LightPhotometry::setIntensityUnit(converted, option, true, ev100);
                    multi->addPropertyCmd<int>(project, sceneProject->id, entity, cpType, "intensityUnit", (int)converted.intensityUnit);
                    multi->addPropertyCmd<float>(project, sceneProject->id, entity, cpType, "intensity", converted.intensity);
                }
                CommandHandle::get(sceneProject->id)->addCommandNoMerge(multi);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine(); helpMarker("Engine: the engine's own intensity, drawn as it is. Lux (directional), Candela and Lumen (point, spot), "
                                  "Nits (an area light's face): "
                                  "physical units, converted on the CPU through the scene's Physical Light Exposure. Changing the unit keeps "
                                  "the light as bright.");
}

void editor::InspectorWindow::drawLightTemperatureRows(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities){
    Scene* scene = sceneProject->scene;
    const LightComponent& light = scene->getComponent<LightComponent>(entities[0]);

    RowSettings settingsUse;
    settingsUse.help = "Colour the light as a black body of the temperature below (Kelvin); its Color then filters that colour.";
    propertyRow(RowPropertyType::Bool, cpType, "useColorTemperature", "Use Color Temperature", sceneProject, entities, settingsUse);
    if (!light.useColorTemperature)
        return;

    RowSettings settingsKelvin;
    settingsKelvin.stepSize = 10.0f;
    settingsKelvin.format = "%.0f K";
    settingsKelvin.secondColSize = 6 * ImGui::GetFontSize();
    propertyRow(RowPropertyType::FloatPositive, cpType, "colorTemperature", "Temperature", sceneProject, entities, settingsKelvin);

    // the black body gradient, 1000 to 20000 K, the light's own marked
    propertyHeader("", -1, false, false);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = std::max(ImGui::GetContentRegionAvail().x, 1.0f);
    const float height = ImGui::GetFrameHeight() * 0.6f;
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const int segments = 48;
    auto colorAt = [](float kelvin){
        const Vector3 linear = LightPhotometry::kelvinToLinearRGB(kelvin);
        const Vector3 srgb = Color::linearTosRGB(linear);
        return ImGui::ColorConvertFloat4ToU32(ImVec4(srgb.x, srgb.y, srgb.z, 1.0f));
    };
    auto kelvinAt = [](float t){
        return LightPhotometry::MIN_TEMPERATURE + t * (LightPhotometry::MAX_TEMPERATURE - LightPhotometry::MIN_TEMPERATURE);
    };
    for (int i = 0; i < segments; i++){
        const float x0 = origin.x + width * (float)i / segments;
        const float x1 = origin.x + width * (float)(i + 1) / segments;
        const ImU32 left = colorAt(kelvinAt((float)i / segments));
        const ImU32 right = colorAt(kelvinAt((float)(i + 1) / segments));
        drawList->AddRectFilledMultiColor(ImVec2(x0, origin.y), ImVec2(x1, origin.y + height), left, right, right, left);
    }
    const float t = std::clamp((light.colorTemperature - LightPhotometry::MIN_TEMPERATURE) /
                               (LightPhotometry::MAX_TEMPERATURE - LightPhotometry::MIN_TEMPERATURE), 0.0f, 1.0f);
    const float markerX = origin.x + width * t;
    drawList->AddRectFilled(ImVec2(markerX - 1.5f, origin.y - 2.0f), ImVec2(markerX + 1.5f, origin.y + height + 2.0f), IM_COL32(20, 20, 20, 255));
    ImGui::Dummy(ImVec2(width, height));

    // Unity's presets
    struct KelvinPreset { const char* name; float kelvin; };
    static const KelvinPreset presets[] = {
        {"Candle", 1900.0f}, {"Tungsten", 2700.0f}, {"Halogen", 3200.0f},
        {"Daylight", 5600.0f}, {"Overcast", 6500.0f}, {"Blue Sky", 10000.0f}
    };
    propertyHeader("Presets", -1, false, false);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##kelvin_presets", "Choose...")){
        for (const KelvinPreset& preset : presets){
            if (ImGui::Selectable((std::string(preset.name) + " (" + std::to_string((int)preset.kelvin) + " K)").c_str())){
                auto* multi = new MultiPropertyCmd();
                for (Entity entity : entities)
                    multi->addPropertyCmd<float>(project, sceneProject->id, entity, cpType, "colorTemperature", preset.kelvin);
                CommandHandle::get(sceneProject->id)->addCommandNoMerge(multi);
            }
        }
        ImGui::EndCombo();
    }
}

void editor::InspectorWindow::drawPhysicalLightExposureRow(SceneProject* sceneProject){
    drawScenePropertyRow<float>(sceneProject, "physical_light_ev100", "Physical Light Exposure", ScenePropertyInputType::DragFloat, 5 * ImGui::GetFontSize(), -6.0f, 24.0f,
        "The camera exposure (EV100) lights in physical units (lux, candela, lumen) are drawn at: it affects only them. "
        "Lights in Engine units are drawn as they are. Sunny 15, Overcast 12, Interior 7, Night 2.");
    // Sunny 16 and its neighbours
    struct ExposurePreset { const char* name; float ev100; };
    static const ExposurePreset presets[] = {{"Sunny", 15.0f}, {"Overcast", 12.0f}, {"Interior", 7.0f}, {"Night", 2.0f}};
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(1);
    // the presets flow onto a second line in a narrow Inspector instead of running past it
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    for (const ExposurePreset& preset : presets){
        if (&preset != presets) textfit::flowNext(ImGui::CalcTextSize(preset.name).x + 2.0f * ImGui::GetStyle().FramePadding.x, right);
        if (ImGui::SmallButton((std::string(preset.name) + "##ev100").c_str())){
            Command* command = new ScenePropertyCmd<float>(project, sceneProject->id, "physical_light_ev100", preset.ev100);
            CommandHandle::get(sceneProject->id)->addCommandNoMerge(command);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("EV100 %.0f", preset.ev100);
    }
}

void editor::InspectorWindow::drawLightComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    LightComponent& light = sceneProject->scene->getComponent<LightComponent>(entities[0]);

    RowSettings settingsFloat;
    settingsFloat.secondColSize = 6 * ImGui::GetFontSize();

    RowSettings settingsCone;
    settingsCone.secondColSize = 6 * ImGui::GetFontSize();
    settingsCone.format = "%.1f";

    RowSettings settingsLightType;
    settingsLightType.enumEntries = &entriesLightType;

    // S105: a Mixed light's bake inputs say so (R11, R65)
    const bool mixed = lightmode::isMixed(light);
    const char* const needsBake = " A bake input of this Mixed light (needs a bake).";

    beginTable(cpType, std::max(getLabelSize("Volumetric Intensity"), getLabelSize("Culling Mask")));
    propertyRow(RowPropertyType::Enum, cpType, "type", "Type", sceneProject, entities, settingsLightType);
    // S105 R10: Point and Spot lights only; drawn disabled on the others
    {
        const bool takesMixed = lightmode::takesMixed(light.type);
        RowSettings settingsMode;
        settingsMode.enumEntries = &entriesLightBakeMode;
        settingsMode.help = takesMixed
            ? "Realtime: lit and shadowed at run time. Mixed: lit at run time, its shadows from static geometry come from the scene's "
              "bake (Window > Rendering > Lighting). Colour, intensity, effects and patterns stay free; moving it, its Range, Soft "
              "Shadows, Source Radius and Bake Bounce need a bake."
            : "Only Point and Spot lights can be Mixed: this light is lit and shadowed at run time.";
        ImGui::BeginDisabled(!takesMixed);
        propertyRow(RowPropertyType::Enum, cpType, "bakeMode", "Mode", sceneProject, entities, settingsMode);
        ImGui::EndDisabled();
        // R65: under Mode, the light's bake status and Bake
        if (mixed && entities.size() == 1)
            drawLightBakeStatus(sceneProject, entities[0]);
    }
    drawLightIntensityRows(cpType, sceneProject, entities, settingsFloat);
    RowSettings settingsRange = settingsFloat;
    if (mixed)
        settingsRange.help = std::string("How far the light reaches.") + needsBake;
    propertyRow(RowPropertyType::Float, cpType, "range", "Range", sceneProject, entities, settingsRange);
    // with a colour temperature, the colour filters the black body's (Unity's Filter)
    propertyRow(RowPropertyType::Color3L, cpType, "color", light.useColorTemperature ? "Filter" : "Color", sceneProject, entities);
    drawLightTemperatureRows(cpType, sceneProject, entities);
    if (light.type != LightType::POINT){
        propertyRow(RowPropertyType::Direction, cpType, "direction", "Direction", sceneProject, entities);
    }
    if (light.type == LightType::AREA){
        // S99 R32: the shape emits from its front along Direction, sized here, not by the scale
        RowSettings settingsShape;
        settingsShape.enumEntries = &entriesAreaLightShape;
        settingsShape.help = "Rectangle (Width x Height) or Disc (Radius), emitting from its front along Direction. Its Intensity is "
                             "the face's brightness (Nits in physical units); the transform's scale does not size it.";
        propertyRow(RowPropertyType::Enum, cpType, "areaShape", "Shape", sceneProject, entities, settingsShape);
        if (light.areaShape == AreaLightShape::DISC){
            propertyRow(RowPropertyType::FloatPositive, cpType, "areaRadius", "Radius", sceneProject, entities, settingsFloat);
        }else{
            propertyRow(RowPropertyType::FloatPositive, cpType, "areaWidth", "Width", sceneProject, entities, settingsFloat);
            propertyRow(RowPropertyType::FloatPositive, cpType, "areaHeight", "Height", sceneProject, entities, settingsFloat);
        }
    }
    if (light.type == LightType::SPOT || light.type == LightType::POINT){
        // S99 R37: an .ies file shaping the light, turned with it; Intensity stays its peak
        RowSettings settingsIes;
        settingsIes.help = "An .ies photometric file (IESNA LM-63) shaping the light, turned with it: vertical angle 0 along its "
                           "forward axis. Intensity stays the profile's peak. Empty: the light's own shape.";
        propertyRow(RowPropertyType::Asset, cpType, "iesProfile", "IES Profile", sceneProject, entities, settingsIes);
    }
    if (light.type != LightType::DIRECTIONAL){
        RowSettings settingsVolumetric = settingsFloat;
        settingsVolumetric.help = "How much of this light the volumetric fog scatters (the nearest 1, 2 or 4 point and spot lights in view, "
                                  "at Low, Medium and High atmosphere quality). With its Shadows on, they reach the fog while the Fog's "
                                  "Light Shafts is on. 0: none.";
        propertyRow(RowPropertyType::FloatPositive, cpType, "volumetricIntensity", "Volumetric Intensity", sceneProject, entities, settingsVolumetric);
        // why the volumetric fog does not scatter this light, under its Volumetric Intensity
        drawAtmosphereDiagnostics(sceneProject, entities[0], false, true);
    }
    if (light.type == LightType::SPOT){
        RowSettings settingsMask;
        settingsMask.allowCameraTexture = false;
        settingsMask.allowTextureSettings = false;
        settingsMask.help = "Optional image projected by the spotlight. Alpha controls intensity when transparency is present; otherwise luminance is used. Empty uses the default circular cone.";
        propertyRow(RowPropertyType::Texture, cpType, "spotMask", "Mask", sceneProject, entities, settingsMask);
        if (light.spotMask.empty()){
            propertyRow(RowPropertyType::HalfCone, cpType, "innerConeCos", "Inner Cone", sceneProject, entities, settingsCone);
            propertyRow(RowPropertyType::HalfCone, cpType, "outerConeCos", "Outer Cone", sceneProject, entities, settingsCone);
        }else{
            propertyRow(RowPropertyType::HalfCone, cpType, "outerConeCos", "Angle Cone", sceneProject, entities, settingsCone);
        }
    }
    RowSettings settingsCulling;
    settingsCulling.help = "Layers this light lights. GameObjects on other layers get no light and cast no shadow from it.";
    propertyRow(RowPropertyType::LayerMask, cpType, "cullingMask", "Culling Mask", sceneProject, entities, settingsCulling);
    RowSettings settingsShading;
    settingsShading.enumEntries = &entriesLightShading;
    settingsShading.help = "Where this light is evaluated on materials whose Lighting is Mixed: Per Pixel (specular, shadows, spot masks) "
                           "or Per Vertex (diffuse only, cheapest). Both leaves it to the material (per pixel under Mixed). "
                           "Materials lit Per Pixel or Per Vertex evaluate every light their own way.";
    propertyRow(RowPropertyType::Enum, cpType, "shading", "Shading", sceneProject, entities, settingsShading);
    endTable();

    // S105 R65: the Effect group, then only the rows the effect reads (R2)
    separatorText("Effect");
    beginTable(cpType, getLabelSize("Minimum"), "light_effect");
    RowSettings settingsEffect;
    settingsEffect.enumEntries = &entriesLightEffect;
    settingsEffect.help = "An animated multiplier on the intensity (Candle, Fire, Strobe...) from the game time: it stops while the game "
                          "is paused, and holds in edit mode unless the Lighting window's Preview Effects is on. No bake.";
    propertyRow(RowPropertyType::Enum, cpType, "effect", "Effect", sceneProject, entities, settingsEffect);
    const uint32_t effectRows = lightmode::effectInputs(light.effect);
    if (effectRows & lightmode::EFFECT_SPEED){
        RowSettings settingsSpeed = settingsFloat;
        settingsSpeed.help = "A multiplier on the effect's own rate.";
        propertyRow(RowPropertyType::FloatPositive, cpType, "effectSpeed", "Speed", sceneProject, entities, settingsSpeed);
    }
    if (effectRows & lightmode::EFFECT_MINIMUM){
        RowSettings settingsMinimum;
        settingsMinimum.help = "The lowest multiplier the effect reaches (0 to 1).";
        propertyRow(RowPropertyType::Float_0_1, cpType, "effectMinimum", "Minimum", sceneProject, entities, settingsMinimum);
    }
    if (effectRows & lightmode::EFFECT_PHASE){
        RowSettings settingsPhase;
        settingsPhase.help = "An offset into the effect's cycle (0 to 1), so copies of a light do not move together.";
        propertyRow(RowPropertyType::Float_0_1, cpType, "effectPhase", "Phase", sceneProject, entities, settingsPhase);
    }
    if (effectRows & lightmode::EFFECT_RATE){
        RowSettings settingsRate;
        settingsRate.floatMin = 1.0f;
        settingsRate.floatMax = 120.0f;
        settingsRate.format = "%.0f Hz";
        settingsRate.help = "The steps a second (1 to 120 Hz): each holds its level for one step. Strobe and Flicker over 3 flashes a "
                            "second can trouble photosensitive players.";
        propertyRow(RowPropertyType::Float, cpType, "effectRate", "Rate", sceneProject, entities, settingsRate);
    }
    if (effectRows & lightmode::EFFECT_SEED){
        RowSettings settingsSeed;
        settingsSeed.help = "The effect's random sequence. 0: derived from the GameObject, so two copies of a light do not move in step.";
        propertyRow(RowPropertyType::UInt, cpType, "effectSeed", "Seed", sceneProject, entities, settingsSeed);
    }
    endTable();

    // S105 R65: the Pattern group of a Point or Spot light, then only the rows the pattern reads (R42)
    if (lightmode::takesPatterns(light.type)){
        separatorText("Pattern");
        beginTable(cpType, getLabelSize("Disco Vertical Speed"), "light_pattern");
        RowSettings settingsPattern;
        settingsPattern.enumEntries = light.type == LightType::SPOT ? &entriesSpotLightPattern : &entriesLightPattern;
        settingsPattern.help = "An animated shape on the light, per pixel (Rotor, Wave, Disco...). Vertex lights, fog and bounce light "
                               "ignore it. No bake. Discoball needs a Point light.";
        propertyRow(RowPropertyType::Enum, cpType, "pattern", "Pattern", sceneProject, entities, settingsPattern);
        const uint32_t patternRows = lightmode::patternInputs(light.pattern);
        if (patternRows & lightmode::PATTERN_SPEED){
            RowSettings settingsSpeed = settingsFloat;
            settingsSpeed.help = "How fast the pattern moves; negative reverses it.";
            propertyRow(RowPropertyType::Float, cpType, "patternSpeed", "Speed", sceneProject, entities, settingsSpeed);
        }
        if (patternRows & lightmode::PATTERN_FREQUENCY){
            RowSettings settingsFrequency = settingsFloat;
            settingsFrequency.help = "How many rings, bands, blades or spots the pattern has.";
            propertyRow(RowPropertyType::FloatPositive, cpType, "patternFrequency", "Frequency", sceneProject, entities, settingsFrequency);
        }
        if (patternRows & lightmode::PATTERN_PHASE){
            RowSettings settingsPhase;
            settingsPhase.help = "An offset into the pattern's cycle (0 to 1).";
            propertyRow(RowPropertyType::Float_0_1, cpType, "patternPhase", "Phase", sceneProject, entities, settingsPhase);
        }
        if (patternRows & lightmode::PATTERN_ROTOR_CENTER){
            RowSettings settingsRotor = settingsFloat;
            settingsRotor.floatMin = -1.0f;
            settingsRotor.floatMax = 1.0f;
            settingsRotor.help = "The width of the light at the centre of the blades (-1 dark, 1 lit).";
            propertyRow(RowPropertyType::Float, cpType, "rotorCenter", "Rotor Center", sceneProject, entities, settingsRotor);
        }
        if (patternRows & lightmode::PATTERN_DISCO_VERTICAL_SPEED){
            RowSettings settingsDisco = settingsFloat;
            settingsDisco.help = "How fast the spots rise along the light's up axis.";
            propertyRow(RowPropertyType::Float, cpType, "discoVerticalSpeed", "Disco Vertical Speed", sceneProject, entities, settingsDisco);
        }
        // a Spot light draws its cone above; a Discoball gives each beam a Point light's cone
        if ((patternRows & lightmode::PATTERN_CONE) && light.type == LightType::POINT){
            propertyRow(RowPropertyType::HalfCone, cpType, "innerConeCos", "Inner Cone", sceneProject, entities, settingsCone);
            propertyRow(RowPropertyType::HalfCone, cpType, "outerConeCos", "Outer Cone", sceneProject, entities, settingsCone);
        }
        if (patternRows & lightmode::PATTERN_SHIMMER_SCALE){
            RowSettings settingsScale = settingsFloat;
            settingsScale.help = "How many blocks a metre the shimmer has.";
            propertyRow(RowPropertyType::FloatPositive, cpType, "shimmerScale", "Shimmer Scale", sceneProject, entities, settingsScale);
        }
        if (patternRows & lightmode::PATTERN_SHIMMER_MINIMUM){
            RowSettings settingsMinimum;
            settingsMinimum.help = "The darkest a block gets (0 to 1).";
            propertyRow(RowPropertyType::Float_0_1, cpType, "shimmerMinimum", "Shimmer Minimum", sceneProject, entities, settingsMinimum);
        }
        endTable();
    }

    // S105 R65: the Bounce group of a Mixed light (R45)
    if (mixed){
        separatorText("Bounce");
        beginTable(cpType, getLabelSize("Indirect Multiplier"), "light_bounce");
        RowSettings settingsBounce;
        settingsBounce.help = "Bake one diffuse bounce of this light off the contributors; its colour, intensity and effect drive it at run "
                              "time (needs a bake).";
        propertyRow(RowPropertyType::Bool, cpType, "bakeBounce", "Bake Bounce", sceneProject, entities, settingsBounce);
        RowSettings settingsMultiplier = settingsFloat;
        settingsMultiplier.help = "A multiplier on the baked bounce light. No bake.";
        propertyRow(RowPropertyType::FloatPositive, cpType, "indirectMultiplier", "Indirect Multiplier", sceneProject, entities, settingsMultiplier);
        RowSettings settingsTint;
        settingsTint.help = "A colour the baked bounce light is multiplied by. No bake.";
        propertyRow(RowPropertyType::Color3L, cpType, "bounceTint", "Bounce Tint", sceneProject, entities, settingsTint);
        endTable();
    }

    drawLightShadows(cpType, sceneProject, entities);
}

void editor::InspectorWindow::drawShadowCaster2DComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    ShadowCaster2DComponent& occluder = sceneProject->scene->getComponent<ShadowCaster2DComponent>(entities[0]);

    RowSettings settingsShape;
    settingsShape.enumEntries = &entriesShadowCaster2DShape;
    settingsShape.help = "Auto Quad derives the outline from this GameObject's mesh bounds; Polygon uses the point list below (local space).";

    beginTable(cpType, getLabelSize("Enabled"));
    propertyRow(RowPropertyType::Enum, cpType, "shape", "Outline", sceneProject, entities, settingsShape);
    if (occluder.shape == ShadowCaster2DShape::POLYGON){
        propertyRow(RowPropertyType::Bool, cpType, "closed", "Closed", sceneProject, entities);
    }
    propertyRow(RowPropertyType::Bool, cpType, "enabled", "Enabled", sceneProject, entities);
    endTable();

    if (occluder.shape == ShadowCaster2DShape::POLYGON && entities.size() == 1){
        Entity entity = entities[0];

        Command* pointsCmd = nullptr;
        auto setPoints = [&](const std::vector<Vector2>& newPoints, bool merge){
            editor::PropertyCmd<std::vector<Vector2>>* cmd = new editor::PropertyCmd<std::vector<Vector2>>(project, sceneProject->id, entity, cpType, "points", newPoints);
            if (!merge){
                cmd->setNoMerge();
            }
            CommandHandle::get(project->getSelectedSceneId())->addCommand(cmd);
            pointsCmd = cmd;
        };

        separatorText("Points");

        // point sub-selected in the scene viewport (click on a handle)
        int selectedPoint = -1;
        if (sceneProject->sceneRender && sceneProject->sceneRender->getSelectedOccluderPointEntity() == entity){
            selectedPoint = sceneProject->sceneRender->getSelectedOccluderPointIndex();
        }

        beginTable(cpType, getLabelSize(ICON_FA_CARET_RIGHT " Point 000"), "shadowcaster2d_points_table");
        for (size_t i = 0; i < occluder.points.size(); i++){
            bool pointSelected = ((int)i == selectedPoint);

            ImGui::PushID(static_cast<int>(i));
            if (pointSelected){
                ImGui::PushStyleColor(ImGuiCol_Text, Theme::Colors::SubSelectionText);
                propertyHeader(std::string(ICON_FA_CARET_RIGHT) + " Point " + std::to_string(i), -1, false, false);
                ImGui::PopStyleColor();
            }else{
                propertyHeader("Point " + std::to_string(i), -1, false, false);
            }

            float deleteButtonWidth = ImGui::CalcTextSize(ICON_FA_TRASH_CAN).x + ImGui::GetStyle().FramePadding.x * 2.0f;
            float value[2] = {occluder.points[i].x, occluder.points[i].y};
            ImGui::SetNextItemWidth(std::max(0.0f, ImGui::GetContentRegionAvail().x - deleteButtonWidth - ImGui::GetStyle().ItemSpacing.x));
            if (ImGui::DragFloat2("##shadowcaster2d_point", value, 1.0f, 0.0f, 0.0f, "%.2f")){
                std::vector<Vector2> newPoints = occluder.points;
                newPoints[i] = Vector2(value[0], value[1]);
                setPoints(newPoints, true);
            }
            if (ImGui::IsItemDeactivatedAfterEdit()){
                if (pointsCmd){
                    pointsCmd->setNoMerge();
                    pointsCmd = nullptr;
                }
            }

            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
            if (ImGui::Button(ICON_FA_TRASH_CAN "##shadowcaster2d_point_delete")){
                std::vector<Vector2> newPoints = occluder.points;
                newPoints.erase(newPoints.begin() + static_cast<std::ptrdiff_t>(i));
                if (sceneProject->sceneRender && (int)i <= selectedPoint){
                    sceneProject->sceneRender->clearOccluderPointSelection();
                }
                setPoints(newPoints, false);
                ImGui::PopStyleColor(2);
                ImGui::PopID();
                break;
            }
            ImGui::PopStyleColor(2);
            ImGui::PopID();
        }
        endTable();

        if (ImGui::Button(ICON_FA_PLUS " Add Point##shadowcaster2d", ImVec2(std::max(0.0f, ImGui::GetContentRegionAvail().x), 0))){
            std::vector<Vector2> newPoints = occluder.points;
            if (newPoints.size() >= 2){
                // continue the outline: offset from the last edge so the new point is visible
                Vector2 last = newPoints[newPoints.size() - 1];
                Vector2 prev = newPoints[newPoints.size() - 2];
                Vector2 dir = last - prev;
                newPoints.push_back(last + dir * 0.5f);
            }else if (newPoints.size() == 1){
                newPoints.push_back(newPoints[0] + Vector2(50.0f, 0.0f));
            }else{
                newPoints.push_back(Vector2(0.0f, 0.0f));
            }
            setPoints(newPoints, false);
        }
    }
}

void editor::InspectorWindow::drawAtmospherePresetsMenu(ComponentType cpType, SceneProject* sceneProject, const std::vector<Entity>& entities,
                                                        const std::vector<AtmospherePreset>& presets, const char* current){
    const std::string popup = "atmosphere_presets_" + std::to_string((int)cpType);
    const std::string button = std::string(current ? current : "Presets") + " " ICON_FA_CARET_DOWN "##" + popup;
    ImGui::TextUnformatted("Preset");
    ImGui::SameLine();
    if (ImGui::Button(button.c_str()))
        ImGui::OpenPopup(popup.c_str());
    if (ImGui::BeginPopup(popup.c_str())){
        for (const AtmospherePreset& preset : presets){
            if (ImGui::MenuItem(preset.name.c_str())){
                std::string error;
                if (Command* cmd = AtmospherePresetCmd::build(project, sceneProject->id, entities, cpType, preset.id, error)){
                    CommandHandle::get(sceneProject->id)->addCommandNoMerge(cmd);
                }else if (!error.empty()){
                    Out::warning("%s", error.c_str());
                }
            }
            if (!preset.description.empty())
                ImGui::SetItemTooltip("%s", preset.description.c_str());
        }
        ImGui::EndPopup();
    }
}

void editor::InspectorWindow::drawVolumetricCloudsComponent(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities){
    VolumetricCloudsComponent& clouds = sceneProject->scene->getComponent<VolumetricCloudsComponent>(entities[0]);

    RowSettings settingsFloat;
    settingsFloat.secondColSize = 6 * ImGui::GetFontSize();
    const float labelSize = getLabelSize("Ambient Light Dimmer");

    const std::vector<AtmospherePreset>& presets = AtmospherePresets::getCloudsPresets();
    const int presetIndex = std::clamp((int)clouds.preset, 0, (int)presets.size() - 1);
    drawAtmospherePresetsMenu(cpType, sceneProject, entities, presets, presets[presetIndex].name.c_str());

    RowSettings settingsRendering;
    settingsRendering.enumEntries = &entriesCloudsRendering;
    settingsRendering.help = "Sky Map: a map of the sky refreshed over a few frames, seen by every camera, behind all geometry. Screen: marched per "
                             "pixel at quarter resolution, in front of far geometry, the main camera only. Automatic: Sky Map at Low and Medium "
                             "Atmosphere Quality, Screen at High.";
    RowSettings settingsQuality;
    settingsQuality.enumEntries = &editor::inspectorwindow::entriesAtmosphereQualityOverride;
    settingsQuality.help = "Caps the clouds' tier below the project's Atmosphere Quality (never raises it).";

    beginTable(cpType, labelSize);
    propertyRow(RowPropertyType::Enum, cpType, "rendering", "Rendering", sceneProject, entities, settingsRendering);
    propertyRow(RowPropertyType::Enum, cpType, "qualityOverride", "Quality Override", sceneProject, entities, settingsQuality);
    endTable();

    if (beginFoldout("Shape")){
        RowSettings settingsCoverage = settingsFloat;
        settingsCoverage.help = "The share of the sky the clouds cover (0..1).";
        RowSettings settingsDensity = settingsFloat;
        settingsDensity.help = "How dense the clouds are (0..1).";
        RowSettings settingsShapeScale = settingsFloat;
        settingsShapeScale.help = "The tiling of the cloud shapes: higher makes smaller clouds.";
        RowSettings settingsShapeFactor = settingsFloat;
        settingsShapeFactor.help = "How much the shapes carve the covered area: 0 flat sheets, 1 rounded heaps.";
        RowSettings settingsErosion = settingsFloat;
        settingsErosion.help = "How much the detail noise erodes the clouds' edges (0..1). Not at Low quality.";
        RowSettings settingsErosionScale = settingsFloat;
        settingsErosionScale.help = "The tiling of the detail noise.";
        beginTable(cpType, labelSize, "clouds_shape");
        propertyRow(RowPropertyType::Float_0_1, cpType, "coverage", "Coverage", sceneProject, entities, settingsCoverage);
        propertyRow(RowPropertyType::Float_0_1, cpType, "density", "Density", sceneProject, entities, settingsDensity);
        propertyRow(RowPropertyType::FloatPositive, cpType, "shapeScale", "Shape Scale", sceneProject, entities, settingsShapeScale);
        propertyRow(RowPropertyType::Float_0_1, cpType, "shapeFactor", "Shape Factor", sceneProject, entities, settingsShapeFactor);
        propertyRow(RowPropertyType::Float_0_1, cpType, "erosionFactor", "Erosion Factor", sceneProject, entities, settingsErosion);
        propertyRow(RowPropertyType::FloatPositive, cpType, "erosionScale", "Erosion Scale", sceneProject, entities, settingsErosionScale);
        endTable();
        endFoldout();
    }

    if (beginFoldout("Layer")){
        RowSettings settingsBottom = settingsFloat;
        settingsBottom.help = "The height (m) of the clouds' base.";
        RowSettings settingsRange = settingsFloat;
        settingsRange.help = "The clouds' thickness (m) above their base.";
        RowSettings settingsCurvature = settingsFloat;
        settingsCurvature.help = "How much the layer bends down with the earth's curvature towards the horizon (0 flat, 1 the earth's).";
        RowSettings settingsMaxDistance = settingsFloat;
        settingsMaxDistance.help = "Clouds farther than this (km) are not drawn.";
        beginTable(cpType, labelSize, "clouds_layer");
        propertyRow(RowPropertyType::Float, cpType, "bottomAltitude", "Bottom Altitude", sceneProject, entities, settingsBottom);
        propertyRow(RowPropertyType::FloatPositive, cpType, "altitudeRange", "Altitude Range", sceneProject, entities, settingsRange);
        propertyRow(RowPropertyType::Float_0_1, cpType, "earthCurvature", "Earth Curvature", sceneProject, entities, settingsCurvature);
        propertyRow(RowPropertyType::FloatPositive, cpType, "maxDistance", "Max Distance", sceneProject, entities, settingsMaxDistance);
        endTable();
        endFoldout();
    }

    if (beginFoldout("Weather")){
        RowSettings settingsMap;
        settingsMap.allowCameraTexture = false;
        settingsMap.allowTextureSettings = false;
        settingsMap.help = "Where the clouds are (red: coverage) and their kind (green: 0 flat stratus .. 1 towering cumulonimbus), tiled over the "
                           "Weather Map Scale. Empty: a built-in map.";
        RowSettings settingsScale = settingsFloat;
        settingsScale.help = "The distance (km) the weather map spans before it repeats.";
        RowSettings settingsDirection = settingsFloat;
        settingsDirection.help = "The direction the wind blows towards, in degrees about the up axis (0 = +Z).";
        RowSettings settingsSpeed = settingsFloat;
        settingsSpeed.help = "The wind's speed (m/s).";
        beginTable(cpType, labelSize, "clouds_weather");
        propertyRow(RowPropertyType::Texture, cpType, "weatherMap", "Weather Map", sceneProject, entities, settingsMap);
        propertyRow(RowPropertyType::FloatPositive, cpType, "weatherMapScale", "Weather Map Scale", sceneProject, entities, settingsScale);
        propertyRow(RowPropertyType::Float, cpType, "windDirection", "Wind Direction", sceneProject, entities, settingsDirection);
        propertyRow(RowPropertyType::FloatPositive, cpType, "windSpeed", "Wind Speed", sceneProject, entities, settingsSpeed);
        endTable();
        endFoldout();
    }

    if (beginFoldout("Lighting")){
        RowSettings settingsSun = settingsFloat;
        settingsSun.help = "Scales the main directional light on the clouds.";
        RowSettings settingsAmbient = settingsFloat;
        settingsAmbient.help = "Scales the scene's ambient light on the clouds.";
        beginTable(cpType, labelSize, "clouds_lighting");
        propertyRow(RowPropertyType::FloatPositive, cpType, "sunLightDimmer", "Sun Light Dimmer", sceneProject, entities, settingsSun);
        propertyRow(RowPropertyType::FloatPositive, cpType, "ambientLightDimmer", "Ambient Light Dimmer", sceneProject, entities, settingsAmbient);
        endTable();
        endFoldout();
    }

    // the first clouds of the scene are drawn (as the Skybox)
    auto all = sceneProject->scene->getComponentArray<VolumetricCloudsComponent>();
    if (all->size() > 1 && all->getEntity(0) != entities[0]){
        ImGui::TextColored(Theme::Colors::WarningText, ICON_FA_TRIANGLE_EXCLAMATION);
        ImGui::SameLine();
        ImGui::TextWrapped("A scene draws its first Volumetric Clouds only: these are not drawn.");
    }
}

// (upstream's drawParticleSystemLegacy rows of ui-scaling-text, Unscaled Time and the "UI particles" note, are S20's
// drawParticleSystemComponent's, InspectorParticles.cpp)
void editor::InspectorWindow::startActionPreview(Entity entity, Scene* scene, SceneProject* sceneProject) {
    if (actionPreviewing) return;

    ActionComponent* actionComp = scene->findComponent<ActionComponent>(entity);
    if (!actionComp) return;

    // One pose owner per root (animation clips 9.R7): an Animation window or Pose window preview
    // of the entities the preview writes stops (and restores) before the snapshot is taken
    releaseActionPreviewOwners();
    actionPreviewOwners = inspectorclips::acquirePreviewOwners(sceneProject->id, scene, entity, [this]() { stopActionPreviewIfActive(); });
    actionComp = scene->findComponent<ActionComponent>(entity);
    if (!actionComp) {
        releaseActionPreviewOwners();
        return;
    }

    actionPreviewSnapshot.clear();
    actionPreviewEntity = entity;
    actionPreviewSceneId = sceneProject->id;

    // Collect all entities that will be affected by the preview
    std::unordered_set<Entity> collected;

    std::function<void(Entity)> collectEntities = [&](Entity e) {
        if (e == NULL_ENTITY || !scene->isEntityCreated(e) || !collected.insert(e).second) return;

        // Save this entity's state
        actionPreviewSnapshot.add(sceneProject->id, scene, e);

        // If entity has an ActionComponent with a target, save the target too
        if (ActionComponent* ac = scene->findComponent<ActionComponent>(e)) {
            if (ac->target != NULL_ENTITY && scene->isEntityCreated(ac->target)) {
                collectEntities(ac->target);
            }
        }

        // If entity has an AnimationComponent, collect child action entities and their targets
        if (AnimationComponent* anim = scene->findComponent<AnimationComponent>(e)) {
            for (const ActionFrame& frame : anim->actions) {
                if (frame.action != NULL_ENTITY && scene->isEntityCreated(frame.action)) {
                    collectEntities(frame.action);
                }
            }
        }
    };

    collectEntities(entity);

    actionComp->state = ActionState::Stopped;
    actionComp->timecount = 0;
    actionComp->stopTrigger = false;
    actionComp->pauseTrigger = false;
    actionComp->startTrigger = true;

    actionPreviewing = true;
}

void editor::InspectorWindow::releaseActionPreviewOwners() {
    // moved out first: a token is released once, also when a release runs a stop
    const std::vector<int> tokens = std::move(actionPreviewOwners);
    actionPreviewOwners.clear();
    for (int token : tokens) {
        PreviewOwner::release(token);
    }
}

void editor::InspectorWindow::stopActionPreviewIfActive() {
    if (!actionPreviewing) {
        releaseActionPreviewOwners();
        return;
    }

    SceneProject* previewSceneProject = project ? project->getScene(actionPreviewSceneId) : nullptr;
    if (previewSceneProject && previewSceneProject->scene) {
        stopActionPreview(previewSceneProject->scene, previewSceneProject);
        return;
    }

    actionPreviewSnapshot.clear();
    actionPreviewing = false;
    actionPreviewPlaying = false;
    actionPreviewEntity = NULL_ENTITY;
    actionPreviewSceneId = 0;
    releaseActionPreviewOwners();
}

void editor::InspectorWindow::stopActionPreview(Scene* scene, SceneProject* sceneProject) {
    if (!actionPreviewing) return;

    // the authored state back, with what commands wrote during the preview
    actionPreviewSnapshot.restore(scene);

    actionPreviewSnapshot.clear();
    actionPreviewing = false;
    actionPreviewPlaying = false;
    actionPreviewEntity = NULL_ENTITY;
    actionPreviewSceneId = 0;
    releaseActionPreviewOwners();
    if (sceneProject) {
        sceneProject->needUpdateRender = true;
    }
}

template<typename Component, typename ValueType>
void editor::InspectorWindow::drawTrackValues(ComponentType cpType, SceneProject* sceneProject, std::vector<Entity> entities, RowPropertyType rowType, const ValueType& defaultNewValue, const char* idPrefix, std::vector<ValueType> Component::*memberPtr, const char* propertyName,
                                         const std::function<void(MultiPropertyCmd*, Entity, Component*, size_t)>& onRemoveValue,
                                         const std::function<void(MultiPropertyCmd*, Entity, Component*)>& onAddValue){
    Component& comp = sceneProject->scene->getComponent<Component>(entities[0]);

    float firstColSize = getLabelSize("Value 000");
    beginTable(cpType, firstColSize, std::string(idPrefix) + "_values_header");

    RowSettings settingsValue;
    settingsValue.secondColSize = -1;

    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextUnformatted("Values");
    ImGui::TableSetColumnIndex(1);

    ImGui::Text("%zu", (comp.*memberPtr).size());
    float trackValuesArrowWidth = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
    std::string addValueLabel = std::string("Add Value##add_") + idPrefix + "_values";
    if (drawSummaryAddButton(addValueLabel, trackValuesArrowWidth)) {
        MultiPropertyCmd* multiCmd = new MultiPropertyCmd();
        for (Entity entity : entities){
            if (Component* trackComp = sceneProject->scene->findComponent<Component>(entity)){
                std::vector<ValueType> newValues = trackComp->*memberPtr;
                ValueType newValue = defaultNewValue;
                if (!newValues.empty()){
                    newValue = newValues.back();
                }
                newValues.push_back(newValue);
                multiCmd->addPropertyCmd<std::vector<ValueType>>(project, sceneProject->id, entity, cpType, propertyName, newValues);
                if (onAddValue){
                    onAddValue(multiCmd, entity, trackComp);
                }
            }
        }

        multiCmd->setNoMerge();
        CommandHandle::get(project->getSelectedSceneId())->addCommand(multiCmd);
    }

    ImGui::SameLine();
    std::string arrowId = std::string("##toggle_") + idPrefix + "_values";
    if (ImGui::ArrowButton(arrowId.c_str(), trackValuesExpanded[idPrefix] ? ImGuiDir_Up : ImGuiDir_Down)){
        trackValuesExpanded[idPrefix] = !trackValuesExpanded[idPrefix];
    }

    bool removedValue = false;

    if (trackValuesExpanded[idPrefix]){
    float clearButtonFramePadding = ImGui::GetStyle().FramePadding.x / 4.0f;
    float clearButtonWidth = ImGui::CalcTextSize(ICON_FA_TRASH_CAN).x;
    ImVec2 inputSize = ImVec2(ImGui::GetContentRegionAvail().x - clearButtonWidth - ImGui::GetStyle().ItemSpacing.x - clearButtonFramePadding * 2, 0);
    if (inputSize.x < 100.0f){
        inputSize.x = 100.0f;
    }

    for (size_t i = 0; i < (comp.*memberPtr).size(); i++){
        std::string valueId = std::string(propertyName) + "[" + std::to_string(i) + "]";
        std::string valueLabel = "Value " + std::to_string(i);

        RowSettings settingsEntry = settingsValue;
        settingsEntry.secondColSize = inputSize.x;
        propertyRow(rowType, cpType, valueId, valueLabel, sceneProject, entities, settingsEntry);

        ImGui::SameLine();

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(clearButtonFramePadding, ImGui::GetStyle().FramePadding.y));
        std::string removeId = std::string(ICON_FA_TRASH_CAN) + "##remove_" + idPrefix + "_value_" + std::to_string(i);
        if (ImGui::Button(removeId.c_str())){
            MultiPropertyCmd* multiCmd = new MultiPropertyCmd();
            for (Entity entity : entities){
                if (Component* trackComp = sceneProject->scene->findComponent<Component>(entity)){
                    if (i < (trackComp->*memberPtr).size()){
                        std::vector<ValueType> newValues = trackComp->*memberPtr;
                        newValues.erase(newValues.begin() + (long int)i);
                        multiCmd->addPropertyCmd<std::vector<ValueType>>(project, sceneProject->id, entity, cpType, propertyName, newValues);
                        if (onRemoveValue){
                            onRemoveValue(multiCmd, entity, trackComp, i);
                        }
                    }
                }
            }

            multiCmd->setNoMerge();
            CommandHandle::get(project->getSelectedSceneId())->addCommand(multiCmd);

            removedValue = true;
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
            break;
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Remove value");
        }
    }

    } // trackValuesExpanded

    if (removedValue){
        endTable();
        return;
    }

    endTable();
}

// the track drawers (InspectorAnimation.cpp) use these
template void editor::InspectorWindow::drawTrackValues<KeyframeTracksComponent, float>(ComponentType, SceneProject*, std::vector<Entity>, RowPropertyType,
    const float&, const char*, std::vector<float> KeyframeTracksComponent::*, const char*,
    const std::function<void(MultiPropertyCmd*, Entity, KeyframeTracksComponent*, size_t)>&, const std::function<void(MultiPropertyCmd*, Entity, KeyframeTracksComponent*)>&);

template void editor::InspectorWindow::drawTrackValues<TranslateTracksComponent, Vector3>(ComponentType, SceneProject*, std::vector<Entity>, RowPropertyType,
    const Vector3&, const char*, std::vector<Vector3> TranslateTracksComponent::*, const char*,
    const std::function<void(MultiPropertyCmd*, Entity, TranslateTracksComponent*, size_t)>&, const std::function<void(MultiPropertyCmd*, Entity, TranslateTracksComponent*)>&);

template void editor::InspectorWindow::drawTrackValues<RotateTracksComponent, Quaternion>(ComponentType, SceneProject*, std::vector<Entity>, RowPropertyType,
    const Quaternion&, const char*, std::vector<Quaternion> RotateTracksComponent::*, const char*,
    const std::function<void(MultiPropertyCmd*, Entity, RotateTracksComponent*, size_t)>&, const std::function<void(MultiPropertyCmd*, Entity, RotateTracksComponent*)>&);

template void editor::InspectorWindow::drawTrackValues<ScaleTracksComponent, Vector3>(ComponentType, SceneProject*, std::vector<Entity>, RowPropertyType,
    const Vector3&, const char*, std::vector<Vector3> ScaleTracksComponent::*, const char*,
    const std::function<void(MultiPropertyCmd*, Entity, ScaleTracksComponent*, size_t)>&, const std::function<void(MultiPropertyCmd*, Entity, ScaleTracksComponent*)>&);
