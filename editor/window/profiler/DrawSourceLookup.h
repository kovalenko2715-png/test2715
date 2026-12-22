// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The GameObject a draw record names (render/DrawSource.h; docs/specs/profiler-attribution.md
// R19, R20, R24): the open or playing scene whose Scene it is, the GameObject's name and the
// model file it draws, and selecting it. A record's scene key is compared with the live scenes,
// never dereferenced, so a record that outlived its scene names nothing.

#include "ecs/Entity.h"

#include <cstdint>
#include <string>

namespace jasperengine {
    class Scene;
}

namespace jasperengine::editor {

    class Project;
    struct SceneProject;

    struct DrawSourceInfo {
        SceneProject* sceneProject = nullptr;
        Scene* scene = nullptr;
        std::string name;           // the GameObject's
        std::string sceneName;
        std::string model;          // the model file it (or an ancestor) draws, project-relative; "" none
    };

    // false when the scene is gone or the entity is not in it
    bool resolveDrawSource(Project* project, const void* scene, Entity entity, DrawSourceInfo& out);
    // selects the GameObject (Hierarchy and Inspector follow); false when it cannot be found
    bool selectDrawSource(Project* project, const void* scene, Entity entity);

}
