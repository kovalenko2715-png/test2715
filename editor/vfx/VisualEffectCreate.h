// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A .vfx dropped on the Scene view or the Hierarchy (docs/specs/VFX-visual-effects.md R24): a
// GameObject named after it with a Visual Effect playing it, one undo step "Create Visual Effect
// (<stem>)". Main thread.

#pragma once

#include "ecs/Entity.h"

#include <cstdint>
#include <string>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::vfxedit {

    bool isVisualEffectFile(const std::string& path);

    // `path` absolute, project-relative or assets-relative; NULL_ENTITY with `error` when there is no scene
    Entity createVisualEffectObject(Project* project, uint32_t sceneId, const std::string& path, Entity parent, std::string* error = nullptr);

}
