// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef LEVEL_WORLD_COMPONENT_H
#define LEVEL_WORLD_COMPONENT_H

#include "Export.h"
#include "ecs/Entity.h"
#include "level/LevelTypes.h"
#include "math/Vector2.h"
#include "util/FunctionSubscribe.h"

#include <cstdint>
#include <vector>

namespace jasperengine{

    class WorldLevel;

    // A Level World (docs/specs/S106-level-design.md R56-R62, §6.3, §6.4): on the parent of
    // Levels (its children with a Level component), their layout and, in Play, which of them stay
    // active around the focuses (LevelWorldSystem). Only the authored fields are saved, cloned
    // and cooked; the events and the runtime fields below them are not.
    struct JASPERENGINE_API LevelWorldComponent{
        LevelLayout layout = LevelLayout::Free;
        // Grid: positions and sizes are multiples of it
        Vector2 cellSize = Vector2(320.0f, 180.0f);
        // Horizontal / Vertical: the gap between consecutive Levels
        float spacing = 0.0f;
        LevelStreaming streaming = LevelStreaming::Off;
        // Neighbours: how many side or corner steps from a focus's Level stay active
        int32_t neighbourSteps = 1;
        // the GameObjects whose Levels stay active; none: the scene's main camera
        std::vector<Entity> focus;
        // entering a Level sets the bounds of the main camera's Camera Follow to its rectangle
        bool confineCamera = false;

        // the first focus moved into another Level (previous: nil the first time)
        FunctionSubscribe<void(WorldLevel, WorldLevel)> onLevelEntered;
        // the World activated / deactivated a Level
        FunctionSubscribe<void(WorldLevel)> onLevelActivated;
        FunctionSubscribe<void(WorldLevel)> onLevelDeactivated;

        // every event, for the clears at Stop and on tag removal (tools/check_event_clears.py)
        template<typename F> void forEachEvent(F&& f) {
            f(onLevelEntered); f(onLevelActivated); f(onLevelDeactivated);
        }

        // ---- runtime (not saved): LevelWorldSystem's state, reset at Stop
        // the focuses scripts added (LevelWorld:addFocus)
        std::vector<Entity> addedFocus;
        // the listed focuses scripts took off (LevelWorld:removeFocus)
        std::vector<Entity> removedFocus;
        // the Levels this World deactivated: the only ones it ever activates again, so a Level
        // saved inactive stays inactive
        std::vector<Entity> deactivated;
        // its Levels in sibling order, found again when the count of Levels or a setting changes
        std::vector<Entity> levels;
        // the Level holding each focus at the last evaluation (NULL_ENTITY: none), focus order
        std::vector<Entity> focusLevels;
        // the Level holding the first focus (NULL_ENTITY: none), and the last one it entered
        Entity currentLevel = NULL_ENTITY;
        Entity enteredLevel = NULL_ENTITY;
        // the scene's count of Levels at the last evaluation: one added or removed re-evaluates
        size_t seenLevels = 0;
        // the next update evaluates the whole World (a focus or a setting changed)
        bool dirty = true;
        // what the last update did: 0 nothing (no per-frame work), 1 checked the focuses, 2 evaluated
        uint8_t lastWork = 0;
    };

}

#endif //LEVEL_WORLD_COMPONENT_H
