// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "pixelart/PixelArtAssign.h"

#include "Project.h"
#include "texture/Texture.h"
#include "texture/TextureImportSettings.h"
#include "pixelart/PixelArtInput.h"
#include "pixelart/PixelArtRules.h"
#include "util/EntityPath.h"

#include "Scene.h"
#include "command/type/CreateEntityCmd.h"
#include "component/FluidSimulationComponent.h"
#include "component/MeshComponent.h"
#include "component/SpriteComponent.h"
#include "component/TitleArtRendererComponent.h"
#include "component/UIComponent.h"

using namespace jasperengine;
using namespace jasperengine::editor;

namespace jasperengine::editor::pixelart {

FirstSpriteImage firstSpriteImage(Scene* scene, Entity entity, const std::string& assignedPath){
    FirstSpriteImage out;
    if (!scene || assignedPath.empty() || !scene->isEntityCreated(entity))
        return out;
    const SpriteComponent* sprite = scene->findComponent<SpriteComponent>(entity);
    const MeshComponent* mesh = scene->findComponent<MeshComponent>(entity);
    if (!sprite || !mesh || mesh->numSubmeshes == 0 || !sprite->sheet.empty())
        return out;
    // a Title Art Renderer or a Fluid Simulation draws its own picture into it
    if ((scene->isComponentRegistered<TitleArtRendererComponent>() && scene->findComponent<TitleArtRendererComponent>(entity)) ||
        (scene->isComponentRegistered<FluidSimulationComponent>() && scene->findComponent<FluidSimulationComponent>(entity)))
        return out;
    const Texture& current = mesh->submeshes[0].material.baseColorTexture;
    if (!current.getId().empty() || current.isFramebuffer())
        return out;
    const bool placeholder = (sprite->width == CreateEntityCmd::NEW_SPRITE_SIZE && sprite->height == CreateEntityCmd::NEW_SPRITE_SIZE) ||
                             sprite->isNativeSize();
    if (!placeholder || sprite->size.x != 0.0f || sprite->size.y != 0.0f)
        return out;
    out.native = true;
    out.framePivot = sprite->pivotPreset == PivotPreset::BOTTOM_LEFT;
    return out;
}

AssignmentDefaults assignmentDefaults(const Project& project, const std::string& texturePath){
    AssignmentDefaults out;
    if (texturePath.empty())
        return out;
    const std::filesystem::path absolute = project.getAssetsPath() / std::filesystem::path(texturePath);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(absolute, ec))
        return out;
    // without import settings yet: as S14 infers them (an image added in Pixel Art Mode has its own, R1)
    TextureImportSettings settings;
    TextureImportSettings::load(absolute.string(), settings);
    TextureFilter minFilter = TextureFilter::LINEAR, magFilter = TextureFilter::LINEAR;
    textureFilterModeFilters(settings.resolvedFilterMode(project.getDefaultFilterMode()), minFilter, magFilter);
    out.known = true;
    out.minFilter = (int)minFilter;
    out.magFilter = (int)magFilter;
    if (settings.pixelsPerUnit && *settings.pixelsPerUnit != project.getPixelsPerUnit())
        out.pixelsPerUnit = *settings.pixelsPerUnit;
    return out;
}

bool applyAssignmentFilters(const Project& project, Texture& texture){
    if (texture.empty() || texture.isFramebuffer() || texture.isCubeMap())
        return false;
    const AssignmentDefaults defaults = assignmentDefaults(project, texture.getPath());
    if (!defaults.known)
        return false;
    texture.setMinFilter((TextureFilter)defaults.minFilter);
    texture.setMagFilter((TextureFilter)defaults.magFilter);
    return true;
}

bool applyAssignmentFilters(const Project& project, std::vector<std::pair<std::string, Texture>>& textures, const std::string& uniform){
    for (auto& [name, texture] : textures){
        if (name == uniform)
            return applyAssignmentFilters(project, texture);
    }
    return false;
}

std::vector<FixChange> referenceFilterChanges(Project& project, const std::string& texturePath){
    std::vector<FixChange> out;
    const AssignmentDefaults defaults = assignmentDefaults(project, texturePath);
    if (!defaults.known)
        return out;
    const nlohmann::json to = {{"min_filter", rules::filterName((TextureFilter)defaults.minFilter)},
                               {"mag_filter", rules::filterName((TextureFilter)defaults.magFilter)}};
    for (SceneProject& scene : project.getScenes()){
        if (!scene.scene)
            continue;
        EntityPath::Cache paths;
        const std::string scenePath = scenePathOf(project, scene);
        for (Entity entity : scene.entities){
            auto add = [&](const Texture& texture, const char* field){
                if (texture.getPath() != texturePath)
                    return;
                if ((int)texture.getMinFilter() == defaults.minFilter && (int)texture.getMagFilter() == defaults.magFilter)
                    return;
                std::string path = EntityPath::of(scene, entity, &paths);
                if (path.empty() || path[0] != '/')
                    path = "/" + path;
                out.push_back({scenePath + "#" + path, field,
                               {{"min_filter", rules::filterName(texture.getMinFilter())}, {"mag_filter", rules::filterName(texture.getMagFilter())}}, to});
            };
            // (not gated on numSubmeshes: a sprite just created holds its texture there before a
            // frame builds its quad, and an MCP call can come first)
            if (const MeshComponent* mesh = scene.scene->findComponent<MeshComponent>(entity))
                add(mesh->submeshes[0].material.baseColorTexture, "mesh.submeshes[0].material.baseColorTexture");
            if (const UIComponent* ui = scene.scene->findComponent<UIComponent>(entity))
                add(ui->texture, "ui.texture");
        }
    }
    return out;
}

}  // namespace jasperengine::editor::pixelart
