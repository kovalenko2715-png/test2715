// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "ecs/Entity.h"

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace jasperengine {
    class Scene;
}

namespace jasperengine::editor {

    // One script property that holds a reference to a GameObject of the same scene: a GameObject
    // reference, or an element of a list of them (docs/specs/S106-level-design.md R53)
    struct ScriptReferenceSite {
        Entity referrer = NULL_ENTITY;
        uint32_t scriptIndex = 0;       // scripts[scriptIndex] of the referrer's Script component
        uint32_t propertyIndex = 0;     // its properties[propertyIndex]
        std::string script;             // the script's class (a Lua module's file name)
        std::string property;
        int element = -1;               // a list's element, -1 for the property itself
        Entity target = NULL_ENTITY;
    };

    // Reference integrity (R53, R114): who references a GameObject, and which GameObjects a reference
    // of a given type may hold. Reads stored values only; main thread (it walks the scene's arrays).
    class ScriptReferences {
    public:
        // The script properties of `scene` that reference `target`, in Script component order. A
        // reference counts when its stored scene id is 0 (the same scene, as the Inspector stores
        // it) or `sceneId`, the project's id of this scene
        static std::vector<ScriptReferenceSite> to(Scene* scene, Entity target, uint32_t sceneId = 0);
        // the same for any of `targets` (a delete's GameObjects and their children)
        static std::vector<ScriptReferenceSite> toAny(Scene* scene, const std::unordered_set<Entity>& targets, uint32_t sceneId = 0);

        // Whether `target` fits a reference typed `typeName` (a property's ptrTypeName): any
        // GameObject for "" (type = "entity"), "EntityHandle" or "GameObject"; a GameObject with a
        // script of that class; else a GameObject of that engine class ("Sprite", "Camera"; "Mesh"
        // takes every mesh, "Object" every positioned object)
        static bool isValidTarget(Scene* scene, Entity target, const std::string& typeName);

        // "Guard: Enemy.door", "Guard: Enemy.waypoints[2]"
        static std::string describe(Scene* scene, const ScriptReferenceSite& site);
    };

}
