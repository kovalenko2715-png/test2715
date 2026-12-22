// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/ObjectPlacementTool.h"

#include "EditorHost.h"
#include "Project.h"
#include "Theme.h"
#include "command/CommandHandle.h"
#include "command/CommandHistory.h"
#include "command/type/DeleteEntityCmd.h"
#include "command/type/DuplicateEntityCmd.h"
#include "command/type/PropertyCmd.h"
#include "component/GridComponent.h"
#include "component/MeshComponent.h"
#include "component/ObjectLayerComponent.h"
#include "component/PrefabComponent.h"
#include "component/ScriptComponent.h"
#include "component/SpriteComponent.h"
#include "level/LevelQueries.h"
#include "render/SceneRender.h"
#include "sceneview/SceneViewVisibility.h"
#include "tilemap/ObjectPlacement.h"
#include "tilemap/TilemapSceneTools.h"
#include "util/Prefab.h"
#include "util/UIProbe.h"
#include "util/Util.h"
#include "window/ProjectWindow.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <set>
#include <unordered_set>

using namespace jasperengine;
using namespace jasperengine::editor;

// file-local, in a namespace of its own: unity builds merge the editor's sources
namespace jasperengine::editor::objectplacementtool {

    namespace fs = std::filesystem;
    namespace op = jasperengine::editor::objectplacement;

    ImU32 colorOf(const Vector4& color, float alpha) {
        const auto channel = [](float value) { return (int)std::clamp(value * 255.0f + 0.5f, 0.0f, 255.0f); };
        return IM_COL32(channel(color.x), channel(color.y), channel(color.z), channel(color.w * alpha));
    }

    // a plane point of an Object Layer on the view, through the layer's transform
    bool screenOf(uint32_t sceneId, SceneRender& render, Scene* scene, const op::LayerInfo& info, TilePoint point, ImVec2& out) {
        if (!levels::hasTransform(scene, info.layer)) return false;
        float local[3] = {0.0f, 0.0f, 0.0f};
        tilegrid::planeToLocal(info.spec, point, local);
        return SceneTools::worldToScreen(sceneId, render, levels::worldMatrixOf(scene, info.layer) * Vector3(local[0], local[1], local[2]), out);
    }

    // a cell's outline moved by `shift` (plane units), filled and outlined
    bool drawCell(uint32_t sceneId, SceneRender& render, ImDrawList& list, Scene* scene, const op::LayerInfo& info, CellCoord cell, TilePoint shift,
                  ImU32 outline, ImU32 fill, float thickness) {
        const TileCellPolygon polygon = tilegrid::cellPolygon(info.spec, cell);
        ImVec2 points[6];
        for (int i = 0; i < polygon.count; i++) {
            if (!screenOf(sceneId, render, scene, info, TilePoint{polygon.points[i].x + shift.x, polygon.points[i].y + shift.y}, points[i])) return false;
        }
        if (fill) list.AddConvexPolyFilled(points, polygon.count, fill);
        list.AddPolyline(points, polygon.count, outline, ImDrawFlags_Closed, thickness);
        return true;
    }

    std::string lowered(std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return text;
    }

    // the asset's path of an instance root's prefab, project-relative ("" for no instance)
    fs::path prefabOfObject(Project* project, Scene* scene, Entity entity) {
        const PrefabComponent* component = scene ? scene->findComponent<PrefabComponent>(entity) : nullptr;
        if (!component) return {};
        const fs::path resolved = project->resolvePrefabPath(component->guid, component->path);
        const fs::path path = resolved.empty() ? fs::path(component->path) : resolved;
        return (path.is_absolute() ? project->normalizeToProjectRelative(path) : path).lexically_normal();
    }

    // the Tile Palette's active Object Layer, resolved: false (and the status says why) when there is
    // none, it is in another scene's view, or (forEdit) it is locked
    bool activeLayer(uint32_t sceneId, bool forEdit, SceneProject*& sceneProject, op::LayerInfo& info, std::string& status) {
        tilemap::TilemapTools& tools = tilemap::TilemapTools::get();
        Project* project = tools.project();
        sceneProject = project ? project->getScene(tools.activeScene()) : nullptr;
        if (!sceneProject || !sceneProject->scene || !op::layerInfo(sceneProject->scene, tools.activeLayer(), info)) {
            status = "Choose an Object Layer under a Grid in the Tile Palette";
            return false;
        }
        if (sceneProject->id != sceneId) {
            status = "The active layer is in another scene: choose one of this scene in the Tile Palette";
            return false;
        }
        if (forEdit && sceneview::isPickLocked(*sceneProject, info.layer)) {
            // R100: the placement tool refuses a locked layer too
            tools.notify("Layer \"" + sceneProject->scene->getEntityName(info.layer) + "\" is locked: unlock it in the Tile Palette's layers or the Hierarchy");
            return false;
        }
        return true;
    }

    std::string problemText(const op::PixelProblem& problem) {
        return problem.kind + ": " + problem.message + (problem.fix.empty() ? std::string() : ". Fix: " + problem.fix);
    }

    void rollBack(CommandHistory* history, size_t mark) {
        bool undone = false;
        while (history->position() > mark && history->canUndo() && history->undo()) undone = true;
        if (undone) history->freeRedo();
    }

}

namespace jasperengine::editor::tilemap {

namespace fs = std::filesystem;
namespace opt = jasperengine::editor::objectplacementtool;
namespace op = jasperengine::editor::objectplacement;

ObjectBrush& ObjectBrush::get() {
    static ObjectBrush instance;
    return instance;
}

bool ObjectBrush::targetsObjects() {
    TilemapTools& tools = TilemapTools::get();
    Project* project = tools.project();
    SceneProject* sceneProject = project ? project->getScene(tools.activeScene()) : nullptr;
    return sceneProject && sceneProject->scene && tools.activeLayer() != NULL_ENTITY && sceneProject->scene->isEntityCreated(tools.activeLayer()) &&
           sceneProject->scene->findComponent<ObjectLayerComponent>(tools.activeLayer());
}

fs::path ObjectBrush::prefab() const {
    const TilemapTools& tools = TilemapTools::get();
    auto it = layerPrefabs.find({tools.activeScene(), tools.activeLayer()});
    return it != layerPrefabs.end() ? it->second : lastPrefab;
}

void ObjectBrush::choosePrefab(const fs::path& prefab, bool arm) {
    TilemapTools& tools = TilemapTools::get();
    layerPrefabs[{tools.activeScene(), tools.activeLayer()}] = prefab;
    lastPrefab = prefab;
    // a choice in the palette arms the Scene view, as a tile does
    if (arm && (!tools.isToolActive() || tools.currentTool() != TileTool::Paint)) tools.activate(TileTool::Paint);
}

void ObjectBrush::endSession() {
    chainPrevious.clear();
}

void ObjectBrush::beginDrag(uint32_t sceneId, Entity layer, Entity object, size_t mark, std::string name) {
    Project* project = TilemapTools::get().project();
    SceneProject* sceneProject = project->getScene(sceneId);
    gesture = Gesture::Drag;
    gestureScene = sceneId;
    gestureLayer = layer;
    gestureMark = mark;
    gestureName = std::move(name);
    dragged = object;
    dragStart = levels::localPositionOf(sceneProject->scene, object);
    draggedPrefab = opt::prefabOfObject(project, sceneProject->scene, object);
    op::LayerInfo info;
    lastCell = op::layerInfo(sceneProject->scene, layer, info) ? op::cellOfPosition(info.spec, dragStart) : CellCoord{};
}

void ObjectBrush::beginErase(uint32_t sceneId, Entity layer, CellCoord cell) {
    gesture = Gesture::Erase;
    gestureScene = sceneId;
    gestureLayer = layer;
    gestureMark = CommandHandle::get(sceneId)->mark();
    gestureName = "Erase Objects";
    lastCell = cell;
    eraseLine(sceneId, cell, cell);
}

void ObjectBrush::eraseLine(uint32_t sceneId, CellCoord from, CellCoord to) {
    Project* project = TilemapTools::get().project();
    SceneProject* sceneProject = project->getScene(sceneId);
    op::LayerInfo info;
    if (!sceneProject || !op::layerInfo(sceneProject->scene, gestureLayer, info)) return;
    // R98, R103: every cell of the line between two pointer samples, so a fast drag misses none
    std::vector<Entity> doomed;
    for (const CellCoord& cell : tilegrid::line(info.spec, from, to)) {
        for (Entity entity : op::objectsAt(sceneProject, gestureLayer, cell)) {
            if (std::find(doomed.begin(), doomed.end(), entity) == doomed.end()) doomed.push_back(entity);
        }
    }
    if (doomed.empty()) return;
    CommandHandle::get(sceneId)->addCommandNoMerge(new DeleteEntityCmd(project, sceneId, doomed));
    sceneProject->needUpdateRender = true;
}

SceneToolPress ObjectBrush::press(uint32_t sceneId, TileTool mode, const SceneToolEvent& event) {
    SceneProject* sceneProject = nullptr;
    op::LayerInfo info;
    TilemapTools& tools = TilemapTools::get();
    Project* project = tools.project();
    if (busy()) cancel();
    if (!opt::activeLayer(sceneId, mode != TileTool::Picker, sceneProject, info, statusText)) return SceneToolPress::Captured;
    TilePoint point;
    CellCoord cell;
    if (!op::rayToCell(sceneProject->scene, info, event.ray, point, cell)) return SceneToolPress::Captured;
    hoverValid = true;
    hoverCell = cell;
    hoverScene = sceneId;
    if (mode == TileTool::Picker) {
        pickAt(sceneId, info.layer, cell);
        // the picker hands over to Paint, as with tiles
        tools.switchTool(TileTool::Paint);
        return SceneToolPress::Captured;
    }
    if (mode == TileTool::Eraser || (mode == TileTool::Paint && event.shift)) {
        beginErase(sceneId, info.layer, cell);
        return SceneToolPress::Captured;
    }
    if (mode != TileTool::Paint) {
        tools.notify("Objects take Paint, Eraser and Picker: choose one of them for an Object Layer");
        return SceneToolPress::Captured;
    }
    CommandHistory* history = CommandHandle::get(sceneId);
    const std::vector<Entity> hits = op::objectsAt(sceneProject, info.layer, cell);
    if (event.ctrl) {
        if (hits.empty()) {
            tools.notify("Ctrl+drag duplicates the object under the pointer: there is none in this cell");
            return SceneToolPress::Captured;
        }
        const Entity source = hits.front();
        const fs::path prefab = opt::prefabOfObject(project, sceneProject->scene, source);
        const std::optional<PrefabPlacement> block = prefab.empty() ? std::nullopt : op::placementOf(project, prefab);
        if (block && block->maxPerLevel > 0 && op::limitScope(project, sceneProject, info.layer, prefab).size() >= (size_t)block->maxPerLevel) {
            // R51 applies to a duplicate: Prevent refuses, Move Existing moves the one there is
            if (block->limit == PlacementLimit::Prevent) {
                tools.notify("limit_reached: " + prefab.stem().string() + " allows " + std::to_string(block->maxPerLevel) + " per Level");
                return SceneToolPress::Captured;
            }
            beginDrag(sceneId, info.layer, source, history->mark(), "Move " + sceneProject->scene->getEntityName(source));
            return SceneToolPress::Captured;
        }
        const size_t mark = history->mark();
        auto* duplicate = new DuplicateEntityCmd(project, sceneId, {source});
        if (!history->addCommandNoMerge(duplicate) || duplicate->getCreatedRoots().empty()) {
            tools.notify("The object could not be duplicated");
            return SceneToolPress::Captured;
        }
        beginDrag(sceneId, info.layer, duplicate->getCreatedRoots().front(), mark, "Duplicate " + sceneProject->scene->getEntityName(source));
        return SceneToolPress::Captured;
    }
    if (!hits.empty()) {
        // a press on an object drags it
        beginDrag(sceneId, info.layer, hits.front(), history->mark(), "Move " + sceneProject->scene->getEntityName(hits.front()));
        return SceneToolPress::Captured;
    }
    const fs::path chosen = prefab();
    if (chosen.empty()) {
        tools.notify("Choose a prefab in the Tile Palette's Objects tab");
        return SceneToolPress::Captured;
    }
    op::PlaceRequest request;
    op::PlaceItem item;
    item.prefab = chosen;
    item.layer = info.layer;
    item.cell = cell;
    item.dropped = point;
    request.items.push_back(item);
    if (auto previous = chainPrevious.find(chosen); previous != chainPrevious.end() && previous->second.first == sceneId) request.chainFrom = previous->second.second;
    const size_t mark = history->mark();
    const op::PlaceResult placed = op::applyPlace(project, sceneId, request);
    if (!placed.ok() || placed.placed.empty()) {
        opt::rollBack(history, mark);
        tools.notify(opt::problemText(placed.error));
        return SceneToolPress::Captured;
    }
    const Entity entity = placed.placed.front().entity;
    chainPrevious[chosen] = {sceneId, entity};
    sceneProject->needUpdateRender = true;
    // the same press drags what it placed; the drag joins its undo step
    beginDrag(sceneId, info.layer, entity, mark, "Place " + chosen.stem().string());
    return SceneToolPress::Captured;
}

SceneToolPress ObjectBrush::rightPress(uint32_t sceneId, TileTool mode, const SceneToolEvent& event) {
    // R98: the paint tools erase; Select and Picker leave the button to the view
    if (mode == TileTool::Select || mode == TileTool::Picker || busy()) return SceneToolPress::NotMine;
    SceneProject* sceneProject = nullptr;
    op::LayerInfo info;
    if (!opt::activeLayer(sceneId, true, sceneProject, info, statusText)) return SceneToolPress::Captured;
    TilePoint point;
    CellCoord cell;
    if (!op::rayToCell(sceneProject->scene, info, event.ray, point, cell)) return SceneToolPress::Captured;
    beginErase(sceneId, info.layer, cell);
    return SceneToolPress::Captured;
}

void ObjectBrush::drag(uint32_t sceneId, const SceneToolEvent& event) {
    if (!busy() || sceneId != gestureScene) return;
    Project* project = TilemapTools::get().project();
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    op::LayerInfo info;
    if (!sceneProject || !op::layerInfo(sceneProject->scene, gestureLayer, info)) {
        cancel();
        return;
    }
    TilePoint point;
    CellCoord cell;
    if (!op::rayToCell(sceneProject->scene, info, event.ray, point, cell)) return;
    hoverValid = true;
    hoverCell = cell;
    hoverScene = sceneId;
    if (gesture == Gesture::Erase) {
        if (cell != lastCell) {
            eraseLine(sceneId, lastCell, cell);
            lastCell = cell;
        }
        return;
    }
    if (!levels::hasTransform(sceneProject->scene, dragged)) {
        cancel();
        return;
    }
    // the object follows the pointer by its snap rule (None: the pointer itself)
    const ObjectSnap snap = draggedPrefab.empty() ? info.snap : op::snapOf(project, draggedPrefab, info.snap);
    const Vector3 position = op::planeToPosition(info.spec, op::snapPoint(info.spec, snap, cell, point), dragStart);
    if (levels::localPositionOf(sceneProject->scene, dragged) != position) {
        levels::setLocalPosition(sceneProject->scene, dragged, position);
        sceneProject->needUpdateRender = true;
    }
    lastCell = cell;
}

void ObjectBrush::finish(uint32_t sceneId) {
    Project* project = TilemapTools::get().project();
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    CommandHistory* history = CommandHandle::get(sceneId);
    if (gesture == Gesture::Drag && sceneProject && sceneProject->scene && sceneProject->scene->isEntityCreated(dragged)) {
        const Vector3 end = levels::localPositionOf(sceneProject->scene, dragged);
        if (levels::hasTransform(sceneProject->scene, dragged) && end != dragStart) {
            // the live drag put back, then one command from where it began to where it ends
            levels::setLocalPosition(sceneProject->scene, dragged, dragStart);
            history->addCommandNoMerge(new PropertyCmd<Vector3>(project, sceneId, dragged, ComponentType::Transform, "position", end));
        }
    }
    if (history->position() > gestureMark) history->groupSince(gestureMark, gestureName);
    if (sceneProject) sceneProject->needUpdateRender = true;
    gesture = Gesture::None;
    dragged = NULL_ENTITY;
}

void ObjectBrush::release(uint32_t sceneId) {
    if (!busy() || sceneId != gestureScene) return;
    finish(sceneId);
}

bool ObjectBrush::cancel() {
    if (!busy()) return false;
    Project* project = TilemapTools::get().project();
    SceneProject* sceneProject = project ? project->getScene(gestureScene) : nullptr;
    if (gesture == Gesture::Drag && sceneProject && sceneProject->scene && sceneProject->scene->isEntityCreated(dragged)) {
        levels::setLocalPosition(sceneProject->scene, dragged, dragStart);
    }
    // a placement, a duplicate or erased objects go back with the gesture
    opt::rollBack(CommandHandle::get(gestureScene), gestureMark);
    if (sceneProject) sceneProject->needUpdateRender = true;
    gesture = Gesture::None;
    dragged = NULL_ENTITY;
    return true;
}

void ObjectBrush::hover(uint32_t sceneId, const SceneToolEvent& event) {
    SceneProject* sceneProject = nullptr;
    op::LayerInfo info;
    hoverValid = false;
    if (!opt::activeLayer(sceneId, false, sceneProject, info, statusText)) return;
    TilePoint point;
    if (!op::rayToCell(sceneProject->scene, info, event.ray, point, hoverCell)) return;
    hoverValid = true;
    hoverScene = sceneId;
    char coords[64];
    std::snprintf(coords, sizeof(coords), "Cell (%d, %d)", hoverCell.x, hoverCell.y);
    statusText = coords;
    const std::vector<Entity> hits = op::objectsAt(sceneProject, info.layer, hoverCell);
    if (!hits.empty()) statusText += " \xC2\xB7 " + sceneProject->scene->getEntityName(hits.front());
    const fs::path chosen = prefab();
    statusText += chosen.empty() ? std::string(" \xC2\xB7 choose a prefab in the Objects tab") : " \xC2\xB7 place: " + chosen.stem().string();
}

bool ObjectBrush::probe(uint32_t sceneId, Entity layer, const SceneToolEvent& event, bool& occupied, CellCoord& cell) const {
    Project* project = TilemapTools::get().project();
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    op::LayerInfo info;
    if (!sceneProject || !op::layerInfo(sceneProject->scene, layer, info)) return false;
    TilePoint point;
    if (!op::rayToCell(sceneProject->scene, info, event.ray, point, cell)) return false;
    occupied = !op::objectsAt(sceneProject, layer, cell).empty();
    return true;
}

bool ObjectBrush::pickAt(uint32_t sceneId, Entity layer, CellCoord cell) {
    Project* project = TilemapTools::get().project();
    SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
    if (!sceneProject) return false;
    for (Entity entity : op::objectsAt(sceneProject, layer, cell)) {
        const fs::path picked = opt::prefabOfObject(project, sceneProject->scene, entity);
        if (picked.empty()) continue;
        layerPrefabs[{sceneId, layer}] = picked;
        lastPrefab = picked;
        return true;
    }
    TilemapTools::get().notify("Nothing to pick here: no prefab instance stands in this cell");
    return false;
}

void ObjectBrush::drawOverlay(uint32_t sceneId, SceneRender& render, ImDrawList& list) {
    SceneProject* sceneProject = nullptr;
    op::LayerInfo info;
    std::string ignored;
    if (!opt::activeLayer(sceneId, false, sceneProject, info, ignored) || !hoverValid || hoverScene != sceneId) return;
    Project* project = TilemapTools::get().project();
    const ImU32 accent = IM_COL32(255, 196, 48, 230);
    opt::drawCell(sceneId, render, list, sceneProject->scene, info, hoverCell, TilePoint{0.0, 0.0}, accent, 0, 2.0f);
    if (busy()) return;
    // where the chosen prefab would stand, in its colour
    const fs::path chosen = prefab();
    if (chosen.empty()) return;
    const std::optional<PrefabPlacement> block = op::placementOf(project, chosen);
    const Vector4 color = block ? block->color : Vector4(1.0f, 1.0f, 1.0f, 1.0f);
    const TilePoint point = op::snapPoint(info.spec, op::snapOf(project, chosen, info.snap), hoverCell);
    ImVec2 at;
    if (!opt::screenOf(sceneId, render, sceneProject->scene, info, point, at)) return;
    const float r = Theme::dpi(5.0f);
    const ImVec2 diamond[4] = {ImVec2(at.x, at.y - r), ImVec2(at.x + r, at.y), ImVec2(at.x, at.y + r), ImVec2(at.x - r, at.y)};
    list.AddConvexPolyFilled(diamond, 4, opt::colorOf(color, 0.9f));
    list.AddPolyline(diamond, 4, IM_COL32(20, 20, 20, 220), ImDrawFlags_Closed, 1.0f);
}

// ---- the Objects tab

void ObjectBrush::drawSettings(Project* project, const fs::path& chosen) {
    const std::optional<PrefabPlacement> own = op::ownPlacementOf(project, chosen);
    const std::optional<PrefabPlacement> block = op::placementOf(project, chosen);
    if (!block) return;
    ImGui::SeparatorText(chosen.stem().string().c_str());
    if (!own) ImGui::TextDisabled("Placement from its base prefab: an edit gives this variant its own");
    PrefabPlacement edit = *block;
    bool commit = false;
    std::string error;

    // the colour: one of the palette's, a click is one undo step
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Color");
    const std::vector<Vector4>& colors = op::placementColors();
    for (size_t i = 0; i < colors.size(); i++) {
        ImGui::SameLine(0.0f, Theme::dpi(i == 0 ? 8.0f : 2.0f));
        const Vector4& color = colors[i];
        const std::string id = "##objectColor" + std::to_string(i);
        const bool current = color == edit.color;
        if (current) ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, Theme::dpi(2.0f));
        if (ImGui::ColorButton(id.c_str(), ImVec4(color.x, color.y, color.z, color.w), ImGuiColorEditFlags_NoTooltip,
                               ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight()))) {
            edit.color = color;
            commit = true;
        }
        if (current) ImGui::PopStyleVar();
    }
    ImGui::SetItemTooltip("The object's frame in the Scene view when it draws nothing");

    static const char* const kSnapNames[] = {"Layer's Snap", "Cell Center", "Cell Bottom", "Cell Corner", "None"};
    int snap = edit.snap ? (int)*edit.snap + 1 : 0;
    ImGui::SetNextItemWidth(Theme::dpi(140.0f));
    if (ImGui::Combo("Snap##objectSnap", &snap, kSnapNames, IM_ARRAYSIZE(kSnapNames))) {
        edit.snap = snap == 0 ? std::nullopt : std::optional<ObjectSnap>((ObjectSnap)(snap - 1));
        commit = true;
    }

    if (!maxHeld) heldMax = edit.maxPerLevel;
    ImGui::SetNextItemWidth(Theme::dpi(140.0f));
    ImGui::InputInt("Max Per Level##objectMax", &heldMax, 0, 0);
    maxHeld = ImGui::IsItemActive();
    heldMax = std::max(heldMax, 0);
    if (ImGui::IsItemDeactivatedAfterEdit() && heldMax != edit.maxPerLevel) {
        edit.maxPerLevel = heldMax;
        commit = true;
    }
    ImGui::SetItemTooltip("Instances allowed in one Level (in the scene without a Level); 0: no limit");

    static const char* const kLimitNames[] = {"Move Existing", "Prevent"};
    int limit = (int)edit.limit;
    ImGui::SetNextItemWidth(Theme::dpi(140.0f));
    if (ImGui::Combo("Limit##objectLimit", &limit, kLimitNames, IM_ARRAYSIZE(kLimitNames))) {
        edit.limit = (PlacementLimit)limit;
        commit = true;
    }
    ImGui::SetItemTooltip("Past Max Per Level: move the one placed already, or refuse");

    // R52: an entity reference property of the prefab's scripts
    std::vector<std::string> references{""};
    if (Prefab* asset = project->loadPrefabAsset(chosen); asset && asset->registry && asset->root != NULL_ENTITY) {
        if (const ScriptComponent* scripts = asset->registry->findComponent<ScriptComponent>(asset->root)) {
            for (const ScriptEntry& entry : scripts->scripts) {
                for (const ScriptProperty& property : entry.properties) {
                    if (property.type == ScriptPropertyType::EntityReference) references.push_back(property.name);
                }
            }
        }
    }
    ImGui::SetNextItemWidth(Theme::dpi(140.0f));
    if (ImGui::BeginCombo("Chain##objectChain", edit.chain.empty() ? "None" : edit.chain.c_str())) {
        for (const std::string& name : references) {
            if (ImGui::Selectable(name.empty() ? "None" : name.c_str(), name == edit.chain)) {
                edit.chain = name;
                commit = true;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("While placing, each new instance is set on this property of the one placed before");

    if (own && ImGui::Button("Remove from Objects##objectRemove")) {
        if (!op::setPlacement(project, chosen, std::nullopt, "Remove Placement " + chosen.stem().string(), error)) {
            TilemapTools::get().notify(error);
        }
        listDirty = true;
        return;
    }
    if (commit && edit != *block && !op::setPlacement(project, chosen, edit, "Set Placement " + chosen.stem().string(), error)) {
        TilemapTools::get().notify(error);
    }
}

void ObjectBrush::drawTab(Project* project) {
    TilemapTools& tools = TilemapTools::get();
    if (!project) return;
    const double now = ImGui::GetTime();
    if (listDirty || listedAt < 0.0 || now - listedAt > 2.0) {
        listed = op::placeablePrefabs(project);
        listedAt = now;
        listDirty = false;
    }
    if (!tools.statusLine().empty()) ImGui::TextDisabled("%s", tools.statusLine().c_str());
    ImGui::SetNextItemWidth(Theme::dpi(180.0f));
    ImGui::InputTextWithHint("##objectFilter", "Filter", filter, sizeof(filter));
    const std::string wanted = opt::lowered(filter);
    const fs::path chosen = prefab();
    ProjectWindow* projectWindow = getEditorHost().getProjectWindow();
    const float thumb = Theme::dpi(32.0f);

    ImGui::BeginChild("##objectPrefabs", ImVec2(0.0f, Theme::dpi(170.0f)), ImGuiChildFlags_Borders);
    size_t shown = 0;
    for (const fs::path& path : listed) {
        const std::string stem = path.stem().string();
        if (!wanted.empty() && opt::lowered(stem).find(wanted) == std::string::npos) continue;
        shown++;
        const std::optional<PrefabPlacement> block = op::placementOf(project, path);
        const Vector4 color = block ? block->color : Vector4(1.0f, 1.0f, 1.0f, 1.0f);
        ImGui::PushID(path.generic_string().c_str());
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImDrawList* list = ImGui::GetWindowDrawList();
        int width = 0, height = 0;
        const ImTextureID texture = projectWindow ? projectWindow->getAssetThumbnail(project->getProjectPath() / path, width, height) : ImTextureID{};
        if (texture) list->AddImage(texture, at, ImVec2(at.x + thumb, at.y + thumb));
        else list->AddRectFilled(at, ImVec2(at.x + thumb, at.y + thumb), IM_COL32(48, 50, 56, 255));
        // its colour as a band under the thumbnail
        list->AddRectFilled(ImVec2(at.x, at.y + thumb - Theme::dpi(5.0f)), ImVec2(at.x + thumb, at.y + thumb), opt::colorOf(color, 1.0f));
        ImGui::Dummy(ImVec2(thumb, thumb));
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        const std::string label = stem + "##objectPrefab." + stem;
        if (ImGui::Selectable(label.c_str(), chosen == path, 0, ImVec2(0.0f, thumb))) choosePrefab(path, true);
        ImGui::SetItemTooltip("%s", path.generic_string().c_str());
        if (UIProbe::enabled()) {
            const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            UIProbe::rect("objects.prefab." + stem, min.x, min.y, max.x, max.y);
        }
        ImGui::PopID();
    }
    if (shown == 0) {
        ImGui::TextWrapped("%s", listed.empty() ? "Drag a prefab here from the Project window to place it with the Paint tool."
                                                : "No prefab matches the filter.");
    }
    ImGui::EndChild();
    // R112: a prefab dragged in gets a placement block with the defaults, and is chosen
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("resource_files")) {
            for (const std::string& file : Util::getStringsFromPayload(payload)) {
                if (!Util::isPrefabFile(file)) continue;
                const fs::path relative = project->normalizeToProjectRelative(file).lexically_normal();
                std::string error;
                if (!op::placementOf(project, relative) &&
                    !op::setPlacement(project, relative, op::defaultPlacement(relative), "Add Placement " + relative.stem().string(), error)) {
                    tools.notify(error);
                    continue;
                }
                choosePrefab(relative, true);
            }
            listDirty = true;
        }
        ImGui::EndDragDropTarget();
    }
    if (!chosen.empty() && op::placementOf(project, chosen)) drawSettings(project, chosen);
}

// ---- the frames of objects that draw nothing

void drawObjectFrames(Project* project, SceneProject& sceneProject, const ImVec2& canvasMin, const ImVec2& engineScale) {
    Scene* scene = sceneProject.scene;
    if (!project || !scene || !sceneProject.sceneRender) return;
    auto layers = scene->getComponentArray<ObjectLayerComponent>();
    // R91: a scene with no Object Layer pays for this one look
    if (layers->size() == 0) return;
    SceneTools::setCanvas(sceneProject.id, canvasMin, engineScale);
    ImDrawList* list = ImGui::GetWindowDrawList();
    // what draws something: a sprite or a mesh, and every GameObject above one
    std::unordered_set<Entity> drawing;
    bool drawingKnown = false;
    const auto markDrawing = [&]() {
        const auto mark = [&](Entity entity) {
            for (size_t depth = 0; entity != NULL_ENTITY && depth < 1024 && drawing.insert(entity).second; depth++) {
                entity = levels::parentOf(scene, entity);
            }
        };
        auto sprites = scene->getComponentArray<SpriteComponent>();
        for (size_t i = 0; i < sprites->size(); i++) mark(sprites->getEntity(i));
        auto meshes = scene->getComponentArray<MeshComponent>();
        for (size_t i = 0; i < meshes->size(); i++) mark(meshes->getEntity(i));
        drawingKnown = true;
    };
    size_t frames = 0;
    for (size_t i = 0; i < layers->size(); i++) {
        const Entity layer = layers->getEntity(i);
        objectplacement::LayerInfo info;
        if (!objectplacement::layerInfo(scene, layer, info) || sceneview::isHidden(sceneProject, layer)) continue;
        for (const objectplacement::PlacedObjectInfo& object : objectplacement::objectsOf(&sceneProject, layer)) {
            if (object.prefab.empty()) continue;
            const std::optional<PrefabPlacement> block = objectplacement::placementOf(project, object.prefab);
            if (!block) continue;
            if (!drawingKnown) markDrawing();
            if (drawing.count(object.entity)) continue;
            // the cell's outline moved with the object: around its snap point, or centred on it (None)
            const ObjectSnap snap = objectplacement::snapOf(project, object.prefab, info.snap);
            const TilePoint at = objectplacement::positionToPlane(info.spec, levels::localPositionOf(scene, object.entity));
            const TilePoint anchor = snap == ObjectSnap::None ? tilegrid::cellCenter(info.spec, object.cell) : objectplacement::snapPoint(info.spec, snap, object.cell);
            if (opt::drawCell(sceneProject.id, *sceneProject.sceneRender, *list, scene, info, object.cell, TilePoint{at.x - anchor.x, at.y - anchor.y},
                         opt::colorOf(block->color, 1.0f), opt::colorOf(block->color, 0.3f), Theme::dpi(2.0f))) {
                frames++;
            }
        }
    }
    if (UIProbe::enabled() && frames > 0) {
        // the UI tests read how many frames the view drew (a name, as the probe holds rects)
        const ImVec2 corner = list->GetClipRectMin();
        UIProbe::rect("objects.frames." + std::to_string(frames), corner.x + 1.0f, corner.y + 1.0f, corner.x + 2.0f, corner.y + 2.0f);
    }
}

// ---- the Scene view's prefab drop

Entity objectDropLayer(Project* project, SceneProject* sceneProject) {
    if (!project || !sceneProject || !sceneProject->scene) return NULL_ENTITY;
    Scene* scene = sceneProject->scene;
    TilemapTools& tools = TilemapTools::get();
    objectplacement::LayerInfo info;
    if (tools.activeScene() == sceneProject->id && objectplacement::layerInfo(scene, tools.activeLayer(), info)) return info.layer;
    const std::vector<Entity> selected = project->getSelectedEntities(sceneProject->id);
    if (selected.empty() || !scene->isEntityCreated(selected.front())) return NULL_ENTITY;
    if (objectplacement::layerInfo(scene, selected.front(), info)) return info.layer;
    Entity grid = NULL_ENTITY;
    for (Entity at = selected.front(); at != NULL_ENTITY;) {
        if (scene->findComponent<GridComponent>(at)) {
            grid = at;
            break;
        }
        at = levels::parentOf(scene, at);
    }
    if (grid == NULL_ENTITY) return NULL_ENTITY;
    for (Entity entity : sceneProject->entities) {
        if (levels::parentOf(scene, entity) == grid && scene->findComponent<ObjectLayerComponent>(entity)) return entity;
    }
    return NULL_ENTITY;
}

bool objectDropPosition(Project* project, SceneProject* sceneProject, Entity layer, const Ray& ray, const fs::path& prefab, Vector3& world) {
    objectplacement::LayerInfo info;
    if (!sceneProject || !objectplacement::layerInfo(sceneProject->scene, layer, info)) return false;
    TilePoint point;
    CellCoord cell;
    if (!objectplacement::rayToCell(sceneProject->scene, info, ray, point, cell)) return false;
    const TilePoint at = objectplacement::snapPoint(info.spec, objectplacement::snapOf(project, prefab, info.snap), cell, point);
    world = levels::worldMatrixOf(sceneProject->scene, layer) * objectplacement::planeToPosition(info.spec, at, Vector3(0.0f, 0.0f, 0.0f));
    return true;
}

bool objectDrop(Project* project, SceneProject* sceneProject, Entity layer, const Ray& ray, const std::vector<fs::path>& prefabs) {
    objectplacement::LayerInfo info;
    if (!sceneProject || !objectplacement::layerInfo(sceneProject->scene, layer, info)) return false;
    TilePoint point;
    CellCoord cell;
    if (!objectplacement::rayToCell(sceneProject->scene, info, ray, point, cell)) return false;
    if (sceneview::isPickLocked(*sceneProject, layer)) {
        TilemapTools::get().notify("Layer \"" + sceneProject->scene->getEntityName(layer) + "\" is locked: unlock it in the Tile Palette's layers or the Hierarchy");
        return false;
    }
    objectplacement::PlaceRequest request;
    for (const fs::path& prefab : prefabs) {
        objectplacement::PlaceItem item;
        item.prefab = prefab;
        item.layer = layer;
        item.cell = cell;
        item.dropped = point;
        request.items.push_back(item);
    }
    const objectplacement::PlaceResult placed = objectplacement::place(project, sceneProject->id, request);
    if (!placed.ok()) {
        TilemapTools::get().notify(opt::problemText(placed.error));
        return false;
    }
    if (!placed.placed.empty()) project->setSelectedEntity(sceneProject->id, placed.placed.back().entity);
    sceneProject->needUpdateRender = true;
    return true;
}

}  // namespace jasperengine::editor::tilemap
