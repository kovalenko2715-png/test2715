// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// .vfx Visual Effects (docs/specs/VFX-visual-effects.md R105, AC43): a changed file reloads its
// open VisualEffectDocument (the Designer, the Inspector and MCP see it), the document observers
// (previews) hear about it whether it is open or not, and the runtime's shared copy reads it again
// (the scenes' playing instances rebind on its new revision). A file that does
// not read is a problem {path, message} and the last good version stays loaded; what the read
// warns about is a warning.

#include "ReloadHandlers.h"

#include "Project.h"
#include "asset/AssetFileWrite.h"
#include "vfx/VfxCodec.h"
#include "vfx/VisualEffectDocument.h"

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

void reload::reloadVisualEffects(Context& ctx, const std::vector<fs::path>& files) {
    std::vector<fs::path> changed;
    for (const fs::path& path : files) {
        std::string text;
        std::error_code ec;
        if (!fs::is_regular_file(path, ec) || !assetio::readFile(path, text)) {
            ctx.service.recordDone("vfx", path, 0.0);
            continue;
        }
        vfx::VfxDocument doc;
        std::vector<vfx::Issue> issues;
        const bool ok = vfx::VfxCodec::read(text, doc, issues);
        const std::string relative = rel(ctx.project, path);
        std::string firstError;
        for (const vfx::Issue& issue : issues) {
            const std::string message = issue.path.empty() ? issue.message : issue.path + ": " + issue.message;
            if (issue.error && firstError.empty()) firstError = message;
            if (!ok && issue.error) {
                ctx.result.problems.push_back(Json{{"path", relative}, {"message", "Not a valid Visual Effect: " + message + " (the last good version stays loaded)"}});
            } else {
                ctx.result.problems.push_back(Json{{"path", relative}, {"severity", issue.error ? "error" : "warning"}, {"message", message}});
            }
        }
        changed.push_back(path);
        ctx.service.recordDone("vfx", path, 0.0, ok, ok ? std::string() : firstError);
    }
    if (changed.empty()) return;
    vfxedit::VisualEffectDocuments::filesChanged(changed, vfxedit::VfxChangeOrigin::Disk);
    vfxedit::reloadVfxRuntimeAssets(ctx.project, changed);
    for (SceneProject* sceneProject : ctx.project.getScenesAndPrefabStages()) {
        if (sceneProject->scene) sceneProject->needUpdateRender = true;
    }
}
