// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "NativePluginValuesCmd.h"

using namespace jasperengine;

editor::NativePluginValuesCmd::NativePluginValuesCmd(Project* project, const Values& after)
    : project(project), before(project->getNativePluginValues()), after(after) {
}

bool editor::NativePluginValuesCmd::apply(const Values& values){
    project->setNativePluginValues(values);
    if (project->getProjectPath().empty())
        return true;
    return project->saveProjectFile();
}

bool editor::NativePluginValuesCmd::execute(){
    return apply(after);
}

void editor::NativePluginValuesCmd::undo(){
    apply(before);
}

bool editor::NativePluginValuesCmd::mergeWith(Command* otherCommand){
    NativePluginValuesCmd* older = dynamic_cast<NativePluginValuesCmd*>(otherCommand);
    if (older == nullptr || older->project != project)
        return false;
    before = older->before;
    return true;
}

std::vector<editor::Command::Touched> editor::NativePluginValuesCmd::touchedPaths(bool) const{
    if (project->getProjectPath().empty())
        return {};
    return {{project->getProjectPath() / "project.yaml", false}};
}
