// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef LEVEL_LAYOUT_H
#define LEVEL_LAYOUT_H

// The geometry of Levels and Level Worlds (docs/specs/S106-level-design.md R56-R59, R63, R65,
// R108): neighbours, the layout rules, where a new Level goes, and the colour a new Level takes.
// Pure: rectangles in, rectangles out, in the order the Levels are siblings. The scene-side
// queries that feed it are level/LevelQueries.h; the editor's undoable edits that apply it are
// editor/tilemap/LevelEdit.h.
//
// A rectangle runs from its bottom-left corner (x, y), y up, `width` right and `height` up. Two
// coordinates closer than LEVEL_EDGE_EPSILON are the same edge.

#include "Export.h"
#include "level/LevelTypes.h"
#include "math/Vector2.h"
#include "math/Vector4.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine::levels {

    inline constexpr float LEVEL_EDGE_EPSILON = 1e-3f;

    struct JASPERENGINE_API LevelBox{
        float x = 0.0f;
        float y = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
        int32_t depth = 0;

        float right() const { return x + width; }
        float top() const { return y + height; }
        // half-open: the left and bottom edges are inside, the right and top ones are not
        bool contains(float px, float py) const { return px >= x && px < right() && py >= y && py < top(); }
        bool operator==(const LevelBox& o) const { return x == o.x && y == o.y && width == o.width && height == o.height && depth == o.depth; }
        bool operator!=(const LevelBox& o) const { return !(*this == o); }
    };

    // where a neighbour is, seen from a Level (R57): a side (a shared edge of positive length), a
    // corner (they touch at one point), overlapping interiors at the same depth, or intersecting
    // one depth up (above) or down (below)
    enum class LevelSide : uint8_t { North, East, South, West, NorthEast, NorthWest, SouthEast, SouthWest, Overlap, Above, Below };

    // "n", "e", "s", "w", "ne", "nw", "se", "sw", "overlap", "above", "below"
    JASPERENGINE_API const char* sideName(LevelSide side);
    // false for any other name
    JASPERENGINE_API bool sideFromName(std::string_view name, LevelSide& side);
    // a side or a corner: what R60's neighbour steps walk through
    JASPERENGINE_API bool isSideOrCorner(LevelSide side);

    struct JASPERENGINE_API LevelNeighbour{
        size_t index = 0;
        LevelSide side = LevelSide::North;
        // a side: the shared span along the edge (x for n and s, y for e and w), world units;
        // 0 and 0 for the other kinds
        float from = 0.0f;
        float to = 0.0f;
    };

    // how `b` lies relative to `a` (R57); false when it is no neighbour of `a`
    JASPERENGINE_API bool relate(const LevelBox& a, const LevelBox& b, LevelNeighbour& out);
    // every neighbour of boxes[index], in index order
    JASPERENGINE_API std::vector<LevelNeighbour> neighbours(std::span<const LevelBox> boxes, size_t index);
    // R60: the starts and the boxes within `steps` side or corner steps of them at the same depth,
    // ascending and without repeats
    JASPERENGINE_API std::vector<size_t> withinSteps(std::span<const LevelBox> boxes, std::span<const size_t> starts, int steps);
    // R63: the box holding the point (at `depth` when given; otherwise the depth nearest 0, then the
    // first in sibling order); -1 when none does
    JASPERENGINE_API int boxAt(std::span<const LevelBox> boxes, float px, float py, std::optional<int32_t> depth = std::nullopt);
    // a box at the same depth whose interior meets `box`'s (skip: an index not to test, or SIZE_MAX)
    JASPERENGINE_API bool overlapsAny(std::span<const LevelBox> boxes, const LevelBox& box, size_t skip = SIZE_MAX);

    struct JASPERENGINE_API LayoutSettings{
        LevelLayout layout = LevelLayout::Free;
        Vector2 cellSize = Vector2(320.0f, 180.0f);
        float spacing = 0.0f;
    };

    // R56 Grid: the position rounded to the nearest multiple of the cell size, the size too (one
    // cell at least); an axis whose cell size is not positive is left as it is
    JASPERENGINE_API LevelBox snapToGrid(const LevelBox& box, Vector2 cellSize);
    // R56 Horizontal and Vertical: the bottom-left corners of Levels of these sizes in sibling
    // order. Horizontal: left to right from x = 0, tops on y = 0; Vertical: top to bottom from
    // y = 0, left edges on x = 0 (LDtk's linear worlds after the importer's y flip, R69). Free and
    // Grid: no rule, every corner is (0, 0).
    JASPERENGINE_API std::vector<Vector2> linearPositions(std::span<const Vector2> sizes, LevelLayout layout, float spacing);
    // R56 "moving one reorders them": the sibling index boxes[moved] takes when it is moved so its
    // corner is `corner`: past every other Level whose centre comes before its leading edge along the
    // axis (its left for Horizontal, its top going down for Vertical), so a Level resized where it stands
    // keeps its place. Free and Grid keep `moved`.
    JASPERENGINE_API size_t linearIndexFor(std::span<const LevelBox> boxes, size_t moved, Vector2 corner, Vector2 size, LevelLayout layout);
    // every box placed by the layout rule, in sibling order (Grid snaps, the linear layouts lay the
    // Levels out; Free changes nothing)
    JASPERENGINE_API std::vector<LevelBox> applyLayout(std::span<const LevelBox> boxes, const LayoutSettings& settings);

    // R56, R59: a Level's rectangle set to `requested` by the layout rule. Only rectangles change:
    // what a Level holds is never touched (R59).
    struct JASPERENGINE_API LayoutChange{
        // the sibling order after the change: order[k] is the old index of the k-th Level
        std::vector<size_t> order;
        // every box after the change, in the new sibling order
        std::vector<LevelBox> boxes;
        // the changed Level's new sibling index
        size_t index = 0;
    };
    JASPERENGINE_API LayoutChange setRect(std::span<const LevelBox> boxes, size_t index, const LevelBox& requested, const LayoutSettings& settings);

    // R65: where a new Level goes
    struct JASPERENGINE_API LevelPlacement{
        LevelBox box;
        // its sibling index among the Levels (the existing ones keep their order around it)
        size_t index = 0;
        // every box after the creation, the new one at `index`, in sibling order
        std::vector<LevelBox> boxes;
        // its interior meets another Level's at its depth (R124's level_overlap)
        bool overlaps = false;
    };
    // a Level of `size` with its corner at `corner` (Free: as given; Grid: snapped; the linear
    // layouts: at the sibling place `corner` falls in, laid out by the rule)
    JASPERENGINE_API LevelPlacement placeAt(std::span<const LevelBox> boxes, Vector2 size, Vector2 corner, int32_t depth, const LayoutSettings& settings);
    // a Level of `size` beside boxes[beside] on `side`: Free and Grid take any side or corner, and
    // above / below (the same corner one depth up or down); Horizontal takes e and w (after or
    // before it), Vertical s and n. False with the reason for a side the layout does not take.
    JASPERENGINE_API bool placeBeside(std::span<const LevelBox> boxes, Vector2 size, size_t beside, LevelSide side, const LayoutSettings& settings,
                                      LevelPlacement& out, std::string& error);

    // R108: the fixed palette a new Level (or a new value of a Tile Rules asset) takes its colour from
    inline constexpr size_t PALETTE_SIZE = 12;
    JASPERENGINE_API Vector4 paletteColor(size_t index);
    // the palette colour fewest of `used` have (within one 8-bit step per channel), the first on a tie
    JASPERENGINE_API Vector4 leastUsedColor(std::span<const Vector4> used);

}

#endif //LEVEL_LAYOUT_H
