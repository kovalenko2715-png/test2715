// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "level/LevelLayout.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <deque>

namespace jasperengine::levels {

namespace {

    bool levelSameCoordinate(float a, float b) {
        return std::fabs(a - b) <= LEVEL_EDGE_EPSILON;
    }

    // the length two ranges share (negative: the gap between them)
    float levelSharedLength(float aMin, float aMax, float bMin, float bMax) {
        return std::min(aMax, bMax) - std::max(aMin, bMin);
    }

    bool levelInteriorsMeet(const LevelBox& a, const LevelBox& b) {
        return levelSharedLength(a.x, a.right(), b.x, b.right()) > LEVEL_EDGE_EPSILON &&
               levelSharedLength(a.y, a.top(), b.y, b.top()) > LEVEL_EDGE_EPSILON;
    }

    bool levelLayoutIsLinear(LevelLayout layout) {
        return layout == LevelLayout::Horizontal || layout == LevelLayout::Vertical;
    }

    // where a centre falls along a linear layout's axis: x for Horizontal, downwards for Vertical
    float levelAxisKey(float x, float y, float width, float height, LevelLayout layout) {
        return layout == LevelLayout::Horizontal ? x + width * 0.5f : -(y + height * 0.5f);
    }

    // where a dropped Level's leading edge falls along the axis (its left, or its top): compared with
    // the others' centres, a Level resized where it stands keeps its place
    float levelLeadingKey(float x, float y, float height, LevelLayout layout) {
        return layout == LevelLayout::Horizontal ? x : -(y + height);
    }

    std::vector<Vector2> levelSizesOf(std::span<const LevelBox> boxes) {
        std::vector<Vector2> sizes;
        sizes.reserve(boxes.size());
        for (const LevelBox& box : boxes) sizes.emplace_back(box.width, box.height);
        return sizes;
    }

    // the boxes laid out by a linear rule, keeping each one's depth
    std::vector<LevelBox> levelLayLinear(std::span<const LevelBox> boxes, LevelLayout layout, float spacing) {
        const std::vector<Vector2> sizes = levelSizesOf(boxes);
        const std::vector<Vector2> corners = linearPositions(sizes, layout, spacing);
        std::vector<LevelBox> out(boxes.begin(), boxes.end());
        for (size_t i = 0; i < out.size(); i++) {
            out[i].x = corners[i].x;
            out[i].y = corners[i].y;
        }
        return out;
    }

    // the sibling index a Level whose centre falls at `key` takes among `boxes` laid out
    size_t levelInsertionIndex(std::span<const LevelBox> laidOut, float key, LevelLayout layout) {
        size_t index = 0;
        for (const LevelBox& box : laidOut) {
            if (levelAxisKey(box.x, box.y, box.width, box.height, layout) < key) index++;
        }
        return index;
    }

    LevelPlacement levelFinishPlacement(std::span<const LevelBox> boxes, const LevelBox& box, size_t index, const LayoutSettings& settings) {
        LevelPlacement placement;
        placement.index = std::min(index, boxes.size());
        placement.boxes.assign(boxes.begin(), boxes.end());
        placement.boxes.insert(placement.boxes.begin() + static_cast<std::ptrdiff_t>(placement.index), box);
        if (levelLayoutIsLinear(settings.layout)) placement.boxes = levelLayLinear(placement.boxes, settings.layout, settings.spacing);
        placement.box = placement.boxes[placement.index];
        placement.overlaps = overlapsAny(placement.boxes, placement.box, placement.index);
        return placement;
    }

    const char* levelLayoutName(LevelLayout layout) {
        switch (layout) {
            case LevelLayout::Free: return "Free";
            case LevelLayout::Grid: return "Grid";
            case LevelLayout::Horizontal: return "Horizontal";
            case LevelLayout::Vertical: return "Vertical";
        }
        return "";
    }

    constexpr float kLevelPalette[PALETTE_SIZE][3] = {
        {0.37f, 0.63f, 0.31f},   // green (the Level's default)
        {0.85f, 0.42f, 0.31f},   // brick
        {0.30f, 0.52f, 0.85f},   // blue
        {0.93f, 0.75f, 0.27f},   // yellow
        {0.62f, 0.40f, 0.80f},   // purple
        {0.30f, 0.75f, 0.75f},   // teal
        {0.90f, 0.53f, 0.70f},   // pink
        {0.55f, 0.43f, 0.30f},   // brown
        {0.60f, 0.80f, 0.35f},   // lime
        {0.95f, 0.60f, 0.25f},   // orange
        {0.45f, 0.45f, 0.70f},   // slate
        {0.65f, 0.65f, 0.65f},   // grey
    };

}

const char* sideName(LevelSide side) {
    switch (side) {
        case LevelSide::North: return "n";
        case LevelSide::East: return "e";
        case LevelSide::South: return "s";
        case LevelSide::West: return "w";
        case LevelSide::NorthEast: return "ne";
        case LevelSide::NorthWest: return "nw";
        case LevelSide::SouthEast: return "se";
        case LevelSide::SouthWest: return "sw";
        case LevelSide::Overlap: return "overlap";
        case LevelSide::Above: return "above";
        case LevelSide::Below: return "below";
    }
    return "";
}

bool sideFromName(std::string_view name, LevelSide& side) {
    for (int i = 0; i <= static_cast<int>(LevelSide::Below); i++) {
        if (name == sideName(static_cast<LevelSide>(i))) {
            side = static_cast<LevelSide>(i);
            return true;
        }
    }
    return false;
}

bool isSideOrCorner(LevelSide side) {
    return side != LevelSide::Overlap && side != LevelSide::Above && side != LevelSide::Below;
}

bool relate(const LevelBox& a, const LevelBox& b, LevelNeighbour& out) {
    out.from = 0.0f;
    out.to = 0.0f;
    if (a.depth != b.depth) {
        // R57: one depth apart and intersecting
        if (std::abs(static_cast<int64_t>(a.depth) - static_cast<int64_t>(b.depth)) != 1 || !levelInteriorsMeet(a, b)) return false;
        out.side = b.depth > a.depth ? LevelSide::Above : LevelSide::Below;
        return true;
    }
    if (levelInteriorsMeet(a, b)) {
        out.side = LevelSide::Overlap;
        return true;
    }
    const float sharedX = levelSharedLength(a.x, a.right(), b.x, b.right());
    const float sharedY = levelSharedLength(a.y, a.top(), b.y, b.top());
    const bool east = levelSameCoordinate(b.x, a.right());
    const bool west = levelSameCoordinate(b.right(), a.x);
    const bool north = levelSameCoordinate(b.y, a.top());
    const bool south = levelSameCoordinate(b.top(), a.y);
    if ((east || west) && sharedY > LEVEL_EDGE_EPSILON) {
        out.side = east ? LevelSide::East : LevelSide::West;
        out.from = std::max(a.y, b.y);
        out.to = std::min(a.top(), b.top());
        return true;
    }
    if ((north || south) && sharedX > LEVEL_EDGE_EPSILON) {
        out.side = north ? LevelSide::North : LevelSide::South;
        out.from = std::max(a.x, b.x);
        out.to = std::min(a.right(), b.right());
        return true;
    }
    if (east && north) out.side = LevelSide::NorthEast;
    else if (east && south) out.side = LevelSide::SouthEast;
    else if (west && north) out.side = LevelSide::NorthWest;
    else if (west && south) out.side = LevelSide::SouthWest;
    else return false;
    return true;
}

std::vector<LevelNeighbour> neighbours(std::span<const LevelBox> boxes, size_t index) {
    std::vector<LevelNeighbour> out;
    if (index >= boxes.size()) return out;
    for (size_t j = 0; j < boxes.size(); j++) {
        if (j == index) continue;
        LevelNeighbour neighbour;
        if (relate(boxes[index], boxes[j], neighbour)) {
            neighbour.index = j;
            out.push_back(neighbour);
        }
    }
    return out;
}

std::vector<size_t> withinSteps(std::span<const LevelBox> boxes, std::span<const size_t> starts, int steps) {
    std::vector<int> distance(boxes.size(), -1);
    std::deque<size_t> pending;
    for (size_t start : starts) {
        if (start < boxes.size() && distance[start] < 0) {
            distance[start] = 0;
            pending.push_back(start);
        }
    }
    while (!pending.empty()) {
        const size_t at = pending.front();
        pending.pop_front();
        if (distance[at] >= steps) continue;
        for (size_t j = 0; j < boxes.size(); j++) {
            if (distance[j] >= 0) continue;
            LevelNeighbour neighbour;
            if (relate(boxes[at], boxes[j], neighbour) && isSideOrCorner(neighbour.side)) {
                distance[j] = distance[at] + 1;
                pending.push_back(j);
            }
        }
    }
    std::vector<size_t> out;
    for (size_t i = 0; i < boxes.size(); i++) {
        if (distance[i] >= 0) out.push_back(i);
    }
    return out;
}

int boxAt(std::span<const LevelBox> boxes, float px, float py, std::optional<int32_t> depth) {
    int best = -1;
    int64_t bestDistance = 0;
    for (size_t i = 0; i < boxes.size(); i++) {
        if (!boxes[i].contains(px, py)) continue;
        if (depth && boxes[i].depth != *depth) continue;
        const int64_t distance = std::abs(static_cast<int64_t>(boxes[i].depth));
        if (best < 0 || distance < bestDistance) {
            best = static_cast<int>(i);
            bestDistance = distance;
        }
    }
    return best;
}

bool overlapsAny(std::span<const LevelBox> boxes, const LevelBox& box, size_t skip) {
    for (size_t i = 0; i < boxes.size(); i++) {
        if (i != skip && boxes[i].depth == box.depth && levelInteriorsMeet(boxes[i], box)) return true;
    }
    return false;
}

LevelBox snapToGrid(const LevelBox& box, Vector2 cellSize) {
    LevelBox out = box;
    if (cellSize.x > 0.0f) {
        out.x = std::round(box.x / cellSize.x) * cellSize.x;
        out.width = std::max(1.0f, std::round(box.width / cellSize.x)) * cellSize.x;
    }
    if (cellSize.y > 0.0f) {
        out.y = std::round(box.y / cellSize.y) * cellSize.y;
        out.height = std::max(1.0f, std::round(box.height / cellSize.y)) * cellSize.y;
    }
    return out;
}

std::vector<Vector2> linearPositions(std::span<const Vector2> sizes, LevelLayout layout, float spacing) {
    std::vector<Vector2> corners(sizes.size(), Vector2(0.0f, 0.0f));
    float along = 0.0f;
    for (size_t i = 0; i < sizes.size(); i++) {
        if (layout == LevelLayout::Horizontal) {
            corners[i] = Vector2(along, -sizes[i].y);
            along += sizes[i].x + spacing;
        } else if (layout == LevelLayout::Vertical) {
            corners[i] = Vector2(0.0f, -along - sizes[i].y);
            along += sizes[i].y + spacing;
        }
    }
    return corners;
}

size_t linearIndexFor(std::span<const LevelBox> boxes, size_t moved, Vector2 corner, Vector2 size, LevelLayout layout) {
    if (!levelLayoutIsLinear(layout) || moved >= boxes.size()) return moved;
    std::vector<LevelBox> others;
    others.reserve(boxes.size());
    for (size_t i = 0; i < boxes.size(); i++) {
        if (i != moved) others.push_back(boxes[i]);
    }
    // the others as the rule lays them out without it: a drop lands between two of them
    const std::vector<LevelBox> laidOut = levelLayLinear(others, layout, 0.0f);
    return levelInsertionIndex(laidOut, levelLeadingKey(corner.x, corner.y, size.y, layout), layout);
}

std::vector<LevelBox> applyLayout(std::span<const LevelBox> boxes, const LayoutSettings& settings) {
    if (levelLayoutIsLinear(settings.layout)) return levelLayLinear(boxes, settings.layout, settings.spacing);
    std::vector<LevelBox> out(boxes.begin(), boxes.end());
    if (settings.layout == LevelLayout::Grid) {
        for (LevelBox& box : out) box = snapToGrid(box, settings.cellSize);
    }
    return out;
}

LayoutChange setRect(std::span<const LevelBox> boxes, size_t index, const LevelBox& requested, const LayoutSettings& settings) {
    LayoutChange change;
    change.order.resize(boxes.size());
    for (size_t i = 0; i < boxes.size(); i++) change.order[i] = i;
    change.boxes.assign(boxes.begin(), boxes.end());
    change.index = index;
    if (index >= boxes.size()) return change;
    if (!levelLayoutIsLinear(settings.layout)) {
        change.boxes[index] = settings.layout == LevelLayout::Grid ? snapToGrid(requested, settings.cellSize) : requested;
        return change;
    }
    const size_t target = linearIndexFor(boxes, index, Vector2(requested.x, requested.y), Vector2(requested.width, requested.height), settings.layout);
    change.order.erase(change.order.begin() + static_cast<std::ptrdiff_t>(index));
    change.order.insert(change.order.begin() + static_cast<std::ptrdiff_t>(target), index);
    std::vector<LevelBox> ordered;
    ordered.reserve(boxes.size());
    for (size_t old : change.order) ordered.push_back(old == index ? requested : boxes[old]);
    change.boxes = levelLayLinear(ordered, settings.layout, settings.spacing);
    change.index = target;
    return change;
}

LevelPlacement placeAt(std::span<const LevelBox> boxes, Vector2 size, Vector2 corner, int32_t depth, const LayoutSettings& settings) {
    LevelBox box{corner.x, corner.y, size.x, size.y, depth};
    if (settings.layout == LevelLayout::Grid) box = snapToGrid(box, settings.cellSize);
    size_t index = boxes.size();
    if (levelLayoutIsLinear(settings.layout)) {
        const std::vector<LevelBox> laidOut = levelLayLinear(boxes, settings.layout, 0.0f);
        index = levelInsertionIndex(laidOut, levelLeadingKey(corner.x, corner.y, size.y, settings.layout), settings.layout);
    }
    return levelFinishPlacement(boxes, box, index, settings);
}

bool placeBeside(std::span<const LevelBox> boxes, Vector2 size, size_t beside, LevelSide side, const LayoutSettings& settings,
                         LevelPlacement& out, std::string& error) {
    if (beside >= boxes.size()) {
        error = "no such Level to place beside";
        return false;
    }
    const LevelBox& b = boxes[beside];
    if (settings.layout == LevelLayout::Horizontal || settings.layout == LevelLayout::Vertical) {
        const bool horizontal = settings.layout == LevelLayout::Horizontal;
        const LevelSide after = horizontal ? LevelSide::East : LevelSide::South;
        const LevelSide before = horizontal ? LevelSide::West : LevelSide::North;
        if (side != after && side != before) {
            error = std::string("a ") + levelLayoutName(settings.layout) + " Level World places its Levels " +
                    (horizontal ? "east or west of each other: use side e or w" : "north or south of each other: use side n or s");
            return false;
        }
        LevelBox box{0.0f, 0.0f, size.x, size.y, b.depth};
        out = levelFinishPlacement(boxes, box, side == after ? beside + 1 : beside, settings);
        return true;
    }
    LevelBox box{b.x, b.y, size.x, size.y, b.depth};
    switch (side) {
        case LevelSide::North: box.y = b.top(); break;
        case LevelSide::South: box.y = b.y - size.y; break;
        case LevelSide::East: box.x = b.right(); break;
        case LevelSide::West: box.x = b.x - size.x; break;
        case LevelSide::NorthEast: box.x = b.right(); box.y = b.top(); break;
        case LevelSide::NorthWest: box.x = b.x - size.x; box.y = b.top(); break;
        case LevelSide::SouthEast: box.x = b.right(); box.y = b.y - size.y; break;
        case LevelSide::SouthWest: box.x = b.x - size.x; box.y = b.y - size.y; break;
        case LevelSide::Above: box.depth = b.depth + 1; break;
        case LevelSide::Below: box.depth = b.depth - 1; break;
        case LevelSide::Overlap:
            error = "a new Level goes on a side (n, e, s, w), a corner (ne, nw, se, sw), above or below another, not over it";
            return false;
    }
    if (settings.layout == LevelLayout::Grid) box = snapToGrid(box, settings.cellSize);
    out = levelFinishPlacement(boxes, box, boxes.size(), settings);
    return true;
}

Vector4 paletteColor(size_t index) {
    const float* c = kLevelPalette[index % PALETTE_SIZE];
    return Vector4(c[0], c[1], c[2], 1.0f);
}

Vector4 leastUsedColor(std::span<const Vector4> used) {
    size_t counts[PALETTE_SIZE] = {};
    // one 8-bit step: a colour that went through "#rrggbb" (a Tile Rules value's) still counts
    constexpr float tolerance = 1.0f / 255.0f;
    for (const Vector4& color : used) {
        for (size_t i = 0; i < PALETTE_SIZE; i++) {
            const float* c = kLevelPalette[i];
            if (std::fabs(color.x - c[0]) <= tolerance && std::fabs(color.y - c[1]) <= tolerance && std::fabs(color.z - c[2]) <= tolerance) {
                counts[i]++;
                break;
            }
        }
    }
    size_t best = 0;
    for (size_t i = 1; i < PALETTE_SIZE; i++) {
        if (counts[i] < counts[best]) best = i;
    }
    return paletteColor(best);
}

}
