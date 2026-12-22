// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/LevelFrames.h"

#include "App.h"
#include "Backend.h"
#include "Out.h"
#include "Project.h"
#include "Theme.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "level/LevelQueries.h"
#include "render/RenderUtil.h"
#include "render/SceneRender.h"
#include "render/ToolsLayer.h"
#include "scenetool/SceneTool.h"
#include "shortcuts/CommandCatalog.h"
#include "texture/TextureData.h"
#include "tilemap/LevelEdit.h"
#include "tilemap/LevelOverview.h"
#include "util/UIProbe.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>

using namespace jasperengine;

namespace {

    using editor::levelframes::FramePart;

    // a moved edge's place: the nearest edge of another Level within `threshold`, else a whole cell
    float levelFramesSnapEdge(float value, const std::vector<float>& edges, float cell, float threshold) {
        float best = std::numeric_limits<float>::max();
        float result = value;
        for (float edge : edges) {
            const float distance = std::fabs(edge - value);
            if (distance <= threshold && distance < best) {
                best = distance;
                result = edge;
            }
        }
        if (best == std::numeric_limits<float>::max() && cell > 0.0f) result = std::round(value / cell) * cell;
        return result;
    }

    // a moved span [start, start + length]: either end onto the nearest edge within `threshold`,
    // else its start onto a whole cell
    float levelFramesSnapSpan(float start, float length, const std::vector<float>& edges, float cell, float threshold) {
        float best = std::numeric_limits<float>::max();
        float result = start;
        for (float edge : edges) {
            const float toStart = std::fabs(edge - start);
            if (toStart <= threshold && toStart < best) {
                best = toStart;
                result = edge;
            }
            const float toEnd = std::fabs(edge - (start + length));
            if (toEnd <= threshold && toEnd < best) {
                best = toEnd;
                result = edge - length;
            }
        }
        if (best == std::numeric_limits<float>::max() && cell > 0.0f) result = std::round(start / cell) * cell;
        return result;
    }

    void levelFramesEdges(std::span<const levels::LevelBox> others, std::vector<float>& xs, std::vector<float>& ys) {
        for (const levels::LevelBox& other : others) {
            xs.push_back(other.x);
            xs.push_back(other.right());
            ys.push_back(other.y);
            ys.push_back(other.top());
        }
    }

    bool levelFramesMovesNorth(FramePart part) { return part == FramePart::North || part == FramePart::NorthEast || part == FramePart::NorthWest; }
    bool levelFramesMovesSouth(FramePart part) { return part == FramePart::South || part == FramePart::SouthEast || part == FramePart::SouthWest; }
    bool levelFramesMovesEast(FramePart part) { return part == FramePart::East || part == FramePart::NorthEast || part == FramePart::SouthEast; }
    bool levelFramesMovesWest(FramePart part) { return part == FramePart::West || part == FramePart::NorthWest || part == FramePart::SouthWest; }

    ImU32 levelFramesColor(const Vector4& color, float alpha) {
        const auto channel = [](float v) { return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
        return IM_COL32(channel(color.x), channel(color.y), channel(color.z), channel(alpha));
    }

    const char* levelFramesSideName(FramePart part) {
        switch (part) {
            case FramePart::PlusNorth: return "n";
            case FramePart::PlusEast: return "e";
            case FramePart::PlusSouth: return "s";
            case FramePart::PlusWest: return "w";
            default: return "";
        }
    }

    ImGuiMouseCursor levelFramesCursor(FramePart part) {
        switch (part) {
            case FramePart::North: case FramePart::South: return ImGuiMouseCursor_ResizeNS;
            case FramePart::East: case FramePart::West: return ImGuiMouseCursor_ResizeEW;
            // y runs down on screen: north-east and south-west share a diagonal
            case FramePart::NorthEast: case FramePart::SouthWest: return ImGuiMouseCursor_ResizeNESW;
            case FramePart::NorthWest: case FramePart::SouthEast: return ImGuiMouseCursor_ResizeNWSE;
            case FramePart::Inside: return ImGuiMouseCursor_ResizeAll;
            default: return ImGuiMouseCursor_Hand;
        }
    }

}

// ---------------------------------------------------------------- geometry

uint8_t editor::levelframes::plusSides(LevelLayout layout) {
    switch (layout) {
        case LevelLayout::Horizontal: return 2 | 8;
        case LevelLayout::Vertical: return 1 | 4;
        default: return 1 | 2 | 4 | 8;
    }
}

ImVec2 editor::levelframes::plusCenter(const ScreenBox& box, FramePart plus, float offset) {
    const float midX = (box.x0 + box.x1) * 0.5f, midY = (box.y0 + box.y1) * 0.5f;
    switch (plus) {
        case FramePart::PlusNorth: return ImVec2(midX, box.y0 - offset);
        case FramePart::PlusSouth: return ImVec2(midX, box.y1 + offset);
        case FramePart::PlusEast: return ImVec2(box.x1 + offset, midY);
        case FramePart::PlusWest: return ImVec2(box.x0 - offset, midY);
        default: return ImVec2(midX, midY);
    }
}

editor::levelframes::FramePart editor::levelframes::hitPart(const ScreenBox& box, float x, float y, uint8_t plusMask, const HitSettings& settings) {
    static const FramePart pluses[4] = {FramePart::PlusNorth, FramePart::PlusEast, FramePart::PlusSouth, FramePart::PlusWest};
    for (int i = 0; i < 4; i++) {
        if (!(plusMask & (1 << i))) continue;
        const ImVec2 centre = plusCenter(box, pluses[i], settings.plusOffset);
        const float dx = x - centre.x, dy = y - centre.y;
        if (dx * dx + dy * dy <= settings.plusRadius * settings.plusRadius) return pluses[i];
    }
    const float grab = settings.grab;
    if (x < box.x0 - grab || x > box.x1 + grab || y < box.y0 - grab || y > box.y1 + grab) return FramePart::None;
    // on a frame narrower than its handles, the nearer side wins
    const float toWest = std::fabs(x - box.x0), toEast = std::fabs(x - box.x1);
    const float toNorth = std::fabs(y - box.y0), toSouth = std::fabs(y - box.y1);
    const bool west = toWest <= grab && toWest <= toEast;
    const bool east = toEast <= grab && toEast < toWest;
    const bool north = toNorth <= grab && toNorth <= toSouth;
    const bool south = toSouth <= grab && toSouth < toNorth;
    if (north && east) return FramePart::NorthEast;
    if (north && west) return FramePart::NorthWest;
    if (south && east) return FramePart::SouthEast;
    if (south && west) return FramePart::SouthWest;
    if (north) return FramePart::North;
    if (south) return FramePart::South;
    if (east) return FramePart::East;
    if (west) return FramePart::West;
    if (x > box.x0 && x < box.x1 && y > box.y0 && y < box.y1) return FramePart::Inside;
    return FramePart::None;
}

editor::levelframes::FrameHit editor::levelframes::hitTest(std::span<const ScreenBox> boxes, std::span<const uint8_t> plusMasks, float x, float y,
                                                           const HitSettings& settings) {
    FrameHit hit;
    for (size_t k = boxes.size(); k-- > 0;) {
        const FramePart part = hitPart(boxes[k], x, y, k < plusMasks.size() ? plusMasks[k] : 0, settings);
        if (part != FramePart::None && part != FramePart::Inside) return FrameHit{static_cast<int>(k), part};
    }
    float area = std::numeric_limits<float>::max();
    for (size_t k = 0; k < boxes.size(); k++) {
        if (hitPart(boxes[k], x, y, 0, settings) != FramePart::Inside) continue;
        const float size = (boxes[k].x1 - boxes[k].x0) * (boxes[k].y1 - boxes[k].y0);
        if (size <= area) {
            area = size;
            hit = FrameHit{static_cast<int>(k), FramePart::Inside};
        }
    }
    return hit;
}

Vector2 editor::levelframes::snapMove(const levels::LevelBox& box, Vector2 corner, std::span<const levels::LevelBox> others, Vector2 cell, float threshold) {
    std::vector<float> xs, ys;
    levelFramesEdges(others, xs, ys);
    return Vector2(levelFramesSnapSpan(corner.x, box.width, xs, cell.x, threshold), levelFramesSnapSpan(corner.y, box.height, ys, cell.y, threshold));
}

levels::LevelBox editor::levelframes::resizeBox(const levels::LevelBox& start, FramePart part, Vector2 delta, std::span<const levels::LevelBox> others,
                                                Vector2 cell, float threshold, bool snap) {
    std::vector<float> xs, ys;
    if (snap) levelFramesEdges(others, xs, ys);
    const Vector2 step(snap ? cell.x : 0.0f, snap ? cell.y : 0.0f);
    const float minWidth = cell.x > 0.0f ? cell.x : 1.0f;
    const float minHeight = cell.y > 0.0f ? cell.y : 1.0f;
    float left = start.x, right = start.right(), bottom = start.y, top = start.top();
    if (levelFramesMovesWest(part)) {
        left = start.x + delta.x;
        if (snap) left = levelFramesSnapEdge(left, xs, step.x, threshold);
        left = std::min(left, right - minWidth);
    }
    if (levelFramesMovesEast(part)) {
        right = start.right() + delta.x;
        if (snap) right = levelFramesSnapEdge(right, xs, step.x, threshold);
        right = std::max(right, left + minWidth);
    }
    if (levelFramesMovesSouth(part)) {
        bottom = start.y + delta.y;
        if (snap) bottom = levelFramesSnapEdge(bottom, ys, step.y, threshold);
        bottom = std::min(bottom, top - minHeight);
    }
    if (levelFramesMovesNorth(part)) {
        top = start.top() + delta.y;
        if (snap) top = levelFramesSnapEdge(top, ys, step.y, threshold);
        top = std::max(top, bottom + minHeight);
    }
    return levels::LevelBox{left, bottom, right - left, top - bottom, start.depth};
}

bool editor::levelframes::plusSide(FramePart part, levels::LevelSide& side) {
    switch (part) {
        case FramePart::PlusNorth: side = levels::LevelSide::North; return true;
        case FramePart::PlusEast: side = levels::LevelSide::East; return true;
        case FramePart::PlusSouth: side = levels::LevelSide::South; return true;
        case FramePart::PlusWest: side = levels::LevelSide::West; return true;
        default: return false;
    }
}

// ---------------------------------------------------------------- the overlay

editor::levelframes::LevelFrames& editor::levelframes::LevelFrames::get() {
    static LevelFrames instance;
    return instance;
}

bool editor::levelframes::LevelFrames::showing(uint32_t sceneId) const {
    auto it = views.find(sceneId);
    return it != views.end() && it->second.showing;
}

void editor::levelframes::LevelFrames::stepDepth(uint32_t sceneId, int step) {
    View& view = views[sceneId];
    view.depth += step;
    view.drag = Drag{};
    Backend::getApp().requestRedraw();
}

int editor::levelframes::LevelFrames::depthShown(uint32_t sceneId) const {
    auto it = views.find(sceneId);
    return it == views.end() ? 0 : it->second.depth;
}

const std::function<bool(const std::string&, int32_t, uint32_t&)>& editor::levelframes::LevelFrames::tileColors() {
    if (!colors) colors = leveloverview::tilesetColors();
    return colors;
}

void editor::levelframes::LevelFrames::clear() {
    for (auto& [key, thumbnail] : thumbnails) {
        if (!thumbnail.texture.empty()) retired.push_back(thumbnail.texture);
    }
    thumbnails.clear();
    views.clear();
}

bool editor::levelframes::LevelFrames::available(Project* project, SceneProject& sceneProject) const {
    SceneRender* render = sceneProject.sceneRender;
    return project && sceneProject.scene && render && sceneProject.playState == ScenePlayState::STOPPED && !SceneTools::active(sceneProject.id) &&
           !render->isTerrainEditing() && !render->isFluidPainting() && !render->isPoseEditing() && !render->isPreviewCameraActive();
}

bool editor::levelframes::LevelFrames::pointerWorld(SceneProject& sceneProject, float x, float y, float z, Vector2& out) const {
    const Ray ray = sceneProject.sceneRender->screenToRay(x, y);
    const Vector3 origin = ray.getOrigin(), direction = ray.getDirection();
    if (std::fabs(direction.z) < 1e-6f) return false;
    const float t = (z - origin.z) / direction.z;
    out = Vector2(origin.x + direction.x * t, origin.y + direction.y * t);
    return std::isfinite(out.x) && std::isfinite(out.y);
}

void editor::levelframes::LevelFrames::gather(Project* project, SceneProject& sceneProject, View& view, ImVec2 engineScale) {
    view.frames.clear();
    Scene* scene = sceneProject.scene;
    const std::vector<Entity> selection = project->getSelectedEntities(sceneProject.id);
    std::vector<Entity> parents;
    Entity primary = NULL_ENTITY;
    for (Entity entity : selection) {
        if (!scene->isEntityCreated(entity)) continue;
        Entity parent = NULL_ENTITY;
        if (scene->findComponent<LevelWorldComponent>(entity)) {
            parent = entity;
        } else if (scene->findComponent<LevelComponent>(entity)) {
            parent = levels::parentOf(scene, entity);
            if (primary == NULL_ENTITY) primary = entity;
        } else {
            continue;
        }
        if (std::find(parents.begin(), parents.end(), parent) == parents.end()) parents.push_back(parent);
    }
    if (parents.empty()) return;
    // the depth follows a newly selected Level; Page Up / Page Down move it from there
    if (primary != NULL_ENTITY && primary != view.depthFrom) view.depth = scene->getComponent<LevelComponent>(primary).depth;
    view.depthFrom = primary;

    SceneRender* render = sceneProject.sceneRender;
    std::vector<Frame> dimmed, active;
    for (Entity parent : parents) {
        const levels::LayoutSettings layout = levels::layoutOf(scene, parent);
        for (Entity level : levels::levelsOf(scene, parent)) {
            if (!levels::hasTransform(scene, level)) continue;
            Frame frame;
            frame.level = level;
            frame.parent = parent;
            frame.name = scene->getEntityName(level);
            frame.local = levels::localBox(scene, level);
            frame.world = levels::worldBox(scene, level);
            const float z = levels::worldPositionOf(scene, level).z;
            const Vector3 corners[4] = {Vector3(frame.world.x, frame.world.y, z), Vector3(frame.world.right(), frame.world.y, z),
                                        Vector3(frame.world.x, frame.world.top(), z), Vector3(frame.world.right(), frame.world.top(), z)};
            bool onScreen = true;
            frame.screen = ScreenBox{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
                                     -std::numeric_limits<float>::max()};
            for (const Vector3& corner : corners) {
                Vector2 at;
                if (!render->worldToScreen(corner, at)) {
                    onScreen = false;
                    break;
                }
                frame.screen.x0 = std::min(frame.screen.x0, at.x);
                frame.screen.y0 = std::min(frame.screen.y0, at.y);
                frame.screen.x1 = std::max(frame.screen.x1, at.x);
                frame.screen.y1 = std::max(frame.screen.y1, at.y);
            }
            if (!onScreen) continue;
            const LevelComponent& component = scene->getComponent<LevelComponent>(level);
            frame.color = component.color;
            frame.dimmed = frame.local.depth != view.depth;
            frame.selected = std::find(selection.begin(), selection.end(), level) != selection.end();
            // the "+" marks on the selected Levels and the one under the pointer, at the depth shown
            if (!frame.dimmed && (frame.selected || level == view.hoverLevel)) frame.plusMask = plusSides(layout.layout);
            (frame.dimmed ? dimmed : active).push_back(std::move(frame));
        }
    }
    (void)engineScale;
    view.frames = std::move(dimmed);
    view.frames.insert(view.frames.end(), std::make_move_iterator(active.begin()), std::make_move_iterator(active.end()));
}

bool editor::levelframes::LevelFrames::input(Project* project, SceneProject& sceneProject, float x, float y, bool hovered, ImVec2 engineScale,
                                             bool pressTaken) {
    View& view = views[sceneProject.id];
    const ImGuiIO& io = ImGui::GetIO();
    if (!available(project, sceneProject)) {
        view.drag = Drag{};
        view.hoverLevel = NULL_ENTITY;
        view.hoverPart = FramePart::None;
        return false;
    }
    view.engineScale = engineScale;
    if (view.drag.active) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            // cancelled: nothing was written
            view.drag = Drag{};
            return true;
        }
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            updateDrag(project, sceneProject, view, x, y, !(io.KeyCtrl || io.KeySuper));
            return true;
        }
        finishDrag(project, sceneProject, view, x, y);
        view.drag = Drag{};
        return true;
    }
    if (!view.showing || !hovered) {
        view.hoverLevel = NULL_ENTITY;
        view.hoverPart = FramePart::None;
        return false;
    }
    SceneRender* render = sceneProject.sceneRender;
    if (io.KeyAlt || render->getCursorSelected() == CursorSelected::HAND ||
            (sceneProject.sceneType != SceneType::SCENE_3D && ImGui::IsKeyDown(ImGuiKey_Space))) {
        return false;
    }
    std::vector<ScreenBox> boxes;
    std::vector<uint8_t> masks;
    std::vector<size_t> index;
    for (size_t k = 0; k < view.frames.size(); k++) {
        if (view.frames[k].dimmed) continue;
        boxes.push_back(view.frames[k].screen);
        masks.push_back(view.frames[k].plusMask);
        index.push_back(k);
    }
    HitSettings settings;
    settings.grab = Theme::dpi(5.0f) * engineScale.x;
    settings.plusOffset = Theme::dpi(16.0f) * engineScale.x;
    settings.plusRadius = Theme::dpi(8.0f) * engineScale.x;
    const FrameHit hit = hitTest(boxes, masks, x, y, settings);
    view.hoverLevel = hit.frame >= 0 ? view.frames[index[static_cast<size_t>(hit.frame)]].level : NULL_ENTITY;
    view.hoverPart = hit.part;
    if (hit.frame < 0) return false;
    // a gizmo handle over the inside keeps its press (the 2D gizmo's body is the inside itself)
    if (hit.part == FramePart::Inside && render->isAnyGizmoSideSelected()) {
        const ToolsLayer* tools = render->getActiveToolsLayer();
        const bool body = tools && render->getToolsLayer()->getGizmoSelected() == GizmoSelected::OBJECT2D &&
                          (tools->getGizmo2DSideSelected() == Gizmo2DSideSelected::CENTER || tools->getGizmo2DSideSelected() == Gizmo2DSideSelected::NONE);
        if (!body) return false;
    }
    ImGui::SetMouseCursor(levelFramesCursor(hit.part));
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left) || pressTaken) return false;
    const Frame& frame = view.frames[index[static_cast<size_t>(hit.frame)]];
    levels::LevelSide side;
    if (plusSide(hit.part, side)) {
        createBeside(project, sceneProject, frame, side);
        return true;
    }
    Drag drag;
    drag.active = true;
    drag.level = frame.level;
    drag.part = hit.part;
    drag.startX = x;
    drag.startY = y;
    drag.z = levels::worldPositionOf(sceneProject.scene, frame.level).z;
    if (!pointerWorld(sceneProject, x, y, drag.z, drag.startWorld)) return false;
    drag.startBox = frame.local;
    drag.offset = Vector2(frame.world.x - frame.local.x, frame.world.y - frame.local.y);
    drag.corner = Vector2(frame.local.x, frame.local.y);
    drag.size = Vector2(frame.local.width, frame.local.height);
    view.drag = drag;
    return true;
}

void editor::levelframes::LevelFrames::updateDrag(Project* project, SceneProject& sceneProject, View& view, float x, float y, bool snap) {
    Drag& drag = view.drag;
    Scene* scene = sceneProject.scene;
    if (!scene->isEntityCreated(drag.level) || !scene->findComponent<LevelComponent>(drag.level)) {
        drag = Drag{};
        return;
    }
    // a press that has not travelled is still a click
    const float threshold = Theme::dpi(3.0f) * view.engineScale.x;
    if (!drag.moved && std::fabs(x - drag.startX) + std::fabs(y - drag.startY) < threshold) return;
    drag.moved = true;
    Vector2 now;
    if (!pointerWorld(sceneProject, x, y, drag.z, now)) return;
    const Vector2 delta(now.x - drag.startWorld.x, now.y - drag.startWorld.y);
    const Entity parent = levels::parentOf(scene, drag.level);
    const levels::LayoutSettings layout = levels::layoutOf(scene, parent);
    // Free snaps here; Grid snaps and the linear layouts reorder in the layout rule (setLevelRect)
    const bool freeSnap = snap && layout.layout == LevelLayout::Free;
    std::vector<levels::LevelBox> others;
    for (Entity sibling : levels::levelsOf(scene, parent)) {
        if (sibling == drag.level) continue;
        const levels::LevelBox box = levels::localBox(scene, sibling);
        if (box.depth == drag.startBox.depth) others.push_back(box);
    }
    const Vector2 cell = leveloverview::smallestCell(scene, drag.level);
    // eight view pixels, in world units (the frame's width on screen over its width in the world)
    float snapWorld = 0.0f;
    for (const Frame& frame : view.frames) {
        if (frame.level == drag.level && frame.world.width > 0.0f && frame.screen.x1 > frame.screen.x0) {
            snapWorld = Theme::dpi(8.0f) * view.engineScale.x * frame.world.width / (frame.screen.x1 - frame.screen.x0);
        }
    }
    if (drag.part == FramePart::Inside) {
        Vector2 corner(drag.startBox.x + delta.x, drag.startBox.y + delta.y);
        if (freeSnap) corner = snapMove(drag.startBox, corner, others, cell, snapWorld);
        drag.corner = corner;
        drag.size = Vector2(drag.startBox.width, drag.startBox.height);
    } else {
        // a resize keeps whole cells in the linear layouts too (their places come from the rule), and
        // only Free snaps to the other Levels' edges
        const bool cellSnap = snap && layout.layout != LevelLayout::Grid;
        const std::vector<levels::LevelBox> edges = freeSnap ? others : std::vector<levels::LevelBox>{};
        const levels::LevelBox box = resizeBox(drag.startBox, drag.part, delta, edges, cell, snapWorld, cellSnap);
        drag.corner = Vector2(box.x, box.y);
        drag.size = Vector2(box.width, box.height);
    }
    const leveledit::LevelPlan plan = leveledit::planLevelRect(project, sceneProject.id, drag.level, drag.corner, drag.size);
    drag.planned = plan.error.empty();
    drag.planLevels.clear();
    drag.planBoxes = plan.boxes;
    for (size_t k = 0; drag.planned && k < plan.order.size(); k++) drag.planLevels.push_back(plan.levels[plan.order[k]]);
}

void editor::levelframes::LevelFrames::finishDrag(Project* project, SceneProject& sceneProject, View& view, float x, float y) {
    Drag& drag = view.drag;
    Scene* scene = sceneProject.scene;
    if (!scene->isEntityCreated(drag.level)) return;
    if (!drag.moved) {
        // a click: what is under the pointer inside this Level, else the Level itself
        uint32_t hitScene = sceneProject.id;
        const Entity hit = project->findObjectByRay(sceneProject.id, x, y, &hitScene);
        const bool inside = hit != NULL_ENTITY && hitScene == sceneProject.id && hit != drag.level && levels::levelOf(scene, hit) == drag.level;
        project->setSelectedEntity(sceneProject.id, inside ? hit : drag.level);
        return;
    }
    if (!drag.planned) return;
    const leveledit::LevelPlan plan = leveledit::setLevelRect(project, sceneProject.id, drag.level, drag.corner, drag.size);
    if (!plan.error.empty()) Out::warning("[Level] %s", plan.error.c_str());
}

void editor::levelframes::LevelFrames::createBeside(Project* project, SceneProject& sceneProject, const Frame& frame, levels::LevelSide side) {
    leveledit::NewLevel level;
    level.size = Vector2(frame.local.width, frame.local.height);
    level.beside = frame.level;
    level.side = side;
    const leveledit::LevelPlan plan = leveledit::createLevel(project, sceneProject.id, NULL_ENTITY, level);
    if (!plan.error.empty()) {
        Out::warning("[Level] %s", plan.error.c_str());
        return;
    }
    project->setSelectedEntity(sceneProject.id, plan.entity);
}

void editor::levelframes::LevelFrames::drawThumbnails(Project* project, SceneProject& sceneProject, ImDrawList* list, ImVec2 canvasMin, ImVec2 engineScale) {
    (void)project;
    Scene* scene = sceneProject.scene;
    SceneRender* render = sceneProject.sceneRender;
    auto levelArray = scene->getComponentArray<LevelComponent>();
    if (!levelArray || levelArray->size() == 0) return;
    const int imguiFrame = ImGui::GetFrameCount();
    bool pending = false;
    for (size_t i = 0; i < levelArray->size(); i++) {
        const Entity level = levelArray->getEntity(i);
        if (!levels::hasTransform(scene, level)) continue;
        const levels::LevelBox box = levels::worldBox(scene, level);
        const float z = levels::worldPositionOf(scene, level).z;
        Vector2 a, b;
        if (!render->worldToScreen(Vector3(box.x, box.top(), z), a) || !render->worldToScreen(Vector3(box.right(), box.y, z), b)) continue;
        const ImVec2 min(canvasMin.x + std::min(a.x, b.x) / engineScale.x, canvasMin.y + std::min(a.y, b.y) / engineScale.y);
        const ImVec2 max(canvasMin.x + std::max(a.x, b.x) / engineScale.x, canvasMin.y + std::max(a.y, b.y) / engineScale.y);
        const float widthPixels = max.x - min.x;
        if (widthPixels >= THUMBNAIL_PIXELS || widthPixels < 1.0f) continue;
        const ImVec2 clipMin = list->GetClipRectMin(), clipMax = list->GetClipRectMax();
        if (max.x < clipMin.x || min.x > clipMax.x || max.y < clipMin.y || min.y > clipMax.y) continue;
        Thumbnail& thumbnail = thumbnails[{sceneProject.id, level}];
        thumbnail.usedFrame = frame;
        const uint64_t signature = leveloverview::contentSignature(scene, level);
        if (!thumbnail.built || thumbnail.signature != signature) {
            if (builtFrame == imguiFrame) {
                // one build a frame (R92): the next frame builds the next one
                pending = true;
            } else {
                builtFrame = imguiFrame;
                int width = 1, height = 1;
                leveloverview::thumbnailSize(scene, level, THUMBNAIL_MAX_SIDE, width, height);
                pixelart::PixelImage image(width, height);
                leveloverview::drawLevel(scene, level, image, 0, 0, width, height, tileColors());
                const size_t bytes = image.pixels().size();
                // TextureData frees what it is given (malloc'd)
                void* copy = std::malloc(bytes);
                if (copy) {
                    std::memcpy(copy, image.pixels().data(), bytes);
                    if (!thumbnail.texture.empty()) retired.push_back(thumbnail.texture);
                    thumbnail.texture = Texture();
                    TextureData data(width, height, static_cast<unsigned int>(bytes), ColorFormat::RGBA, 4, copy);
                    thumbnail.texture.setData("editor:level-thumbnail:" + std::to_string(++builds), data);
                    thumbnail.texture.setMinFilter(TextureFilter::NEAREST);
                    thumbnail.texture.setMagFilter(TextureFilter::NEAREST);
                    thumbnail.texture.getRender();
                    thumbnail.texture.releaseData();
                }
                thumbnail.signature = signature;
                thumbnail.built = true;
                if (UIProbe::enabled()) UIProbe::count("levelFrames.thumbnailBuilds");
            }
        }
        if (!thumbnail.built || thumbnail.texture.empty()) continue;
        TextureRender* textureRender = thumbnail.texture.getRender();
        if (!textureRender) continue;
        // over the layers: the quad stands for them at this size
        list->AddRectFilled(min, max, IM_COL32(24, 24, 28, 255));
        list->AddImage(Backend::getImGuiTexture(textureRender), min, max);
        if (UIProbe::enabled()) UIProbe::rect("levelFrames.thumbnail." + scene->getEntityName(level), min.x, min.y, max.x, max.y);
    }
    if (pending) Backend::getApp().requestRedraw();
}

void editor::levelframes::LevelFrames::draw(Project* project, SceneProject& sceneProject, ImVec2 canvasMin, ImVec2 engineScale) {
    frame++;
    const int imguiFrame = ImGui::GetFrameCount();
    if (retiredFrame != imguiFrame) {
        // the textures retired before this frame: the frames drawn with them are done
        for (Texture& texture : retired) texture.destroy();
        retired.clear();
        retiredFrame = imguiFrame;
        // thumbnails of Levels no view has drawn for a while
        for (auto it = thumbnails.begin(); it != thumbnails.end();) {
            if (frame - it->second.usedFrame > 600) {
                if (!it->second.texture.empty()) retired.push_back(it->second.texture);
                it = thumbnails.erase(it);
            } else {
                ++it;
            }
        }
    }
    View& view = views[sceneProject.id];
    view.showing = false;
    if (!available(project, sceneProject)) {
        view.frames.clear();
        return;
    }
    ImDrawList* list = ImGui::GetWindowDrawList();
    view.engineScale = engineScale;
    drawThumbnails(project, sceneProject, list, canvasMin, engineScale);
    gather(project, sceneProject, view, engineScale);
    if (view.frames.empty()) return;
    view.showing = true;
    const auto toScreen = [&](float ex, float ey) { return ImVec2(canvasMin.x + ex / engineScale.x, canvasMin.y + ey / engineScale.y); };
    const float thin = Theme::dpi(1.0f), thick = Theme::dpi(2.0f);
    const ImVec2 pad = Theme::dpi(ImVec2(4.0f, 2.0f));
    const bool probe = UIProbe::enabled();
    const bool dragging = view.drag.active && view.drag.moved;
    for (const Frame& frame : view.frames) {
        const ImVec2 min = toScreen(frame.screen.x0, frame.screen.y0), max = toScreen(frame.screen.x1, frame.screen.y1);
        const Vector4& rgba = frame.color;
        const bool hiddenByDrag = dragging && frame.level == view.drag.level;
        const ImU32 line = levelFramesColor(rgba, frame.dimmed ? 0.3f : (hiddenByDrag ? 0.4f : 1.0f));
        list->AddRect(min, max, line, 0.0f, 0, frame.dimmed ? thin : (frame.selected ? thick * 1.5f : thick));
        if (!frame.dimmed && frame.selected) list->AddRectFilled(min, max, levelFramesColor(rgba, 0.08f));
        // the name in a pill at the top-left corner, inside the frame
        const ImVec2 size = ImGui::CalcTextSize(frame.name.c_str());
        if (max.x - min.x > size.x * 0.5f) {
            const ImVec2 at(min.x + thick, min.y + thick);
            list->AddRectFilled(at, ImVec2(at.x + size.x + pad.x * 2.0f, at.y + size.y + pad.y * 2.0f),
                                levelFramesColor(rgba, frame.dimmed ? 0.25f : 0.85f), Theme::dpi(3.0f));
            list->AddText(ImVec2(at.x + pad.x, at.y + pad.y), frame.dimmed ? IM_COL32(255, 255, 255, 110) : IM_COL32(255, 255, 255, 255), frame.name.c_str());
        }
        if (probe) UIProbe::rect((frame.dimmed ? "levelFrames.dimmed." : "levelFrames.frame.") + frame.name, min.x, min.y, max.x, max.y);
        if (frame.dimmed) continue;
        // the edge and corner handles of the selected Levels and the one under the pointer
        if (frame.selected || frame.level == view.hoverLevel) {
            const float half = Theme::dpi(3.0f);
            const ImVec2 points[8] = {ImVec2((min.x + max.x) * 0.5f, min.y), ImVec2((min.x + max.x) * 0.5f, max.y), ImVec2(min.x, (min.y + max.y) * 0.5f),
                                      ImVec2(max.x, (min.y + max.y) * 0.5f), min, max, ImVec2(min.x, max.y), ImVec2(max.x, min.y)};
            for (const ImVec2& p : points) {
                list->AddRectFilled(ImVec2(p.x - half, p.y - half), ImVec2(p.x + half, p.y + half), IM_COL32(255, 255, 255, 230));
                list->AddRect(ImVec2(p.x - half, p.y - half), ImVec2(p.x + half, p.y + half), line);
            }
        }
        // the "+" marks: a Level of this size beside it on that side
        static const FramePart pluses[4] = {FramePart::PlusNorth, FramePart::PlusEast, FramePart::PlusSouth, FramePart::PlusWest};
        const ScreenBox onScreen{min.x, min.y, max.x, max.y};
        for (int i = 0; i < 4; i++) {
            if (!(frame.plusMask & (1 << i))) continue;
            const ImVec2 c = plusCenter(onScreen, pluses[i], Theme::dpi(16.0f));
            const float r = Theme::dpi(8.0f);
            const bool hot = view.hoverLevel == frame.level && view.hoverPart == pluses[i];
            list->AddCircleFilled(c, r, hot ? IM_COL32(255, 255, 255, 255) : levelFramesColor(rgba, 0.9f));
            const ImU32 mark = hot ? line : IM_COL32(255, 255, 255, 255);
            list->AddLine(ImVec2(c.x - r * 0.5f, c.y), ImVec2(c.x + r * 0.5f, c.y), mark, thick);
            list->AddLine(ImVec2(c.x, c.y - r * 0.5f), ImVec2(c.x, c.y + r * 0.5f), mark, thick);
            if (probe) UIProbe::rect("levelFrames.plus." + frame.name + "." + levelFramesSideName(pluses[i]), c.x - r, c.y - r, c.x + r, c.y + r);
        }
    }
    // the drag's outcome: every Level where the layout rule puts it
    if (dragging && view.drag.planned) {
        Scene* scene = sceneProject.scene;
        SceneRender* render = sceneProject.sceneRender;
        for (size_t k = 0; k < view.drag.planLevels.size() && k < view.drag.planBoxes.size(); k++) {
            const Entity level = view.drag.planLevels[k];
            const levels::LevelBox& box = view.drag.planBoxes[k];
            const levels::LevelBox current = levels::localBox(scene, level);
            if (level != view.drag.level && box == current) continue;
            Vector2 a, b;
            const float wx = box.x + view.drag.offset.x, wy = box.y + view.drag.offset.y;
            if (!render->worldToScreen(Vector3(wx, wy + box.height, view.drag.z), a) || !render->worldToScreen(Vector3(wx + box.width, wy, view.drag.z), b)) continue;
            const ImVec2 min = toScreen(std::min(a.x, b.x), std::min(a.y, b.y)), max = toScreen(std::max(a.x, b.x), std::max(a.y, b.y));
            const ImU32 color = level == view.drag.level ? IM_COL32(255, 255, 255, 235) : IM_COL32(255, 255, 255, 140);
            list->AddRectFilled(min, max, IM_COL32(255, 255, 255, level == view.drag.level ? 40 : 18));
            list->AddRect(min, max, color, 0.0f, 0, thick);
            if (probe && level == view.drag.level) UIProbe::rect("levelFrames.ghost", min.x, min.y, max.x, max.y);
        }
    }
    // the depth shown, and the keys that change it
    {
        const std::string up = CommandCatalog::editor().menuShortcutText("sceneView.levelDepthUp");
        const std::string down = CommandCatalog::editor().menuShortcutText("sceneView.levelDepthDown");
        std::string text = "Level depth " + std::to_string(view.depth);
        if (!up.empty() || !down.empty()) text += "  (" + up + (up.empty() || down.empty() ? "" : " / ") + down + ")";
        const ImVec2 size = ImGui::CalcTextSize(text.c_str());
        const ImVec2 clipMax = list->GetClipRectMax();
        const ImVec2 at(canvasMin.x + Theme::dpi(8.0f), clipMax.y - size.y - pad.y * 2.0f - Theme::dpi(8.0f));
        list->AddRectFilled(at, ImVec2(at.x + size.x + pad.x * 2.0f, at.y + size.y + pad.y * 2.0f), IM_COL32(20, 20, 24, 200), Theme::dpi(4.0f));
        list->AddText(ImVec2(at.x + pad.x, at.y + pad.y), IM_COL32(235, 235, 235, 255), text.c_str());
        if (probe) UIProbe::rect("levelFrames.depth." + std::to_string(view.depth), at.x, at.y, at.x + size.x + pad.x * 2.0f, at.y + size.y + pad.y * 2.0f);
    }
}
