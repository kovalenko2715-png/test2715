// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "ecs/Entity.h"

namespace jasperengine::editor {

    class Project;
    struct SceneProject;

    // The Inspector's "Referenced By" of one GameObject (docs/specs/S106-level-design.md R53, R114):
    // the script properties of its scene that reference it (ScriptReferences::to), a click selecting
    // the referrer. Nothing is drawn when none does.
    void drawReferencedBy(Project* project, SceneProject* sceneProject, Entity entity);

}
