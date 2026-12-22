// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/LevelOverview.h"

#include "Project.h"
#include "command/CommandHandle.h"
#include "command/type/DuplicateEntityCmd.h"
#include "command/type/MoveEntityOrderCmd.h"
#include "command/type/PropertyCmd.h"
#include "component/GridComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "component/ObjectLayerComponent.h"
#include "component/TilemapLayerComponent.h"
#include "math/Matrix4.h"
#include "registry/SortingLayers.h"
#include "tilemap/TileGridLayout.h"
#include "tilemap/TilemapMeshAccess.h"
#include "tilemap/TilesetEdit.h"
#include "tilemap/TilesetPool.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>

using namespace jasperengine;

namespace {

    using LevelImage = editor::pixelart::PixelImage;

    std::vector<Entity> levelOverviewDescendants(Scene* scene, Entity entity) {
        return levels::descendantsOf(scene, entity);
    }

    // the Grid a layer draws on: itself or the nearest one above it, stopping at the Level
    Entity levelOverviewGridOf(Scene* scene, Entity entity, Entity level) {
        for (int guard = 0; entity != NULL_ENTITY && guard < 4096; guard++) {
            if (scene->findComponent<GridComponent>(entity)) return entity;
            if (entity == level || !levels::hasTransform(scene, entity)) break;
            entity = levels::parentOf(scene, entity);
        }
        return NULL_ENTITY;
    }

    struct LevelOverviewLayer {
        Entity entity = NULL_ENTITY;
        Entity grid = NULL_ENTITY;
        size_t sortingRank = 0;
        int32_t order = 0;
        size_t hierarchy = 0;
    };

    size_t levelOverviewSortingRank(int32_t layerId) {
        const std::vector<SortingLayerInfo>& layers = SortingLayers::getLayers();
        for (size_t i = 0; i < layers.size(); i++) {
            if (layers[i].id == layerId) return i;
        }
        return layers.size();
    }

    // the Level's Tilemap Layers with a Grid, bottom first
    std::vector<LevelOverviewLayer> levelOverviewLayers(Scene* scene, Entity level) {
        std::vector<LevelOverviewLayer> layers;
        const std::vector<Entity> below = levelOverviewDescendants(scene, level);
        for (size_t i = 0; i < below.size(); i++) {
            const TilemapLayerComponent* layer = scene->findComponent<TilemapLayerComponent>(below[i]);
            if (!layer || !layer->enabled) continue;
            const Entity grid = levelOverviewGridOf(scene, below[i], level);
            if (grid == NULL_ENTITY) continue;
            layers.push_back({below[i], grid, levelOverviewSortingRank(tilemapmesh::sortingLayer(scene, below[i])),
                              tilemapmesh::sortingOrder(scene, below[i]), i});
        }
        std::stable_sort(layers.begin(), layers.end(), [](const LevelOverviewLayer& a, const LevelOverviewLayer& b) {
            if (a.sortingRank != b.sortingRank) return a.sortingRank < b.sortingRank;
            if (a.order != b.order) return a.order < b.order;
            return a.hierarchy < b.hierarchy;
        });
        return layers;
    }

    uint8_t levelOverviewChannel(float value) {
        return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(value * 255.0f)), 0, 255));
    }

    // straight-alpha "over" in integers (the same inputs give the same bytes everywhere)
    void levelOverviewBlend(LevelImage& image, int x, int y, uint32_t rgba) {
        const uint32_t sa = rgba >> 24;
        if (sa == 0) return;
        const editor::pixelart::PixelRgba dst = image.at(x, y);
        const uint32_t sr = rgba & 255u, sg = (rgba >> 8) & 255u, sb = (rgba >> 16) & 255u;
        const uint32_t da = dst[3];
        const uint32_t outA = sa + da * (255u - sa) / 255u;
        if (outA == 0) return;
        const auto mix = [&](uint32_t s, uint32_t d) {
            return static_cast<uint8_t>((s * sa * 255u + d * da * (255u - sa)) / (outA * 255u));
        };
        image.set(x, y, {mix(sr, dst[0]), mix(sg, dst[1]), mix(sb, dst[2]), static_cast<uint8_t>(outA)});
    }

    uint32_t levelOverviewPack(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        return static_cast<uint32_t>(r) | (static_cast<uint32_t>(g) << 8) | (static_cast<uint32_t>(b) << 16) | (static_cast<uint32_t>(a) << 24);
    }

    uint64_t levelOverviewMix(uint64_t hash, uint64_t value) {
        hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
        return hash;
    }

    uint64_t levelOverviewFloat(float value) {
        uint32_t bits = 0;
        static_assert(sizeof(bits) == sizeof(value), "a float is 32 bits");
        std::memcpy(&bits, &value, sizeof(bits));
        return bits;
    }

    uint64_t levelOverviewText(const std::string& text) {
        uint64_t hash = 1469598103934665603ull;
        for (unsigned char c : text) hash = (hash ^ c) * 1099511628211ull;
        return hash;
    }

    // the smallest cell, in world units, among the Level's Grids (0, 0 without one)
    Vector2 levelOverviewSmallestCell(Scene* scene, Entity level) {
        Vector2 smallest(0.0f, 0.0f);
        for (Entity entity : levelOverviewDescendants(scene, level)) {
            const GridComponent* grid = scene->findComponent<GridComponent>(entity);
            if (!grid || grid->cellSize.x <= 0.0f || grid->cellSize.y <= 0.0f) continue;
            if (smallest.x <= 0.0f || grid->cellSize.x < smallest.x) smallest.x = grid->cellSize.x;
            if (smallest.y <= 0.0f || grid->cellSize.y < smallest.y) smallest.y = grid->cellSize.y;
        }
        return smallest;
    }

    struct LevelTilesetColors {
        uint64_t generation = 0;
        std::vector<uint32_t> colors;
        std::vector<uint8_t> drawn;
    };

    // every tile's mean colour (alpha weighted) from its page pixels
    void levelOverviewMeasure(const TilesetRuntime& runtime, LevelTilesetColors& out) {
        out.generation = runtime.generation;
        out.colors.assign(runtime.tiles.size(), 0u);
        out.drawn.assign(runtime.tiles.size(), 0u);
        editor::tilemap::TilesetPagePixels pages;
        for (size_t id = 0; id < runtime.tiles.size(); id++) {
            const TileRenderInfo& info = runtime.tiles[id];
            if (!info.valid || info.page >= runtime.pages.size()) continue;
            const LevelImage* page = pages.get(runtime.pages[info.page]);
            if (!page || page->empty()) continue;
            const int x0 = std::clamp(static_cast<int>(std::floor(info.u0 * page->width())), 0, page->width());
            const int x1 = std::clamp(static_cast<int>(std::ceil(info.u1 * page->width())), 0, page->width());
            const int y0 = std::clamp(static_cast<int>(std::floor(info.v0 * page->height())), 0, page->height());
            const int y1 = std::clamp(static_cast<int>(std::ceil(info.v1 * page->height())), 0, page->height());
            uint64_t r = 0, g = 0, b = 0, a = 0, count = 0;
            for (int y = y0; y < y1; y++) {
                const uint8_t* row = page->row(y);
                for (int x = x0; x < x1; x++) {
                    const uint8_t* p = row + static_cast<size_t>(x) * 4;
                    r += static_cast<uint64_t>(p[0]) * p[3];
                    g += static_cast<uint64_t>(p[1]) * p[3];
                    b += static_cast<uint64_t>(p[2]) * p[3];
                    a += p[3];
                    count++;
                }
            }
            if (count == 0 || a == 0) continue;
            out.colors[id] = levelOverviewPack(static_cast<uint8_t>(r / a), static_cast<uint8_t>(g / a), static_cast<uint8_t>(b / a),
                                               static_cast<uint8_t>(a / count));
            out.drawn[id] = 1;
        }
    }

}

editor::leveloverview::LevelContent editor::leveloverview::contentOf(Scene* scene, Entity level) {
    LevelContent content;
    if (!scene) return content;
    for (Entity entity : levelOverviewDescendants(scene, level)) {
        if (scene->findComponent<GridComponent>(entity)) content.grids++;
        if (scene->findComponent<TilemapLayerComponent>(entity)) content.layers++;
        const Entity parent = levels::parentOf(scene, entity);
        if (parent != NULL_ENTITY && scene->findComponent<ObjectLayerComponent>(parent)) content.objects++;
    }
    return content;
}

Vector2 editor::leveloverview::smallestCell(Scene* scene, Entity level) {
    return scene ? levelOverviewSmallestCell(scene, level) : Vector2(0.0f, 0.0f);
}

editor::leveloverview::Overview editor::leveloverview::overviewOf(Scene* scene, Entity worldOrLevel) {
    Overview overview;
    if (!scene || !scene->isEntityCreated(worldOrLevel)) return overview;
    Entity parent = NULL_ENTITY;
    Entity only = NULL_ENTITY;
    if (scene->findComponent<LevelWorldComponent>(worldOrLevel)) {
        parent = worldOrLevel;
    } else if (scene->findComponent<LevelComponent>(worldOrLevel)) {
        parent = levels::parentOf(scene, worldOrLevel);
        only = worldOrLevel;
    } else {
        return overview;
    }
    overview.world = parent != NULL_ENTITY && scene->findComponent<LevelWorldComponent>(parent) ? parent : NULL_ENTITY;
    overview.layout = levels::layoutOf(scene, overview.world);
    if (parent != NULL_ENTITY) overview.origin = levels::worldPositionOf(scene, parent);
    const std::vector<Entity> siblings = levels::levelsOf(scene, parent);
    const std::vector<levels::LevelBox> boxes = levels::localBoxes(scene, siblings);
    for (size_t i = 0; i < siblings.size(); i++) {
        if (only != NULL_ENTITY && siblings[i] != only) continue;
        LevelSummary summary;
        summary.entity = siblings[i];
        summary.name = scene->getEntityName(siblings[i]);
        summary.box = boxes[i];
        summary.index = i;
        summary.color = scene->getComponent<LevelComponent>(siblings[i]).color;
        if (overview.world != NULL_ENTITY) {
            for (const levels::LevelNeighbour& neighbour : levels::neighbours(boxes, i)) {
                summary.neighbours.push_back(levels::LevelNeighbourOf{siblings[neighbour.index], neighbour.side, neighbour.from, neighbour.to});
            }
        }
        summary.content = contentOf(scene, siblings[i]);
        overview.levels.push_back(std::move(summary));
    }
    return overview;
}

editor::leveloverview::TileColor editor::leveloverview::tilesetColors() {
    return [](const std::string& path, int32_t tile, uint32_t& rgba) {
        static std::map<std::string, LevelTilesetColors> cache;
        if (path.empty() || tile < 0) return false;
        const std::shared_ptr<const TilesetRuntime> runtime = TilesetPool::get(path);
        if (!runtime) return false;
        LevelTilesetColors& colors = cache[path];
        if (colors.colors.empty() || colors.generation != runtime->generation || colors.colors.size() != runtime->tiles.size()) {
            levelOverviewMeasure(*runtime, colors);
        }
        const size_t id = static_cast<size_t>(tile);
        if (id >= colors.drawn.size() || !colors.drawn[id]) return false;
        rgba = colors.colors[id];
        return true;
    };
}

void editor::leveloverview::drawLevel(Scene* scene, Entity level, pixelart::PixelImage& image, int x, int y, int width, int height, const TileColor& color) {
    if (!scene || width <= 0 || height <= 0 || !color) return;
    const levels::LevelBox box = levels::worldBox(scene, level);
    if (box.width <= 0.0f || box.height <= 0.0f || !levels::hasTransform(scene, level)) return;
    const float z = levels::worldPositionOf(scene, level).z;
    for (const LevelOverviewLayer& entry : levelOverviewLayers(scene, level)) {
        const TilemapLayerComponent& layer = scene->getComponent<TilemapLayerComponent>(entry.entity);
        const GridComponent& grid = scene->getComponent<GridComponent>(entry.grid);
        if (!levels::hasTransform(scene, entry.grid)) continue;
        const TileCells& cells = layer.cells.read();
        if (cells.cellCount() == 0) continue;
        const TileGridSpec spec = gridSpecOf(grid);
        const Matrix4 toGrid = levels::worldMatrixOf(scene, entry.grid).inverse();
        const std::string& tileset = layer.tileset.path;
        const float tint[4] = {layer.tint.x, layer.tint.y, layer.tint.z, layer.tint.w};
        int32_t lastTile = NO_TILE;
        uint32_t lastColor = 0;
        bool lastDrawn = false;
        for (int row = 0; row < height; row++) {
            const float wy = box.top() - (static_cast<float>(row) + 0.5f) * box.height / static_cast<float>(height);
            for (int col = 0; col < width; col++) {
                const float wx = box.x + (static_cast<float>(col) + 0.5f) * box.width / static_cast<float>(width);
                const Vector3 local = toGrid * Vector3(wx, wy, z);
                const float xyz[3] = {local.x, local.y, local.z};
                const CellCoord cell = tilegrid::localToCell(spec, tilegrid::localToPlane(spec, xyz));
                const uint32_t value = cells.get(cell);
                if (cellValueEmpty(value)) continue;
                const int32_t tile = cellValueTile(value);
                if (tile != lastTile) {
                    uint32_t rgba = 0;
                    lastDrawn = color(tileset, tile, rgba);
                    if (lastDrawn) {
                        lastColor = levelOverviewPack(levelOverviewChannel(static_cast<float>(rgba & 255u) / 255.0f * tint[0]),
                                                      levelOverviewChannel(static_cast<float>((rgba >> 8) & 255u) / 255.0f * tint[1]),
                                                      levelOverviewChannel(static_cast<float>((rgba >> 16) & 255u) / 255.0f * tint[2]),
                                                      levelOverviewChannel(static_cast<float>(rgba >> 24) / 255.0f * tint[3]));
                    }
                    lastTile = tile;
                }
                if (lastDrawn) levelOverviewBlend(image, x + col, y + row, lastColor);
            }
        }
    }
}

void editor::leveloverview::thumbnailSize(Scene* scene, Entity level, int maxSide, int& width, int& height) {
    const levels::LevelBox box = levels::localBox(scene, level);
    Vector2 cell = levelOverviewSmallestCell(scene, level);
    if (cell.x <= 0.0f || cell.y <= 0.0f) cell = Vector2(1.0f, 1.0f);
    double w = std::max(1.0, std::ceil(box.width / cell.x - 1e-4));
    double h = std::max(1.0, std::ceil(box.height / cell.y - 1e-4));
    const double longest = std::max(w, h);
    if (maxSide > 0 && longest > maxSide) {
        const double scale = static_cast<double>(maxSide) / longest;
        w = std::max(1.0, std::floor(w * scale + 0.5));
        h = std::max(1.0, std::floor(h * scale + 0.5));
    }
    width = static_cast<int>(w);
    height = static_cast<int>(h);
}

editor::pixelart::PixelImage editor::leveloverview::overviewImage(Scene* scene, const Overview& overview, const TileColor& color, int maxSide,
                                                                  double& pixelsPerUnit) {
    pixelsPerUnit = 0.0;
    if (!scene || overview.levels.empty()) return LevelImage();
    float minX = overview.levels.front().box.x, minY = overview.levels.front().box.y;
    float maxX = overview.levels.front().box.right(), maxY = overview.levels.front().box.top();
    float smallest = 0.0f;
    for (const LevelSummary& level : overview.levels) {
        minX = std::min(minX, level.box.x);
        minY = std::min(minY, level.box.y);
        maxX = std::max(maxX, level.box.right());
        maxY = std::max(maxY, level.box.top());
        const Vector2 cell = levelOverviewSmallestCell(scene, level.entity);
        const float side = std::min(cell.x, cell.y);
        if (side > 0.0f && (smallest <= 0.0f || side < smallest)) smallest = side;
    }
    const double extent = std::max(static_cast<double>(maxX - minX), static_cast<double>(maxY - minY));
    if (extent <= 0.0) return LevelImage();
    double scale = smallest > 0.0f ? 1.0 / smallest : 1.0;
    if (maxSide > 0 && extent * scale > maxSide) scale = static_cast<double>(maxSide) / extent;
    pixelsPerUnit = scale;
    const auto px = [&](double v) { return static_cast<int>(std::floor(v * scale + 0.5)); };
    LevelImage image(std::max(1, px(maxX - minX)), std::max(1, px(maxY - minY)));

    // lower depths first, then sibling order: a Level above another draws over it
    std::vector<const LevelSummary*> order;
    for (const LevelSummary& level : overview.levels) order.push_back(&level);
    std::stable_sort(order.begin(), order.end(), [](const LevelSummary* a, const LevelSummary* b) { return a->box.depth < b->box.depth; });
    for (const LevelSummary* level : order) {
        const int x0 = px(level->box.x - minX), x1 = px(level->box.right() - minX);
        const int y0 = px(maxY - level->box.top()), y1 = px(maxY - level->box.y);
        const int w = std::max(1, x1 - x0), h = std::max(1, y1 - y0);
        const uint8_t r = levelOverviewChannel(level->color.x), g = levelOverviewChannel(level->color.y), b = levelOverviewChannel(level->color.z);
        const uint32_t fill = levelOverviewPack(r, g, b, 64);
        for (int y = y0; y < y0 + h; y++) {
            for (int x = x0; x < x0 + w; x++) levelOverviewBlend(image, x, y, fill);
        }
        drawLevel(scene, level->entity, image, x0, y0, w, h, color);
        const editor::pixelart::PixelRgba border{r, g, b, 255};
        for (int x = x0; x < x0 + w; x++) {
            image.set(x, y0, border);
            image.set(x, y0 + h - 1, border);
        }
        for (int y = y0; y < y0 + h; y++) {
            image.set(x0, y, border);
            image.set(x0 + w - 1, y, border);
        }
    }
    return image;
}

uint64_t editor::leveloverview::contentSignature(Scene* scene, Entity level) {
    uint64_t hash = 0x6c6576656cull;
    if (!scene || !scene->findComponent<LevelComponent>(level)) return hash;
    const LevelComponent& component = scene->getComponent<LevelComponent>(level);
    hash = levelOverviewMix(hash, levelOverviewFloat(component.size.x));
    hash = levelOverviewMix(hash, levelOverviewFloat(component.size.y));
    const Vector3 origin = levels::worldPositionOf(scene, level);
    for (const LevelOverviewLayer& entry : levelOverviewLayers(scene, level)) {
        const TilemapLayerComponent& layer = scene->getComponent<TilemapLayerComponent>(entry.entity);
        hash = levelOverviewMix(hash, entry.entity);
        hash = levelOverviewMix(hash, layer.cells.read().getRevision());
        hash = levelOverviewMix(hash, levelOverviewText(layer.tileset.path));
        const std::shared_ptr<const TilesetRuntime> runtime = layer.tileset.path.empty() ? nullptr : TilesetPool::find(layer.tileset.path);
        hash = levelOverviewMix(hash, runtime ? runtime->generation : 0u);
        hash = levelOverviewMix(hash, levelOverviewFloat(layer.tint.x));
        hash = levelOverviewMix(hash, levelOverviewFloat(layer.tint.y));
        hash = levelOverviewMix(hash, levelOverviewFloat(layer.tint.z));
        hash = levelOverviewMix(hash, levelOverviewFloat(layer.tint.w));
        hash = levelOverviewMix(hash, entry.sortingRank);
        hash = levelOverviewMix(hash, static_cast<uint32_t>(entry.order));
        const GridComponent& grid = scene->getComponent<GridComponent>(entry.grid);
        hash = levelOverviewMix(hash, entry.grid);
        hash = levelOverviewMix(hash, grid.revision);
        hash = levelOverviewMix(hash, levelOverviewFloat(grid.cellSize.x));
        hash = levelOverviewMix(hash, levelOverviewFloat(grid.cellSize.y));
        if (levels::hasTransform(scene, entry.grid)) {
            const Vector3 gridAt = levels::worldPositionOf(scene, entry.grid);
            hash = levelOverviewMix(hash, levelOverviewFloat(gridAt.x - origin.x));
            hash = levelOverviewMix(hash, levelOverviewFloat(gridAt.y - origin.y));
        }
    }
    return hash;
}

bool editor::leveloverview::duplicateLevels(Project* project, uint32_t sceneId, const std::vector<Entity>& sources, std::vector<Entity>* copies) {
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    Scene* scene = sceneProject ? sceneProject->scene : nullptr;
    if (!scene || sources.empty()) return false;
    for (Entity source : sources) {
        if (!scene->isEntityCreated(source) || !scene->findComponent<LevelComponent>(source)) return false;
    }
    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t mark = history->mark();
    auto* duplicate = new DuplicateEntityCmd(project, sceneId, sources);
    if (!history->addCommandNoMerge(duplicate)) return true;
    const std::vector<Entity> made = duplicate->getCreatedRoots();
    const std::vector<Entity> topLevel = Project::getTopLevelEntities(scene, sources);
    const auto rollBack = [&]() {
        history->groupSince(mark);
        history->undo();
        history->freeRedo();
    };
    const auto moveTo = [&](Entity level, const levels::LevelBox& box) {
        return history->addCommandNoMerge(new PropertyCmd<Vector3>(project, sceneId, level, ComponentType::Transform, "position",
                                                                   Vector3(box.x, box.y, levels::localPositionOf(scene, level).z)));
    };
    for (size_t i = 0; i < made.size() && i < topLevel.size(); i++) {
        const Entity source = topLevel[i];
        const Entity copy = made[i];
        if (!levels::hasTransform(scene, copy) || !scene->findComponent<LevelComponent>(copy)) continue;
        const Entity parent = levels::parentOf(scene, copy);
        // R108: a new Level, so the least used colour of the palette (its source's counts as used)
        std::vector<Vector4> used;
        auto levelArray = scene->getComponentArray<LevelComponent>();
        for (size_t k = 0; levelArray && k < levelArray->size(); k++) {
            if (levelArray->getEntity(k) != copy) used.push_back(levelArray->getComponentFromIndex(k).color);
        }
        if (!history->addCommandNoMerge(new PropertyCmd<Vector4>(project, sceneId, copy, ComponentType::LevelComponent, "color",
                                                                 levels::leastUsedColor(used)))) {
            rollBack();
            return true;
        }
        const levels::LayoutSettings settings = levels::layoutOf(scene, parent);
        if (settings.layout == LevelLayout::Horizontal || settings.layout == LevelLayout::Vertical) {
            // the copy right after its source, then every Level laid out again
            if (!history->addCommandNoMerge(new MoveEntityOrderCmd(project, sceneId, copy, source, InsertionType::AFTER))) {
                rollBack();
                return true;
            }
            const std::vector<Entity> siblings = levels::levelsOf(scene, parent);
            const std::vector<levels::LevelBox> boxes = levels::localBoxes(scene, siblings);
            const std::vector<levels::LevelBox> laidOut = levels::applyLayout(boxes, settings);
            for (size_t k = 0; k < siblings.size(); k++) {
                if (boxes[k].x == laidOut[k].x && boxes[k].y == laidOut[k].y) continue;
                if (!moveTo(siblings[k], laidOut[k])) {
                    rollBack();
                    return true;
                }
            }
            continue;
        }
        // Free and Grid: the first side of the source where the copy overlaps no Level of its depth
        std::vector<Entity> others = levels::levelsOf(scene, parent);
        others.erase(std::remove(others.begin(), others.end(), copy), others.end());
        const std::vector<levels::LevelBox> boxes = levels::localBoxes(scene, others);
        const size_t sourceIndex = static_cast<size_t>(std::find(others.begin(), others.end(), source) - others.begin());
        const levels::LevelBox from = levels::localBox(scene, source);
        const Vector2 size(from.width, from.height);
        bool placed = false;
        levels::LevelBox target = from;
        const levels::LevelSide sides[] = {levels::LevelSide::East, levels::LevelSide::South, levels::LevelSide::West, levels::LevelSide::North};
        for (levels::LevelSide side : sides) {
            levels::LevelPlacement placement;
            std::string error;
            if (sourceIndex < others.size() && levels::placeBeside(boxes, size, sourceIndex, side, settings, placement, error) && !placement.overlaps) {
                target = placement.box;
                placed = true;
                break;
            }
        }
        for (int step = 2; !placed && step <= 64; step++) {
            levels::LevelBox candidate = from;
            candidate.x = from.x + from.width * static_cast<float>(step);
            if (settings.layout == LevelLayout::Grid) candidate = levels::snapToGrid(candidate, settings.cellSize);
            if (!levels::overlapsAny(boxes, candidate)) {
                target = candidate;
                placed = true;
            }
        }
        if (!placed) target.x = from.right();
        if (!moveTo(copy, target)) {
            rollBack();
            return true;
        }
    }
    history->groupSince(mark, made.size() == 1 ? "Duplicate Level" : "Duplicate Levels");
    project->replaceSelectedEntities(sceneId, made);
    if (copies) *copies = made;
    return true;
}
