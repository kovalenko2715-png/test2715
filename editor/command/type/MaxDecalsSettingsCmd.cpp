// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "MaxDecalsSettingsCmd.h"

using namespace jasperengine;

editor::MaxDecalsSettingsCmd::MaxDecalsSettingsCmd(Project* project, uint32_t before, uint32_t after)
    : project(project), before(before), after(after) {
}

bool editor::MaxDecalsSettingsCmd::apply(uint32_t maxDecals){
    // a refused save puts the previous value back, so memory and project.yaml never disagree
    const uint32_t previous = project->getMaxDecals();
    project->setMaxDecals(maxDecals);
    if (!project->getProjectPath().empty() && !project->saveProjectFile()){
        project->setMaxDecals(previous);
        return false;
    }
    // the exported game.json carries it
    project->markGeneratedSourcesDirty();
    return true;
}

bool editor::MaxDecalsSettingsCmd::execute(){
    return apply(after);
}

void editor::MaxDecalsSettingsCmd::undo(){
    apply(before);
}

std::vector<editor::Command::Touched> editor::MaxDecalsSettingsCmd::touchedPaths(bool) const{
    if (project->getProjectPath().empty())
        return {};
    return {{project->getProjectPath() / "project.yaml", false}};
}
