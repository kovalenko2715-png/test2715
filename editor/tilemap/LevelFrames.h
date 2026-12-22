// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Levels in the Scene view (docs/specs/S106-level-design.md R92, R108, R116): with a Level or a
// Level World selected and no Scene tool up, each Level of its parent shows a frame in its colour
// with its name. A drag inside a frame moves the Level by the layout's rule (Free snaps to the
// Level's smallest Grid cell and to the other Levels' edges unless Ctrl is held; Grid snaps whole
// cells; Horizontal and Vertical reorder), its edges resize it, the "+" marks on its sides make a
// Level of its size beside it, a click selects what is under the pointer in it (else the Level).
// Levels at other depths are drawn dimmed and take no input; Page Up / Page Down change the depth
// shown (sceneView.levelDepthUp / Down). Each edit is one undo step (editor/tilemap/LevelEdit.h).
// A Level drawn under 48 pixels wide shows one cached thumbnail quad over its layers: at most one
// thumbnail is built per frame, rebuilt when its layers change.
//
// An overlay with its own hit-testing rather than a SceneTool: selection and gizmos stay live, and
// it yields to a Scene tool (the paint tools), whose presence hides it.

#include "ecs/Entity.h"
#include "level/LevelLayout.h"
#include "math/Vector2.h"
#include "math/Vector4.h"
#include "texture/Texture.h"

#include "imgui.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
    struct SceneProject;
}

namespace jasperengine::editor::levelframes {

    // what a point falls on: a side's "+" mark, an edge or corner handle, the inside
    enum class FramePart : uint8_t { None, Inside, North, East, South, West, NorthEast, NorthWest, SouthEast, SouthWest,
                                     PlusNorth, PlusEast, PlusSouth, PlusWest };

    // a frame on screen, y down: (x0, y0) top-left, (x1, y1) bottom-right
    struct ScreenBox {
        float x0 = 0.0f;
        float y0 = 0.0f;
        float x1 = 0.0f;
        float y1 = 0.0f;
    };

    // the "+" marks a layout offers (bits: 1 n, 2 e, 4 s, 8 w): Horizontal e and w, Vertical n and
    // s, Free and Grid all four
    uint8_t plusSides(LevelLayout layout);
    // the centre of a side's "+" mark, `offset` outside the frame
    ImVec2 plusCenter(const ScreenBox& box, FramePart plus, float offset);

    struct HitSettings {
        // how far from an edge a press still takes it, in the box's units
        float grab = 5.0f;
        float plusOffset = 14.0f;
        float plusRadius = 8.0f;
    };
    // one frame: its "+" marks (of `plusMask`) first, then corners and edges, then the inside
    FramePart hitPart(const ScreenBox& box, float x, float y, uint8_t plusMask, const HitSettings& settings);

    struct FrameHit {
        int frame = -1;
        FramePart part = FramePart::None;
    };
    // the frames in draw order (the last on top): a "+" mark or a handle of any frame wins over an
    // inside, the last drawn first; among insides, the smallest frame (a Level drawn over another)
    FrameHit hitTest(std::span<const ScreenBox> boxes, std::span<const uint8_t> plusMasks, float x, float y, const HitSettings& settings);

    // R116 Free: a moved Level's corner. Each axis snaps to the nearest edge of another Level (its
    // left or right side to their left or right sides) within `threshold`, else to a multiple of
    // the cell (none when the cell is 0)
    Vector2 snapMove(const levels::LevelBox& box, Vector2 corner, std::span<const levels::LevelBox> others, Vector2 cell, float threshold);
    // R116 resize: the edges `part` names follow `delta` (world units, y up); with `snap`, each moved
    // edge snaps as snapMove's do; a side never passes the opposite one (one cell, else one unit, at
    // least)
    levels::LevelBox resizeBox(const levels::LevelBox& start, FramePart part, Vector2 delta, std::span<const levels::LevelBox> others,
                               Vector2 cell, float threshold, bool snap);

    // the side of a "+" mark (FramePart::None for another part)
    bool plusSide(FramePart part, levels::LevelSide& side);

    // the width, in view pixels, under which a Level shows its thumbnail (R92)
    inline constexpr float THUMBNAIL_PIXELS = 48.0f;
    // a thumbnail's longest side in pixels: more than it is ever drawn at
    inline constexpr int THUMBNAIL_MAX_SIDE = 64;

    class LevelFrames {
    public:
        static LevelFrames& get();

        // the Scene view's input, before its picking and gizmos (SceneWindow's S26 block). x, y:
        // the pointer in engine canvas pixels; engineScale: engine pixels per view pixel; pressTaken:
        // something before it took this press (the measure tool, the Path Tester). True when the
        // press (or the drag it started) is the frames'
        bool input(Project* project, SceneProject& sceneProject, float x, float y, bool hovered, ImVec2 engineScale, bool pressTaken);
        // the frames, handles, marks, thumbnails and the depth shown, over the view's image
        void draw(Project* project, SceneProject& sceneProject, ImVec2 canvasMin, ImVec2 engineScale);

        // the frames were drawn in the view's last frame (Page Up / Page Down act then)
        bool showing(uint32_t sceneId) const;
        // Page Up (+1) / Page Down (-1): the depth whose Levels take input
        void stepDepth(uint32_t sceneId, int step);
        int depthShown(uint32_t sceneId) const;

        // thumbnails built so far (a test reads that one is built per frame at most)
        uint64_t thumbnailBuilds() const { return builds; }
        // a project switch: the textures go
        void clear();

    private:
        struct Frame {
            Entity level = NULL_ENTITY;
            Entity parent = NULL_ENTITY;
            std::string name;
            levels::LevelBox local;
            levels::LevelBox world;
            ScreenBox screen;     // engine canvas pixels
            Vector4 color;
            bool dimmed = false;
            bool selected = false;
            uint8_t plusMask = 0;
        };
        struct Drag {
            bool active = false;
            bool moved = false;
            Entity level = NULL_ENTITY;
            FramePart part = FramePart::None;
            float startX = 0.0f;
            float startY = 0.0f;
            Vector2 startWorld;
            float z = 0.0f;                  // the Level's plane
            levels::LevelBox startBox;       // the parent's space
            Vector2 offset;                  // world minus local of its parent
            // the plan the release applies, and what the overlay shows meanwhile
            Vector2 corner;
            Vector2 size;
            bool planned = false;
            std::vector<Entity> planLevels;
            std::vector<levels::LevelBox> planBoxes;
        };
        struct Thumbnail {
            uint64_t signature = 0;
            bool built = false;
            Texture texture;
            uint64_t usedFrame = 0;
        };
        struct View {
            int depth = 0;
            Entity depthFrom = NULL_ENTITY;   // the Level the depth was last taken from
            bool showing = false;
            std::vector<Frame> frames;
            Drag drag;
            ImVec2 engineScale = ImVec2(1.0f, 1.0f);
            // what the pointer was over at the last input
            Entity hoverLevel = NULL_ENTITY;
            FramePart hoverPart = FramePart::None;
        };

        std::map<uint32_t, View> views;
        std::map<std::pair<uint32_t, Entity>, Thumbnail> thumbnails;
        std::vector<Texture> retired;
        uint64_t frame = 0;
        uint64_t builds = 0;
        int builtFrame = -1;
        int retiredFrame = -1;
        // leveloverview::tilesetColors(), made on first use
        std::function<bool(const std::string&, int32_t, uint32_t&)> colors;

        const std::function<bool(const std::string&, int32_t, uint32_t&)>& tileColors();

        // the Levels to frame (the parents of the selected Levels, the selected Level Worlds)
        void gather(Project* project, SceneProject& sceneProject, View& view, ImVec2 engineScale);
        bool available(Project* project, SceneProject& sceneProject) const;
        bool pointerWorld(SceneProject& sceneProject, float x, float y, float z, Vector2& out) const;
        void updateDrag(Project* project, SceneProject& sceneProject, View& view, float x, float y, bool snap);
        void finishDrag(Project* project, SceneProject& sceneProject, View& view, float x, float y);
        void createBeside(Project* project, SceneProject& sceneProject, const Frame& frame, levels::LevelSide side);
        void drawThumbnails(Project* project, SceneProject& sceneProject, ImDrawList* list, ImVec2 canvasMin, ImVec2 engineScale);
    };

}
