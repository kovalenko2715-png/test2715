// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Placing objects by hand (docs/specs/S106-level-design.md R96, R98 to R101, R112, D10): what the tile
// tools do while the Tile Palette's active layer is an Object Layer, the Objects tab, the frames of
// placed objects that draw nothing, and the Scene view's prefab drop onto a Grid. Every edit goes
// through the place operation (ObjectPlacement.h) or a scene command, one undo step per gesture.
//
// TilemapSceneTool forwards its events here (press, drag, release, right drag, hover, Esc, Alt+click,
// overlay); the tool keys, the layers list and brush memory stay TilemapTools'.

#include "ecs/Entity.h"
#include "math/Ray.h"
#include "math/Vector3.h"
#include "scenetool/SceneTool.h"
#include "tilemap/TileTypes.h"

#include "imgui.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace jasperengine::editor {
    class Project;
    class SceneRender;
    struct SceneProject;
}

namespace jasperengine::editor::tilemap {

    enum class TileTool;

    class ObjectBrush {
    public:
        static ObjectBrush& get();

        // the Tile Palette's active layer is an Object Layer: the tile tools act on objects
        static bool targetsObjects();
        // the prefab the active Object Layer places (R101: each layer keeps its own; a layer not
        // chosen on yet takes the last one chosen); "" when none
        std::filesystem::path prefab() const;
        // the Objects tab's choice (or a pick): the active layer's prefab, Paint armed
        void choosePrefab(const std::filesystem::path& prefab, bool arm);

        // ---- the Scene tool's events (TilemapSceneTool forwards them)
        // Paint: a press on an empty cell places the prefab by the snap rule and drags it, on an
        // object drags it, with Ctrl duplicates it (limits apply), with Shift erases; Eraser erases;
        // Picker picks the prefab; the other tools refuse with a status
        SceneToolPress press(uint32_t sceneId, TileTool mode, const SceneToolEvent& event);
        void drag(uint32_t sceneId, const SceneToolEvent& event);
        void release(uint32_t sceneId);
        void hover(uint32_t sceneId, const SceneToolEvent& event);
        // R98: a right drag erases the objects whose cell it crosses
        SceneToolPress rightPress(uint32_t sceneId, TileTool mode, const SceneToolEvent& event);
        // Esc, a tool switch: the gesture in progress undone; true when there was one
        bool cancel();
        bool busy() const { return gesture != Gesture::None; }
        // the placing session ends (the tool left): the next instance chains to nothing (R52)
        void endSession();
        // R99: whether an object of `layer` stands in the cell under the pointer (false when the
        // pointer misses the layer's plane)
        bool probe(uint32_t sceneId, Entity layer, const SceneToolEvent& event, bool& occupied, CellCoord& cell) const;
        // R99, the Picker: the prefab of the object of `layer` standing in `cell` becomes the brush
        bool pickAt(uint32_t sceneId, Entity layer, CellCoord cell);
        void drawOverlay(uint32_t sceneId, SceneRender& render, ImDrawList& list);
        const std::string& status() const { return statusText; }

        // ---- the Objects tab (R112), drawn by TilePaletteWindow for an Object Layer
        void drawTab(Project* project);

    private:
        enum class Gesture { None, Drag, Erase };

        Gesture gesture = Gesture::None;
        uint32_t gestureScene = 0;
        Entity gestureLayer = NULL_ENTITY;
        size_t gestureMark = 0;
        std::string gestureName;
        // a drag: the object, where it stood when the gesture began, the cell it is over now
        Entity dragged = NULL_ENTITY;
        Vector3 dragStart;
        std::filesystem::path draggedPrefab;
        CellCoord lastCell;

        // R101: the prefab each Object Layer places, and the last one chosen
        std::map<std::pair<uint32_t, Entity>, std::filesystem::path> layerPrefabs;
        std::filesystem::path lastPrefab;
        // R52: the instance the session placed last, per prefab
        std::map<std::filesystem::path, std::pair<uint32_t, Entity>> chainPrevious;

        bool hoverValid = false;
        CellCoord hoverCell;
        uint32_t hoverScene = 0;
        std::string statusText;

        // the Objects tab's list and the field being edited
        char filter[64] = "";
        std::vector<std::filesystem::path> listed;
        double listedAt = -1.0;
        bool listDirty = true;
        bool maxHeld = false;
        int heldMax = 0;

        void beginDrag(uint32_t sceneId, Entity layer, Entity object, size_t mark, std::string name);
        void beginErase(uint32_t sceneId, Entity layer, CellCoord cell);
        void eraseLine(uint32_t sceneId, CellCoord from, CellCoord to);
        void finish(uint32_t sceneId);
        void drawSettings(Project* project, const std::filesystem::path& prefab);
    };

    // the frames of placed objects that draw nothing (no sprite or mesh in their hierarchy), in their
    // prefab's placement colour, over the Scene view's image; nothing when the scene has no Object
    // Layer (R91)
    void drawObjectFrames(Project* project, SceneProject& sceneProject, const ImVec2& canvasMin, const ImVec2& engineScale);

    // R112: the Object Layer a prefab dropped in the Scene view goes under: the Tile Palette's active
    // layer when it is an Object Layer of this scene, else the first Object Layer of the selected Grid
    // (or of the Grid of the selected layer or object); NULL_ENTITY when none (a plain drop)
    Entity objectDropLayer(Project* project, SceneProject* sceneProject);
    // where the drop's instance stands, in world space, by the snap rule at the cell under the ray
    bool objectDropPosition(Project* project, SceneProject* sceneProject, Entity layer, const Ray& ray,
                            const std::filesystem::path& prefab, Vector3& world);
    // the drop: each prefab placed under `layer` at the cell under the ray, one undo step; false (the
    // status says why) when the place operation refuses
    bool objectDrop(Project* project, SceneProject* sceneProject, Entity layer, const Ray& ray, const std::vector<std::filesystem::path>& prefabs);

}
