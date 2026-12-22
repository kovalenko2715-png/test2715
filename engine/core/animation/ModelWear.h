// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/skeleton-sharing-spring-bones-variations.md Part A, D1-D3)
// - Purpose: Wear on Skeleton. A Model with a Root Bone Source binds the joints of its skins to the
//   bones of the source's Model, matched by name and, when both have a humanoid map, by humanoid
//   slot; it keeps its own inverse bind matrices. Whatever moves the source's bones then moves the
//   wearer through the same palette code.
// - matchWear is pure over the scene (reads it, changes nothing): MeshSystem applies its result,
//   and the editor, MCP and Lua report it.
// - Scene::getRigInputsRevision() increases whenever a wear is applied or removed, or something
//   else that decides which bones an Animator must write (Spring Bones' chains) changes:
//   AnimatorRig compares it to rebind (per scene).
// - Thread-safety: main thread.

#ifndef MODEL_WEAR_H
#define MODEL_WEAR_H

#include "Export.h"
#include "ecs/Entity.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine{
    class Scene;
}

namespace jasperengine::anim{

    struct JASPERENGINE_API WearMatch{
        Entity source = NULL_ENTITY;
        // the source, its source and so on to the model whose bones move (a source that wears another)
        std::vector<Entity> chain;
        int matched = 0;                    // distinct wearer joints matched
        int total = 0;                      // distinct wearer joints
        int byHumanoid = 0;                 // of matched: by humanoid slot
        std::vector<std::string> unmatched; // wearer joint names, in skin order, each once
        // per skin binding of the wearer, per joint: the source's bone, NULL_ENTITY where unmatched
        std::vector<std::vector<Entity>> joints;
        // the largest difference between the two rigs' bind poses over the matched joints that
        // are joints of a source skin too (each in its own mesh space)
        float bindDistance = 0.0f;          // metres
        float bindAngleDeg = 0.0f;
        std::string worstBone;
        bool bindMismatch = false;          // above 1 cm or 5 degrees
        std::vector<std::string> warnings;
        std::string error;                  // the source is refused (nothing to apply)
    };

    constexpr float WEAR_BIND_DISTANCE = 0.01f;
    constexpr float WEAR_BIND_ANGLE_DEG = 5.0f;

    // why `source` cannot be `wearer`'s Root Bone Source ("" when it can): not a GameObject, no
    // Model (on it or on a source down its chain), the wearer itself, or a cycle (named)
    JASPERENGINE_API std::vector<Entity> wearChain(Scene* scene, Entity wearer, Entity source, std::string* error);
    JASPERENGINE_API std::string wearSourceError(Scene* scene, Entity wearer, Entity source);

    // The wearer's own joints matched to the source's bones (both models loaded)
    JASPERENGINE_API WearMatch matchWear(Scene* scene, Entity wearer, Entity source);

    // In Play, before Spring Bones: each worn model's own matched bones that have something else
    // under them take their source bone's world pose (ModelComponent::wornFollow), chains first,
    // so an outfit's cape, skirt or a prop under its bones moves with the character
    JASPERENGINE_API void followWornBones(Scene* scene);

    // the name key of the second match: case folded, without a namespace prefix ("mixamorig:Hips")
    JASPERENGINE_API std::string wearNameKey(const std::string& name);


}

#endif // MODEL_WEAR_H
