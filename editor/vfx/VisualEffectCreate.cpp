// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "VisualEffectCreate.h"

#include "Project.h"
#include "command/CommandHandle.h"
#include "command/type/CreateEntityCmd.h"
#include "util/FileUtils.h"

#include <filesystem>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

bool vfxedit::isVisualEffectFile(const std::string& path){
    return fs::path(path).extension() == ".vfx";
}

Entity vfxedit::createVisualEffectObject(Project* project, uint32_t sceneId, const std::string& path, Entity parent, std::string* error){
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    if (!sceneProject || !sceneProject->scene){
        if (error) *error = "no scene to create the Visual Effect in";
        return NULL_ENTITY;
    }
    // the component names its effect from the assets folder, as the asset database does
    fs::path effect = FileUtils::pathFromUtf8(path);
    std::error_code ec;
    if (!effect.is_absolute()) effect = project->getProjectPath() / effect;
    if (!fs::exists(effect, ec)) effect = project->getAssetsPath() / FileUtils::pathFromUtf8(path);
    const fs::path relative = fs::relative(effect, project->getAssetsPath(), ec);
    const std::string assetsRelative = ec || relative.empty() ? FileUtils::pathToGenericUtf8(FileUtils::pathFromUtf8(path)) : FileUtils::pathToGenericUtf8(relative);
    std::string name = FileUtils::pathToUtf8(FileUtils::pathFromUtf8(assetsRelative).stem());
    if (name.empty()) name = "Visual Effect";
    CreateEntityCmd* cmd = new CreateEntityCmd(project, sceneId, name, EntityCreationType::VISUAL_EFFECT, parent);
    cmd->setVisualEffect(assetsRelative);
    CommandHandle::get(sceneId)->addCommandNoMerge(cmd);
    return cmd->getEntity();
}
