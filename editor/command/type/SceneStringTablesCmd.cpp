// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "SceneStringTablesCmd.h"

#include "util/AssetDatabase.h"

#include <utility>

using namespace jasperengine;

bool editor::SceneStringTablesCmd::tableRef(Project& project, const std::string& pathOrGuid, AssetRef& out, std::string& error) {
    // a table just written is imported, as every reference the editor resolves is
    const AssetDatabase::Resolution found = project.resolveAsset(pathOrGuid, std::string(), AssetType::StringTable);
    if (!found.found() || found.type != AssetType::StringTable) {
        error = pathOrGuid + " is not a String Table of the project (a .stringtable path, e.g. assets/l10n/ui.stringtable, or its GUID)";
        return false;
    }
    out = AssetRef(found.path, found.guid);
    return true;
}

editor::SceneStringTablesCmd::SceneStringTablesCmd(Project* project, uint32_t sceneId, std::vector<AssetRef> tables)
    : project(project), sceneId(sceneId), newTables(std::move(tables)) {
    if (SceneProject* sceneProject = project->getScene(sceneId)) {
        oldTables = sceneProject->stringTables;
        wasModified = sceneProject->isModified;
    }
}

bool editor::SceneStringTablesCmd::execute() {
    SceneProject* sceneProject = project->getScene(sceneId);
    if (!sceneProject) return false;
    oldTables = sceneProject->stringTables;
    sceneProject->stringTables = newTables;
    sceneProject->isModified = true;
    return true;
}

void editor::SceneStringTablesCmd::undo() {
    SceneProject* sceneProject = project->getScene(sceneId);
    if (!sceneProject) return;
    sceneProject->stringTables = oldTables;
    sceneProject->isModified = wasModified;
}
