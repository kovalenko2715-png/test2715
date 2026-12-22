// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Objects on the grid (docs/specs/S106-level-design.md R48 to R52, R54, D6, D8, D11): the one place
// operation the Scene tool, the Scene view's prefab drop and MCP's `place` op share, the prefab's
// placement block (util/PrefabPlacement.h) as a palette reads and writes it, the snap rule, the
// limits per Level and the read-back of what an Object Layer holds.
//
// A placed object is a plain prefab instance under an Object Layer (R54): nothing here adds a
// runtime component. Positions are the Object Layer's local space; cells are its Grid's (the layer's
// own transform under the Grid, as a Tilemap Layer's). Main thread (ECS, command history).

#include "component/ObjectLayerComponent.h"
#include "ecs/Entity.h"
#include "math/Ray.h"
#include "math/Vector3.h"
#include "math/Vector4.h"
#include "pixelart/PixelProblem.h"
#include "script/ScriptProperty.h"
#include "tilemap/TileGridLayout.h"
#include "util/PrefabPlacement.h"

#include "json.hpp"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace jasperengine {
    class Scene;
}

namespace jasperengine::editor {
    class Project;
    struct SceneProject;
}

namespace jasperengine::editor::objectplacement {

    using pixelart::PixelProblem;

    // ---- the placement block (R49)

    // the block a prefab is placed with: its own, else the nearest base's along its variant chain;
    // none when no prefab of the chain has one. Read from the prefab files (again when a file's time
    // or size changes), so a block written there by hand counts at once
    std::optional<PrefabPlacement> placementOf(Project* project, const std::filesystem::path& prefab);
    // the prefab's own block, its bases not looked at
    std::optional<PrefabPlacement> ownPlacementOf(Project* project, const std::filesystem::path& prefab);
    // sets the prefab's own block (none removes it): one step on the project history named
    // `stepName`; false + `error` when the prefab cannot be read or written
    bool setPlacement(Project* project, const std::filesystem::path& prefab, std::optional<PrefabPlacement> placement,
                      const std::string& stepName, std::string& error);
    // the twelve colours the Objects tab offers for a block (sRGB)
    const std::vector<Vector4>& placementColors();
    // R112: the block a prefab dragged into the Objects tab gets: the defaults, its colour one of
    // placementColors() by its file name (the same prefab always gets the same one)
    PrefabPlacement defaultPlacement(const std::filesystem::path& prefab);
    // the project's prefabs that have a block (their own or a base's), project-relative, sorted
    std::vector<std::filesystem::path> placeablePrefabs(Project* project);

    // ---- an Object Layer and its Grid's cells

    struct LayerInfo {
        Scene* scene = nullptr;
        Entity layer = NULL_ENTITY;
        Entity grid = NULL_ENTITY;
        TileGridSpec spec;
        ObjectSnap snap = ObjectSnap::CellCenter;
    };
    // false when `layer` is no Object Layer under a Grid
    bool layerInfo(Scene* scene, Entity layer, LayerInfo& out);
    // the snap an instance of `prefab` takes on a layer of `layerSnap`: its block's, else the layer's
    ObjectSnap snapOf(Project* project, const std::filesystem::path& prefab, ObjectSnap layerSnap);
    // R48: where an object stands in `cell`, in the Grid's plane: the cell's centre, the middle of
    // its bottom edge (the bounding box's bottom, under the centre), its anchor corner (S50 R8), or
    // for None `dropped` (the cell's centre without one)
    TilePoint snapPoint(const TileGridSpec& spec, ObjectSnap snap, CellCoord cell, const std::optional<TilePoint>& dropped = std::nullopt);
    // a plane point in the layer's local space; the off-plane coordinate (z on an XY Grid) is `keep`'s
    Vector3 planeToPosition(const TileGridSpec& spec, TilePoint point, const Vector3& keep);
    TilePoint positionToPlane(const TileGridSpec& spec, const Vector3& position);
    // the cell an object at `position` (layer space) stands in: a snapped object's own cell, also
    // when its point lies on the cell's bottom edge or corner
    CellCoord cellOfPosition(const TileGridSpec& spec, const Vector3& position);
    // a pick ray onto the layer's plane: the plane point and its cell; false when the ray misses it
    bool rayToCell(Scene* scene, const LayerInfo& info, const Ray& ray, TilePoint& point, CellCoord& cell);

    // ---- what an Object Layer holds

    struct PlacedObjectInfo {
        Entity entity = NULL_ENTITY;
        // project-relative; empty for a child that is no prefab instance
        std::filesystem::path prefab;
        CellCoord cell;
    };
    // the layer's children in hierarchy order, each with the cell it stands in
    std::vector<PlacedObjectInfo> objectsOf(SceneProject* sceneProject, Entity layer);
    // the layer's children standing in `cell`, the last one (drawn on top) first
    std::vector<Entity> objectsAt(SceneProject* sceneProject, Entity layer, CellCoord cell);

    // R121: a script property of an object whose value differs from its prefab's (its root's
    // scripts, by script class and occurrence)
    struct ObjectValue {
        std::string property;
        ScriptProperty declared;      // the instance's property: type, element type, value
    };
    // every script property of `object` (a prefab instance root) whose value is not its prefab's, in
    // script then declaration order; empty for a GameObject that is no instance
    std::vector<ObjectValue> differingValues(Project* project, SceneProject* sceneProject, Entity object);

    // ---- limits (R51)

    // the instances of `prefab` (by its GUID) counted against its maxPerLevel for an object placed
    // under `layer` (or, while the layer is still to be made, under `grid`): the ones in the same
    // Level (levels::levelOf), or without a Level the scene's that are in none; scene order, so the
    // first is the oldest
    std::vector<Entity> limitScope(Project* project, SceneProject* sceneProject, Entity layerOrGrid, const std::filesystem::path& prefab);

    // ---- the place operation (R50 to R52)

    struct PlaceItem {
        std::filesystem::path prefab;           // project-relative .prefab
        Entity layer = NULL_ENTITY;             // the Object Layer
        // planPlace only: with no layer yet, the Grid it will be made under (its snap: Cell Center)
        Entity grid = NULL_ENTITY;
        CellCoord cell;
        // where it was dropped (snap None); without one the cell's centre
        std::optional<TilePoint> dropped;
        // "" keeps the prefab root's name (numbered where a sibling has it); a name other values
        // of the same request name it by (R50, R120)
        std::string name;
        // {property: value}, set as per-property overrides (R47): values as set_properties takes
        // them; on a reference property a string names an object of this request or the path of a
        // GameObject of the scene; on a vec2 / vec3 property {"cell": [x, y]} is that cell's centre
        // relative to the object, on a list of them {"cells": [[x, y], ...]} (R46, R120)
        nlohmann::json values = nlohmann::json::object();
    };

    struct PlaceRequest {
        std::vector<PlaceItem> items;
        // R52: the instance placed before this request in the same placing session (the Scene
        // tool's): it takes the first new instance of its prefab on its chain property
        Entity chainFrom = NULL_ENTITY;
        // the undo step's name; "" gives "Place <prefab>" or "Place Objects"
        std::string undoName;
        // a map import (R73): what the file holds, as it holds it: each item at its `dropped`
        // point whatever the snap, and no limit (R51) or chain (R52) applies
        bool exact = false;
    };

    struct PlacedObject {
        size_t item = 0;
        Entity entity = NULL_ENTITY;            // NULL_ENTITY in a plan
        CellCoord cell;
        // R51 Move Existing: an instance that was there already moved to the cell
        bool moved = false;
    };

    struct PlaceResult {
        // R124's kinds: not_object_layer, unknown_prefab, unknown_property, unresolved_reference,
        // limit_reached, invalid_value; `field` names the item ("items[2].values.door")
        PixelProblem error;
        std::vector<PlacedObject> placed;
        std::vector<std::string> warnings;
        bool ok() const { return error.empty(); }
    };

    // every check of `place` (prefabs, layers, properties, references, limits that refuse) on the
    // scene as it is; writes nothing
    PlaceResult planPlace(Project* project, uint32_t sceneId, const PlaceRequest& request);
    // R50: the request as one undo step: each prefab instantiated under its layer at its cell by the
    // snap rule (or, past a Move Existing limit, the oldest instance of its scope moved there), then
    // the values as per-property overrides, references resolved, the chain linked. Any failure
    // undoes what it did and leaves no step
    PlaceResult place(Project* project, uint32_t sceneId, const PlaceRequest& request);
    // the same, its commands left ungrouped on the scene's history for a caller that groups them
    // with its own (MCP's edit_tilemap); on failure the caller undoes back to its mark
    PlaceResult applyPlace(Project* project, uint32_t sceneId, const PlaceRequest& request);

    // the Object Layer named `name` under `grid` (direct children); NULL_ENTITY when none. `other`
    // is set to a GameObject of that name that is no Object Layer
    Entity findObjectLayer(SceneProject* sceneProject, Entity grid, const std::string& name, Entity* other = nullptr);

}
