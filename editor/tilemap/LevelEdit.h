// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The editor's Level edits (docs/specs/S106-level-design.md R56, R59, R65, R108, R116, R117, D11):
// a new Level beside another or at a corner, a Level's rectangle set by its Level World's layout
// rule, and the GameObject > 2D Object creations. Each apply is one undo step on the scene's
// history; a plan reads the scene and writes nothing (what a preview shows). The Scene view's
// frames and handles and the MCP ops call these; the rules themselves are level/LevelLayout.h.

#include "ecs/Entity.h"
#include "level/LevelLayout.h"
#include "math/Vector2.h"
#include "math/Vector4.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace jasperengine::editor {

    class Project;

}

namespace jasperengine::editor::leveledit {

    // R65: a new Level: its size, at a corner of its parent's space or beside another Level
    struct NewLevel{
        // "" names it "Level <n>", n one past the Levels its parent has
        std::string name;
        Vector2 size = Vector2(320.0f, 180.0f);
        // the bottom-left corner in the parent's space (unused when `beside` is set)
        Vector2 at = Vector2(0.0f, 0.0f);
        int32_t depth = 0;
        // a Level to stand beside on `side` (the new one goes under its parent)
        Entity beside = NULL_ENTITY;
        levels::LevelSide side = levels::LevelSide::East;
        // none: R108's least used palette colour
        std::optional<Vector4> color;
        // made in the prefab being edited (CreateEntityCmd's addToPrefab)
        bool addToPrefab = false;
    };

    // what a plan or an apply found: the rectangles (the parent's space) every Level of the parent
    // takes, in sibling order; nothing written when `error` is set
    struct LevelPlan{
        std::string error;
        Entity parent = NULL_ENTITY;
        std::string name;
        // the parent's Levels before the edit, in sibling order
        std::vector<Entity> levels;
        // the Level's rectangle and sibling index after the edit
        levels::LevelBox box;
        size_t index = 0;
        // every Level's rectangle after the edit, in the new sibling order (a new Level at `index`)
        std::vector<levels::LevelBox> boxes;
        // the new sibling order of the existing Levels (setLevelRect): order[k] indexes `levels`
        std::vector<size_t> order;
        // R124's level_overlap: its interior meets another Level's at its depth
        bool overlaps = false;
        // nothing would change (setLevelRect)
        bool unchanged = false;
        Vector4 color;
        // apply: the Level made or changed
        Entity entity = NULL_ENTITY;
    };

    // R65: where a new Level goes under `parent` (a Level World, else any GameObject: no rule but
    // Free's), or beside `beside`; nothing written
    LevelPlan planLevel(Project* project, uint32_t sceneId, Entity parent, const NewLevel& level);
    // ... and makes it: the Level, the sibling place and the positions the layout rule gives the
    // other Levels, one undo step ("Create Level")
    LevelPlan createLevel(Project* project, uint32_t sceneId, Entity parent, const NewLevel& level);

    // R56, R59, R116: a Level's rectangle set to `corner` and `size` (its parent's space) by its
    // Level World's rule: Grid snaps, Horizontal / Vertical reorder by where it is dropped and lay
    // every Level out. Only rectangles change, never what a Level holds. Nothing written.
    LevelPlan planLevelRect(Project* project, uint32_t sceneId, Entity level, Vector2 corner, Vector2 size);
    // ... and applies it: one undo step ("Move Level", "Resize Level"); `unchanged` adds none
    LevelPlan setLevelRect(Project* project, uint32_t sceneId, Entity level, Vector2 corner, Vector2 size);

    // GameObject > 2D Object > Level World (R117): a Level World with one Level, one undo step;
    // returns the Level World
    Entity createLevelWorld(Project* project, uint32_t sceneId, Entity parent, bool addToPrefab);
    // GameObject > 2D Object > Object Layer (R48, R117): under the Grid of `parent` (the
    // GameObject's own, or the nearest one above it), else under a new Grid; one undo step;
    // returns the Object Layer
    Entity createObjectLayer(Project* project, uint32_t sceneId, Entity parent, bool addToPrefab);
    // GameObject > 2D Object > Level (R65, R117): with a Level World selected, a Level in it; with a
    // Level selected, a Level beside it (east, south in a Vertical World) under the same parent;
    // otherwise a Level under `selected` beside its last Level, or at its origin. The size is the
    // World's cell (Grid) or its neighbour's. One undo step; returns the Level
    Entity createLevelFromMenu(Project* project, uint32_t sceneId, Entity selected, bool addToPrefab);

}
