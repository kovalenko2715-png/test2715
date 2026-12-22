// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "command/type/PrefabPlacementCmd.h"

#include "Project.h"
#include "util/Prefab.h"

using namespace jasperengine;
using namespace jasperengine::editor;

editor::PrefabPlacementCmd::PrefabPlacementCmd(Project* project, std::filesystem::path prefab, std::optional<PrefabPlacement> after, std::string stepName)
    : project(project), prefab(std::move(prefab)), after(std::move(after)), stepName(std::move(stepName)) {}

bool editor::PrefabPlacementCmd::write(const std::optional<PrefabPlacement>& placement) {
    lastFailure.clear();
    Prefab* asset = project ? project->loadPrefabAsset(prefab) : nullptr;
    if (!asset) {
        lastFailure = "the prefab " + prefab.generic_string() + " could not be read";
        return false;
    }
    const std::shared_ptr<const PrefabPlacement> previous = asset->placement;
    asset->placement = placement ? std::make_shared<const PrefabPlacement>(*placement) : nullptr;
    if (project->savePrefabToDisk(prefab) != SaveResult::Saved) {
        asset->placement = previous;
        lastFailure = "the prefab " + prefab.generic_string() + " could not be written";
        return false;
    }
    return true;
}

bool editor::PrefabPlacementCmd::execute() {
    if (!captured) {
        Prefab* asset = project ? project->loadPrefabAsset(prefab) : nullptr;
        if (!asset) {
            lastFailure = "the prefab " + prefab.generic_string() + " could not be read";
            return false;
        }
        // the path the asset has, whichever link named it
        prefab = project->getPrefabAssetPath(prefab);
        if (asset->placement) before = *asset->placement;
        captured = true;
    }
    return write(after);
}

void editor::PrefabPlacementCmd::undo() {
    if (!write(before)) undoProblem = lastFailure;
}

std::vector<Command::Touched> editor::PrefabPlacementCmd::touchedPaths(bool) const {
    if (!project) return {};
    return {Touched{project->getProjectPath() / prefab, false}};
}
