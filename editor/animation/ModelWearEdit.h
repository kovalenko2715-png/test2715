// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Wear on Skeleton's editor edits (docs/specs/skeleton-sharing-spring-bones-variations.md R11-R14):
// Wear on Selected Character's plan and its one undo step, and the Root Bone Source set from
// MCP, each through PropertyCmds on ModelComponent::rootBoneSource.

#ifndef MODELWEAREDIT_H
#define MODELWEAREDIT_H

#include "ecs/Entity.h"

#include <string>
#include <vector>

namespace jasperengine{
    class Scene;
}

namespace jasperengine::editor{
    class Command;
    class Project;
}

namespace jasperengine::editor::modelwear{

    // Of a selection of GameObjects with a Model (two or more): the character, the one with an
    // Animator (else the last selected), and the others, which wear it. False with `reason`.
    bool planWear(Scene* scene, const std::vector<Entity>& selection, Entity& character, std::vector<Entity>& wearers, std::string& reason);

    // every wearer's Root Bone Source set to `character` (NULL_ENTITY clears), one undo step
    // named "Wear on <character>" ("Clear Root Bone Source" when clearing); nullptr when nothing changes
    Command* wearCommand(Project* project, uint32_t sceneId, Scene* scene, Entity character, const std::vector<Entity>& wearers);

}

#endif // MODELWEAREDIT_H
