// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R61)
// - Purpose: what the Inspector adds under a Visual Effect's reflected fields: the effect's
//   exposed parameters as fields (a checkbox overrides one, a reset removes it: "overrides.<name>",
//   one undo step each), a binding per path of the effect, and the test strip (Play, Stop and a
//   time slider that plays or scrubs the instance in the Scene view without entering Play, through
//   VfxSystem's edit-mode preview, which writes no saved value).
// - The test strip owns its GameObject through PreviewOwner while it plays, so another preview
//   (or Play) stops it first.
// - Thread-safety: main thread (ImGui).

#pragma once

#include "ecs/Entity.h"

#include <vector>

namespace jasperengine::editor {
    class Project;
    struct SceneProject;
}

namespace jasperengine::editor::vfxedit {

    void drawVisualEffectInspector(Project* project, SceneProject* sceneProject, const std::vector<Entity>& entities);

}
