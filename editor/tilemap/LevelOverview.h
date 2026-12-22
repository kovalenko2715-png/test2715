// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// What a Level World holds, read for people and agents (docs/specs/S106-level-design.md R57, R63,
// R92, R116, R121): each Level's rectangle, depth, neighbours with their spans and its content
// counts (the overview get_tilemap answers with), a Level's layers drawn small on the CPU (the
// Scene view's thumbnail of a Level drawn under 48 pixels wide, and the overview's image), and
// Ctrl+D on Levels (a copy placed by the Level World's layout rule, never on top of its source).
// Reads the scene; only duplicateLevels writes, through one undo step.

#include "ecs/Entity.h"
#include "level/LevelLayout.h"
#include "level/LevelQueries.h"
#include "math/Vector2.h"
#include "math/Vector3.h"
#include "math/Vector4.h"
#include "pixelart/PixelImage.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace jasperengine {
    class Scene;
}

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::leveloverview {

    // what a Level holds below it: Grids, Tilemap Layers, and the objects placed under its Object
    // Layers (their direct children)
    struct LevelContent {
        size_t grids = 0;
        size_t layers = 0;
        size_t objects = 0;
    };
    LevelContent contentOf(Scene* scene, Entity level);
    // the smallest cell size, in world units, among the Level's Grids ((0, 0) without one): the
    // step a Free Level snaps to (R116) and its thumbnail's pixel
    Vector2 smallestCell(Scene* scene, Entity level);

    struct LevelSummary {
        Entity entity = NULL_ENTITY;
        std::string name;
        // in the parent's space (the Level World's, else the scene's): what add_level, move_level
        // and resize_level take
        levels::LevelBox box;
        // its sibling index among the Levels of its parent
        size_t index = 0;
        Vector4 color;
        // R57: among the Levels of its Level World (none for a Level alone), in sibling order
        std::vector<levels::LevelNeighbourOf> neighbours;
        LevelContent content;
    };

    struct Overview {
        // the Level World (NULL_ENTITY: the Level stands alone)
        Entity world = NULL_ENTITY;
        levels::LayoutSettings layout;
        // the parent's world position: a box's world rectangle is origin + box (no rotation or scale)
        Vector3 origin;
        std::vector<LevelSummary> levels;
    };
    // a Level World: its Levels in sibling order; a Level: that Level alone (its neighbours and
    // the layout still those of its Level World). Empty for any other GameObject.
    Overview overviewOf(Scene* scene, Entity worldOrLevel);

    // a tile's colour (RGBA8, straight alpha) for the small pictures; false: nothing drawn there
    using TileColor = std::function<bool(const std::string& tilesetPath, int32_t tile, uint32_t& rgba)>;
    // the mean colour of each tile's pixels, read from its tileset's pages once per tileset
    // generation and kept (main thread)
    TileColor tilesetColors();

    // the Level's Tilemap Layers, bottom first (Sorting Layer, then Order in Layer, then Hierarchy
    // order), sampled at each pixel centre of `width` x `height` pixels covering the Level's
    // rectangle (y up, row 0 the top) and drawn alpha over into `image` at (x, y). Reads world
    // transforms, so they must be current.
    void drawLevel(Scene* scene, Entity level, pixelart::PixelImage& image, int x, int y, int width, int height, const TileColor& color);

    // one pixel per cell of the smallest Grid in the Level, at most `maxSide` pixels a side
    // (aspect kept); one pixel per world unit when it has no Grid
    void thumbnailSize(Scene* scene, Entity level, int maxSide, int& width, int& height);

    // R121's image: the Levels' rectangles at one pixel per cell of the smallest Grid among them
    // (scaled down so the longest side is at most `maxSide`), each filled with its colour at a
    // quarter alpha, its layers over it and a one-pixel border in its colour; the same scene gives
    // the same bytes. `pixelsPerUnit` returns the scale used.
    pixelart::PixelImage overviewImage(Scene* scene, const Overview& overview, const TileColor& color, int maxSide, double& pixelsPerUnit);

    // what makes a thumbnail stale: the Level's size, its layers (which, their cells' revisions,
    // tilesets and tints, their order) and the Grids' cell sizes and places in it
    uint64_t contentSignature(Scene* scene, Entity level);

    // R116 Ctrl+D: copies of the Levels (DuplicateEntityCmd) placed by their Level World's rule:
    // a linear layout puts each copy right after its source and lays the Levels out again; Free and
    // Grid put it east of its source, else south, west or north, else further east, where it
    // overlaps no Level of its depth. Each copy takes the least used colour (R108). One undo step ("Duplicate Level"); the copies are selected.
    // False (nothing written) unless every entity given is a Level.
    bool duplicateLevels(Project* project, uint32_t sceneId, const std::vector<Entity>& levels, std::vector<Entity>* copies = nullptr);

}
