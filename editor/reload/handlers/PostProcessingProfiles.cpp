// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// .postprofile files (docs/specs/scene-rendering-controls.md R10, S05): the profile library reads the
// file again, and every Post-processing Volume using it takes the new values on the next frame
// (volumes look their profile up each frame they resolve). A profile nothing has read yet is left
// for its first use.

#include "ReloadHandlers.h"

#include "Project.h"
#include "render/PostProcessingProfile.h"

using namespace jasperengine;
using namespace jasperengine::editor;

void reload::reloadPostProcessingProfiles(Context& ctx, const std::vector<std::filesystem::path>& files) {
    bool any = false;
    for (const std::filesystem::path& path : files) {
        const std::string assetPath = ctx.project.normalizeToAssetsRelative(path).generic_string();
        if (PostProcessingProfileLibrary::version(assetPath) == 0) continue;
        PostProcessingProfileLibrary::reload(assetPath);
        ctx.service.recordDone("postprofile", path, 0.0);
        any = true;
    }
    if (!any) return;
    for (SceneProject* sceneProject : ctx.project.getScenesAndPrefabStages())
        if (sceneProject->scene) sceneProject->needUpdateRender = true;
}
