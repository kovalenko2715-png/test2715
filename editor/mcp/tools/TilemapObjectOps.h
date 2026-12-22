// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// edit_tilemap's `place` op and get_tilemap's objects (docs/specs/S106-level-design.md R119 to R121,
// R124; agent guide docs/mcp/guide/tilemaps.md "Objects"). TilemapGridTools.cpp hands these the ops
// it does not know and the objects part of its reads; the place operation itself is
// tilemap/ObjectPlacement.h, the one the Scene tool uses.
//
// As every op of a call, the place ops write nothing while the ops run: they are parsed and checked,
// then applied with the call's other edits in its one undo step, or not at all.

#include "ecs/Entity.h"
#include "mcp/McpCall.h"
#include "mcp/McpJson.h"
#include "pixelart/PixelProblem.h"
#include "tilemap/ObjectPlacement.h"

#include <cstddef>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
    struct SceneProject;
}

namespace jasperengine::editor::mcp::tilemapobjects {

    using Problem = pixelart::PixelProblem;

    // the place ops of one edit_tilemap call
    class PlaceOps {
    public:
        PlaceOps(Project* project, SceneProject* sceneProject): project(project), sceneProject(sceneProject) {}

        // R119: {"op": "place", "layer", "at", "grid" + "legend" (a letter -> a prefab path or
        // {prefab, name, values}) or "prefab" (+ "name", "values")}: parsed and its prefabs and
        // properties checked; false with the error, its field from the call's root (`where` is the op's)
        bool add(const Json& op, const std::string& where, Problem& error);
        bool empty() const { return items.empty(); }
        // every check of the place operation on `grid` (NULL_ENTITY: the call makes it, and the
        // checks wait for apply): layers, references, limits that refuse
        bool plan(Entity grid, Problem& error);
        // the Object Layers the call names that the Grid lacks, then the place operation, on the
        // scene's history; then everything since `mark` (the call's other edits too) is one undo
        // step. On failure everything since `mark` is undone
        bool apply(Entity grid, size_t mark, Problem& error);
        // the result's `objects` (each: entity, name, prefab, cell, layer, moved) and warnings
        void report(Json& result) const;
        // " N object(s) placed." for the result's text
        std::string summary(bool preview) const;
        // a call on a Grid that has no Tilemap Layer: its place ops alone, preview or applied, and
        // the reply; false with the error (the caller fails the call with it)
        bool replyAlone(const CallPtr& call, Entity grid, bool preview, Problem& error);

    private:
        struct Item {
            objectplacement::PlaceItem place;
            std::string layerName;      // "" : the Grid's first Object Layer, else "Objects"
            std::string where;          // the op or legend entry it came from
            std::string layerWhere;     // the op's `layer` field
        };
        Project* project;
        SceneProject* sceneProject;
        std::vector<Item> items;
        std::vector<std::string> warnings;
        objectplacement::PlaceResult planned;
        bool applied = false;

        // the item's Object Layer on `grid`: an existing one (else NULL_ENTITY: to make); false with
        // not_object_layer when the name is another GameObject's
        bool resolveLayer(Item& item, Entity grid, Problem& error) const;
        objectplacement::PlaceRequest request() const;
        // a place operation error, its "items[i]" field named as the call gave it
        Problem located(const Problem& error) const;
    };

    // R121: the objects of every Object Layer of `grid`, each {entity, name, prefab, layer, cell,
    // values (the script properties that differ from its prefab)}, at most `limit`
    Json gridObjects(Project* project, SceneProject* sceneProject, Entity grid, size_t limit);

    // get_tilemap on a Grid (or an Object Layer of one) that has Object Layers and no Tilemap Layer:
    // the Grid's picture and, with include_tiles, its objects; false (nothing replied) otherwise
    bool replyGridWithoutLayers(const CallPtr& call, Project* project, SceneProject* sceneProject, Entity entity);

}
