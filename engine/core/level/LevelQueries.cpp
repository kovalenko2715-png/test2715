// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "level/LevelQueries.h"

#include "Scene.h"
#include "component/GridComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "component/Transform.h"
#include "subsystem/TransformPropagation.h"
#include "math/Matrix4.h"
#include "tilemap/TileGridLayout.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace jasperengine::levels {

namespace {

    // past this many candidate cells a non-rectangle Grid answers with the cells under the corners
    constexpr int64_t kLevelCellScanLimit = 4 * 1024 * 1024;

    LevelBox levelBoxAt(const LevelComponent& level, float x, float y) {
        return LevelBox{x, y, level.size.x, level.size.y, level.depth};
    }

    // the Level's rectangle in the Grid's plane coordinates (u, v), as the box around its corners
    bool levelPlaneBounds(Scene* scene, Entity level, Entity grid, TileGridSpec& spec, double& uMin, double& vMin, double& uMax, double& vMax) {
        const GridComponent* gridComponent = scene->findComponent<GridComponent>(grid);
        const Transform* gridTransform = scene->findComponent<Transform>(grid);
        const Transform* levelTransform = scene->findComponent<Transform>(level);
        if (!gridComponent || !gridTransform || !levelTransform || !scene->findComponent<LevelComponent>(level)) return false;
        spec = gridSpecOf(*gridComponent);
        const LevelBox box = worldBox(scene, level);
        const Matrix4 toGrid = gridTransform->modelMatrix.inverse();
        const float z = levelTransform->worldPosition.z;
        uMin = vMin = std::numeric_limits<double>::infinity();
        uMax = vMax = -std::numeric_limits<double>::infinity();
        const float xs[2] = {box.x, box.right()};
        const float ys[2] = {box.y, box.top()};
        for (float x : xs) {
            for (float y : ys) {
                const Vector3 local = toGrid * Vector3(x, y, z);
                const float xyz[3] = {local.x, local.y, local.z};
                const TilePoint p = tilegrid::localToPlane(spec, xyz);
                uMin = std::min(uMin, p.x);
                uMax = std::max(uMax, p.x);
                vMin = std::min(vMin, p.y);
                vMax = std::max(vMax, p.y);
            }
        }
        return true;
    }

    // half-open, as LevelBox::contains: a centre on the right or top edge is outside
    bool levelPlaneContains(double uMin, double vMin, double uMax, double vMax, TilePoint p) {
        return p.x >= uMin && p.x < uMax && p.y >= vMin && p.y < vMax;
    }

    // the first and last cell index whose centre (index * pitch + half) lies in [low, high)
    void levelRectangleRange(double low, double high, double pitch, double half, int64_t& first, int64_t& last) {
        first = static_cast<int64_t>(std::ceil((low - half) / pitch));
        last = static_cast<int64_t>(std::ceil((high - half) / pitch)) - 1;
    }

    int32_t levelClampCell(int64_t value) {
        return static_cast<int32_t>(std::clamp<int64_t>(value, INT32_MIN, INT32_MAX));
    }

}

Entity worldOf(Scene* scene, Entity level) {
    const Transform* transform = scene ? scene->findComponent<Transform>(level) : nullptr;
    if (!transform || transform->parent == NULL_ENTITY) return NULL_ENTITY;
    return scene->findComponent<LevelWorldComponent>(transform->parent) ? transform->parent : NULL_ENTITY;
}

std::vector<Entity> levelsOf(Scene* scene, Entity world) {
    std::vector<std::pair<size_t, Entity>> found;
    if (!scene) return {};
    auto levels = scene->getComponentArray<LevelComponent>();
    auto transforms = scene->getComponentArray<Transform>();
    for (size_t i = 0; i < levels->size(); i++) {
        const Entity entity = levels->getEntity(i);
        const Transform* transform = scene->findComponent<Transform>(entity);
        if (transform && transform->parent == world) found.emplace_back(transforms->getIndex(entity), entity);
    }
    // the Transform array keeps the hierarchy order: siblings in it are in sibling order
    std::sort(found.begin(), found.end());
    std::vector<Entity> out;
    out.reserve(found.size());
    for (const auto& item : found) out.push_back(item.second);
    return out;
}

Entity levelOf(Scene* scene, Entity entity) {
    for (int guard = 0; scene && entity != NULL_ENTITY && guard < 4096; guard++) {
        if (scene->findComponent<LevelComponent>(entity)) return entity;
        const Transform* transform = scene->findComponent<Transform>(entity);
        if (!transform) break;
        entity = transform->parent;
    }
    return NULL_ENTITY;
}

LevelBox localBox(Scene* scene, Entity level) {
    const LevelComponent* component = scene ? scene->findComponent<LevelComponent>(level) : nullptr;
    const Transform* transform = scene ? scene->findComponent<Transform>(level) : nullptr;
    if (!component) return LevelBox{};
    return levelBoxAt(*component, transform ? transform->position.x : 0.0f, transform ? transform->position.y : 0.0f);
}

LevelBox worldBox(Scene* scene, Entity level) {
    const LevelComponent* component = scene ? scene->findComponent<LevelComponent>(level) : nullptr;
    const Transform* transform = scene ? scene->findComponent<Transform>(level) : nullptr;
    if (!component) return LevelBox{};
    return levelBoxAt(*component, transform ? transform->worldPosition.x : 0.0f, transform ? transform->worldPosition.y : 0.0f);
}

std::vector<LevelBox> localBoxes(Scene* scene, const std::vector<Entity>& levels) {
    std::vector<LevelBox> out;
    out.reserve(levels.size());
    for (Entity level : levels) out.push_back(localBox(scene, level));
    return out;
}

std::vector<LevelBox> worldBoxes(Scene* scene, const std::vector<Entity>& levels) {
    std::vector<LevelBox> out;
    out.reserve(levels.size());
    for (Entity level : levels) out.push_back(worldBox(scene, level));
    return out;
}

LayoutSettings layoutOf(Scene* scene, Entity world) {
    LayoutSettings settings;
    if (const LevelWorldComponent* component = scene ? scene->findComponent<LevelWorldComponent>(world) : nullptr) {
        settings.layout = component->layout;
        settings.cellSize = component->cellSize;
        settings.spacing = component->spacing;
    }
    return settings;
}

Entity levelAt(Scene* scene, Entity world, const Vector3& point, std::optional<int32_t> depth) {
    const std::vector<Entity> levels = levelsOf(scene, world);
    const std::vector<LevelBox> boxes = worldBoxes(scene, levels);
    const int index = boxAt(boxes, point.x, point.y, depth);
    return index < 0 ? NULL_ENTITY : levels[static_cast<size_t>(index)];
}

Entity levelAtInScene(Scene* scene, const Vector3& point, std::optional<int32_t> depth) {
    if (!scene) return NULL_ENTITY;
    auto levels = scene->getComponentArray<LevelComponent>();
    std::vector<Entity> entities;
    entities.reserve(levels->size());
    for (size_t i = 0; i < levels->size(); i++) entities.push_back(levels->getEntity(i));
    const std::vector<LevelBox> boxes = worldBoxes(scene, entities);
    const int index = boxAt(boxes, point.x, point.y, depth);
    return index < 0 ? NULL_ENTITY : entities[static_cast<size_t>(index)];
}

std::vector<LevelNeighbourOf> neighboursOf(Scene* scene, Entity level) {
    std::vector<LevelNeighbourOf> out;
    const Entity world = worldOf(scene, level);
    if (world == NULL_ENTITY) return out;
    const std::vector<Entity> levels = levelsOf(scene, world);
    const auto it = std::find(levels.begin(), levels.end(), level);
    if (it == levels.end()) return out;
    const std::vector<LevelBox> boxes = localBoxes(scene, levels);
    for (const LevelNeighbour& neighbour : neighbours(boxes, static_cast<size_t>(it - levels.begin()))) {
        out.push_back(LevelNeighbourOf{levels[neighbour.index], neighbour.side, neighbour.from, neighbour.to});
    }
    return out;
}

CellRect cellRect(Scene* scene, Entity level, Entity grid) {
    CellRect out;
    TileGridSpec spec;
    double uMin, vMin, uMax, vMax;
    if (!scene || !levelPlaneBounds(scene, level, grid, spec, uMin, vMin, uMax, vMax)) return out;
    if (spec.layout == TileGridLayout::Rectangle) {
        const double pitchX = tilegrid::pitchX(spec), pitchY = tilegrid::pitchY(spec);
        if (pitchX <= 0.0 || pitchY <= 0.0) return out;
        int64_t x0, x1, y0, y1;
        levelRectangleRange(uMin, uMax, pitchX, spec.cellWidth * 0.5, x0, x1);
        levelRectangleRange(vMin, vMax, pitchY, spec.cellHeight * 0.5, y0, y1);
        if (x1 < x0 || y1 < y0) return out;
        return CellRect{levelClampCell(x0), levelClampCell(y0), levelClampCell(x1), levelClampCell(y1)};
    }
    // other layouts: the cells under the corners, two more around, each centre tested
    int64_t minX = INT64_MAX, minY = INT64_MAX, maxX = INT64_MIN, maxY = INT64_MIN;
    const double us[2] = {uMin, uMax};
    const double vs[2] = {vMin, vMax};
    for (double u : us) {
        for (double v : vs) {
            const CellCoord c = tilegrid::localToCell(spec, TilePoint{u, v});
            minX = std::min<int64_t>(minX, c.x);
            maxX = std::max<int64_t>(maxX, c.x);
            minY = std::min<int64_t>(minY, c.y);
            maxY = std::max<int64_t>(maxY, c.y);
        }
    }
    minX -= 2; minY -= 2; maxX += 2; maxY += 2;
    if ((maxX - minX + 1) * (maxY - minY + 1) > kLevelCellScanLimit) {
        return CellRect{levelClampCell(minX + 2), levelClampCell(minY + 2), levelClampCell(maxX - 2), levelClampCell(maxY - 2)};
    }
    for (int64_t y = minY; y <= maxY; y++) {
        for (int64_t x = minX; x <= maxX; x++) {
            const CellCoord cell{levelClampCell(x), levelClampCell(y)};
            if (!levelPlaneContains(uMin, vMin, uMax, vMax, tilegrid::cellCenter(spec, cell))) continue;
            if (out.isEmpty()) {
                out = CellRect{cell.x, cell.y, cell.x, cell.y};
            } else {
                out.minX = std::min(out.minX, cell.x);
                out.minY = std::min(out.minY, cell.y);
                out.maxX = std::max(out.maxX, cell.x);
                out.maxY = std::max(out.maxY, cell.y);
            }
        }
    }
    return out;
}

bool cellInside(Scene* scene, Entity level, Entity grid, CellCoord cell) {
    TileGridSpec spec;
    double uMin, vMin, uMax, vMax;
    if (!scene || !levelPlaneBounds(scene, level, grid, spec, uMin, vMin, uMax, vMax)) return false;
    return levelPlaneContains(uMin, vMin, uMax, vMax, tilegrid::cellCenter(spec, cell));
}

std::vector<Entity> focusesOf(Scene* scene, const LevelWorldComponent& world) {
    std::vector<Entity> out;
    if (!scene) return out;
    auto add = [&](Entity focus) {
        if (focus == NULL_ENTITY || !scene->isEntityCreated(focus) || !scene->findComponent<Transform>(focus)) return;
        if (std::find(world.removedFocus.begin(), world.removedFocus.end(), focus) != world.removedFocus.end()) return;
        if (std::find(out.begin(), out.end(), focus) == out.end()) out.push_back(focus);
    };
    for (Entity focus : world.focus) add(focus);
    for (Entity focus : world.addedFocus) add(focus);
    if (out.empty() && world.focus.empty() && world.addedFocus.empty()) add(scene->getCamera());
    return out;
}

Entity focusLevel(Scene* scene, Entity world, const std::vector<Entity>& levels, Entity focus, Entity previous) {
    if (!scene || levels.empty()) return NULL_ENTITY;
    // a descendant of one of the World's Levels belongs to it, wherever it stands
    Entity at = focus;
    for (int guard = 0; at != NULL_ENTITY && guard < 4096; guard++) {
        const Transform* transform = scene->findComponent<Transform>(at);
        if (!transform) break;
        if (transform->parent == world && scene->findComponent<LevelComponent>(at)) return at;
        at = transform->parent;
    }
    const Transform* transform = scene->findComponent<Transform>(focus);
    if (!transform) return NULL_ENTITY;
    const float px = transform->worldPosition.x, py = transform->worldPosition.y;
    std::optional<int32_t> depth;
    if (previous != NULL_ENTITY && scene->isEntityCreated(previous) && scene->findComponent<LevelComponent>(previous)) {
        const LevelBox box = worldBox(scene, previous);
        if (box.contains(px, py) && std::find(levels.begin(), levels.end(), previous) != levels.end()) return previous;
        depth = box.depth;
    }
    const std::vector<LevelBox> boxes = worldBoxes(scene, levels);
    int index = depth ? boxAt(boxes, px, py, depth) : -1;
    if (index < 0) index = boxAt(boxes, px, py);
    return index < 0 ? NULL_ENTITY : levels[static_cast<size_t>(index)];
}

Vector4 newLevelColor(Scene* scene) {
    std::vector<Vector4> used;
    if (scene) {
        auto levels = scene->getComponentArray<LevelComponent>();
        used.reserve(levels->size());
        for (size_t i = 0; i < levels->size(); i++) used.push_back(levels->getComponentFromIndex(i).color);
    }
    return leastUsedColor(used);
}

bool hasTransform(Scene* scene, Entity entity) {
    return scene && scene->findComponent<Transform>(entity) != nullptr;
}

Entity parentOf(Scene* scene, Entity entity) {
    const Transform* transform = scene ? scene->findComponent<Transform>(entity) : nullptr;
    return transform ? transform->parent : NULL_ENTITY;
}

Vector3 localPositionOf(Scene* scene, Entity entity) {
    const Transform* transform = scene ? scene->findComponent<Transform>(entity) : nullptr;
    return transform ? transform->position : Vector3(0.0f, 0.0f, 0.0f);
}

Vector3 worldPositionOf(Scene* scene, Entity entity) {
    const Transform* transform = scene ? scene->findComponent<Transform>(entity) : nullptr;
    return transform ? transform->worldPosition : Vector3(0.0f, 0.0f, 0.0f);
}

Matrix4 worldMatrixOf(Scene* scene, Entity entity) {
    const Transform* transform = scene ? scene->findComponent<Transform>(entity) : nullptr;
    return transform ? transform->modelMatrix : Matrix4();
}

Vector3 localPositionOf(EntityRegistry* registry, Entity entity) {
    const Transform* transform = registry ? registry->findComponent<Transform>(entity) : nullptr;
    return transform ? transform->position : Vector3(0.0f, 0.0f, 0.0f);
}

void setLocalPosition(Scene* scene, Entity entity, const Vector3& position) {
    Transform* transform = scene ? scene->findComponent<Transform>(entity) : nullptr;
    if (!transform || transform->position == position) return;
    transform->position = position;
    transform->needUpdate = true;
}

void updateWorldValues(Scene* scene) {
    if (scene) updateWorldTransforms(*scene);
}

std::vector<Entity> descendantsOf(Scene* scene, Entity entity) {
    std::vector<Entity> out;
    if (!hasTransform(scene, entity)) return out;
    auto transforms = scene->getComponentArray<Transform>();
    // the Transform array holds a branch contiguously, parents first
    const size_t first = transforms->getIndex(entity);
    const size_t last = scene->findBranchLastIndex(entity);
    for (size_t i = first + 1; i <= last && i < transforms->size(); i++) out.push_back(transforms->getEntity(i));
    return out;
}

}
