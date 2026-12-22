// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/LevelEdit.h"

#include "Project.h"
#include "command/CommandHandle.h"
#include "command/type/CreateEntityCmd.h"
#include "command/type/MoveEntityOrderCmd.h"
#include "command/type/PropertyCmd.h"
#include "component/GridComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "level/LevelQueries.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;

namespace {

    Scene* levelEditScene(editor::Project* project, uint32_t sceneId) {
        editor::SceneProject* sceneProject = project ? project->getScene(sceneId) : nullptr;
        return sceneProject ? sceneProject->scene : nullptr;
    }

    bool levelEditSameCorner(const levels::LevelBox& a, const levels::LevelBox& b) {
        return a.x == b.x && a.y == b.y;
    }

    bool levelEditSameSize(const levels::LevelBox& a, const levels::LevelBox& b) {
        return a.width == b.width && a.height == b.height;
    }

    // the step so far taken back: the commands since `mark` grouped, then undone
    void levelEditRollBack(editor::CommandHistory* history, size_t mark) {
        if (history->position() == mark) return;
        history->groupSince(mark);
        history->undo();
    }

    // a Level's local position moved to the box's corner (its z kept), one undoable value
    bool levelEditMove(editor::Project* project, uint32_t sceneId, editor::CommandHistory* history, Scene* scene, Entity level,
                       const levels::LevelBox& box) {
        if (!levels::hasTransform(scene, level)) return false;
        auto* move = new editor::PropertyCmd<Vector3>(project, sceneId, level, editor::ComponentType::Transform, "position",
                                                      Vector3(box.x, box.y, levels::localPositionOf(scene, level).z));
        return history->addCommandNoMerge(move);
    }

}

editor::leveledit::LevelPlan editor::leveledit::planLevel(Project* project, uint32_t sceneId, Entity parent, const NewLevel& level) {
    LevelPlan plan;
    Scene* scene = levelEditScene(project, sceneId);
    if (!scene) {
        plan.error = "no such scene";
        return plan;
    }
    if (level.size.x <= 0.0f || level.size.y <= 0.0f || !std::isfinite(level.size.x) || !std::isfinite(level.size.y)) {
        plan.error = "a Level's size is positive in both directions";
        return plan;
    }
    if (level.beside != NULL_ENTITY) {
        if (!scene->isEntityCreated(level.beside) || !scene->findComponent<LevelComponent>(level.beside) || !levels::hasTransform(scene, level.beside)) {
            plan.error = "the GameObject to place beside is no Level";
            return plan;
        }
        parent = levels::parentOf(scene, level.beside);
    } else if (parent != NULL_ENTITY && (!scene->isEntityCreated(parent) || !levels::hasTransform(scene, parent))) {
        plan.error = "the parent is no GameObject with a Transform";
        return plan;
    }
    plan.parent = parent;
    plan.levels = levels::levelsOf(scene, parent);
    const std::vector<levels::LevelBox> boxes = levels::localBoxes(scene, plan.levels);
    const levels::LayoutSettings settings = levels::layoutOf(scene, parent);
    levels::LevelPlacement placement;
    if (level.beside != NULL_ENTITY) {
        const size_t beside = static_cast<size_t>(std::find(plan.levels.begin(), plan.levels.end(), level.beside) - plan.levels.begin());
        if (!levels::placeBeside(boxes, level.size, beside, level.side, settings, placement, plan.error)) return plan;
    } else {
        placement = levels::placeAt(boxes, level.size, level.at, level.depth, settings);
    }
    plan.box = placement.box;
    plan.index = placement.index;
    plan.boxes = placement.boxes;
    plan.overlaps = placement.overlaps;
    plan.name = level.name.empty() ? "Level " + std::to_string(plan.levels.size() + 1) : level.name;
    plan.color = level.color ? *level.color : levels::newLevelColor(scene);
    return plan;
}

editor::leveledit::LevelPlan editor::leveledit::createLevel(Project* project, uint32_t sceneId, Entity parent, const NewLevel& level) {
    LevelPlan plan = planLevel(project, sceneId, parent, level);
    if (!plan.error.empty()) return plan;
    Scene* scene = levelEditScene(project, sceneId);
    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t mark = history->mark();

    auto* create = new CreateEntityCmd(project, sceneId, plan.name, EntityCreationType::LEVEL, plan.parent, level.addToPrefab);
    create->addProperty<Vector3>(ComponentType::Transform, "position", Vector3(plan.box.x, plan.box.y, 0.0f));
    create->addProperty<Vector2>(ComponentType::LevelComponent, "size", Vector2(plan.box.width, plan.box.height));
    create->addProperty<int>(ComponentType::LevelComponent, "depth", plan.box.depth);
    create->addProperty<Vector4>(ComponentType::LevelComponent, "color", plan.color);
    create->setDescription("Create Level");
    if (!history->addCommandNoMerge(create)) {
        plan.error = "the Level could not be created";
        return plan;
    }
    plan.entity = create->getEntity();
    // a new GameObject comes last among its siblings: before the Level it now precedes
    if (plan.index < plan.levels.size() &&
            !history->addCommandNoMerge(new MoveEntityOrderCmd(project, sceneId, plan.entity, plan.levels[plan.index], InsertionType::BEFORE))) {
        levelEditRollBack(history, mark);
        plan.error = "the new Level could not take its place among the Levels";
        plan.entity = NULL_ENTITY;
        return plan;
    }
    // the layout rule moves the Levels after it (Horizontal, Vertical)
    for (size_t k = 0; k < plan.boxes.size(); k++) {
        if (k == plan.index) continue;
        const Entity existing = plan.levels[k < plan.index ? k : k - 1];
        if (levelEditSameCorner(levels::localBox(scene, existing), plan.boxes[k])) continue;
        if (!levelEditMove(project, sceneId, history, scene, existing, plan.boxes[k])) {
            levelEditRollBack(history, mark);
            plan.error = "a Level the layout moves could not be moved";
            plan.entity = NULL_ENTITY;
            return plan;
        }
    }
    history->groupSince(mark, "Create Level");
    return plan;
}

editor::leveledit::LevelPlan editor::leveledit::planLevelRect(Project* project, uint32_t sceneId, Entity level, Vector2 corner, Vector2 size) {
    LevelPlan plan;
    Scene* scene = levelEditScene(project, sceneId);
    if (!scene || !scene->isEntityCreated(level) || !scene->findComponent<LevelComponent>(level) || !levels::hasTransform(scene, level)) {
        plan.error = "the GameObject is no Level";
        return plan;
    }
    if (size.x <= 0.0f || size.y <= 0.0f || !std::isfinite(size.x) || !std::isfinite(size.y) || !std::isfinite(corner.x) || !std::isfinite(corner.y)) {
        plan.error = "a Level's size is positive in both directions and its corner finite";
        return plan;
    }
    plan.entity = level;
    plan.parent = levels::parentOf(scene, level);
    plan.name = scene->getEntityName(level);
    plan.levels = levels::levelsOf(scene, plan.parent);
    const size_t index = static_cast<size_t>(std::find(plan.levels.begin(), plan.levels.end(), level) - plan.levels.begin());
    const std::vector<levels::LevelBox> boxes = levels::localBoxes(scene, plan.levels);
    const levels::LevelBox requested{corner.x, corner.y, size.x, size.y, boxes[index].depth};
    const levels::LayoutChange change = levels::setRect(boxes, index, requested, levels::layoutOf(scene, plan.parent));
    plan.order = change.order;
    plan.boxes = change.boxes;
    plan.index = change.index;
    plan.box = change.boxes[change.index];
    plan.color = scene->getComponent<LevelComponent>(level).color;
    plan.overlaps = levels::overlapsAny(change.boxes, plan.box, change.index);
    plan.unchanged = true;
    for (size_t k = 0; k < change.order.size(); k++) {
        if (change.order[k] != k || change.boxes[k] != boxes[change.order[k]]) plan.unchanged = false;
    }
    return plan;
}

editor::leveledit::LevelPlan editor::leveledit::setLevelRect(Project* project, uint32_t sceneId, Entity level, Vector2 corner, Vector2 size) {
    LevelPlan plan = planLevelRect(project, sceneId, level, corner, size);
    if (!plan.error.empty() || plan.unchanged) return plan;
    Scene* scene = levelEditScene(project, sceneId);
    bool reorder = false;
    for (size_t k = 0; k < plan.order.size(); k++) reorder = reorder || plan.order[k] != k;
    if (reorder) {
        const std::string blocked = MoveEntityOrderCmd::getPrefabRestructureBlock(project, sceneId, level);
        if (!blocked.empty()) {
            plan.error = blocked;
            return plan;
        }
    }
    const bool resized = !levelEditSameSize(levels::localBox(scene, level), plan.box);
    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t mark = history->mark();
    bool ok = true;
    if (reorder) {
        // R56: dropped between two Levels of a linear layout, it goes there among its siblings
        const bool hasNext = plan.index + 1 < plan.order.size();
        const Entity anchor = plan.levels[plan.order[hasNext ? plan.index + 1 : plan.index - 1]];
        ok = history->addCommandNoMerge(new MoveEntityOrderCmd(project, sceneId, level, anchor, hasNext ? InsertionType::BEFORE : InsertionType::AFTER));
    }
    for (size_t k = 0; ok && k < plan.order.size(); k++) {
        const Entity entity = plan.levels[plan.order[k]];
        const levels::LevelBox current = levels::localBox(scene, entity);
        if (!levelEditSameCorner(current, plan.boxes[k])) ok = levelEditMove(project, sceneId, history, scene, entity, plan.boxes[k]);
        if (ok && entity == level && !levelEditSameSize(current, plan.boxes[k])) {
            ok = history->addCommandNoMerge(new PropertyCmd<Vector2>(project, sceneId, level, ComponentType::LevelComponent, "size",
                                                                     Vector2(plan.boxes[k].width, plan.boxes[k].height)));
        }
    }
    if (!ok) {
        levelEditRollBack(history, mark);
        plan.error = "the Level could not be moved";
        return plan;
    }
    history->groupSince(mark, resized ? "Resize Level" : "Move Level");
    return plan;
}

Entity editor::leveledit::createLevelWorld(Project* project, uint32_t sceneId, Entity parent, bool addToPrefab) {
    if (!levelEditScene(project, sceneId)) return NULL_ENTITY;
    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t mark = history->mark();
    auto* create = new CreateEntityCmd(project, sceneId, "Level World", EntityCreationType::LEVEL_WORLD, parent, addToPrefab);
    if (!history->addCommandNoMerge(create)) return NULL_ENTITY;
    const Entity world = create->getEntity();
    NewLevel first;
    first.addToPrefab = addToPrefab;
    if (!createLevel(project, sceneId, world, first).error.empty()) {
        levelEditRollBack(history, mark);
        return NULL_ENTITY;
    }
    // the selection in the step too (a selection change after it would be a step of its own)
    project->setSelectedEntity(sceneId, world);
    history->groupSince(mark, "Create Level World");
    return world;
}

Entity editor::leveledit::createObjectLayer(Project* project, uint32_t sceneId, Entity parent, bool addToPrefab) {
    Scene* scene = levelEditScene(project, sceneId);
    if (!scene) return NULL_ENTITY;
    // R48: an Object Layer is a child of a Grid: the GameObject's own, or the nearest above it
    Entity grid = NULL_ENTITY;
    for (Entity at = parent; at != NULL_ENTITY && scene->isEntityCreated(at);) {
        if (scene->findComponent<GridComponent>(at)) {
            grid = at;
            break;
        }
        at = levels::parentOf(scene, at);
    }
    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t mark = history->mark();
    if (grid == NULL_ENTITY) {
        auto* createGrid = new CreateEntityCmd(project, sceneId, "Grid", EntityCreationType::TILEMAP_GRID, parent, addToPrefab);
        if (!history->addCommandNoMerge(createGrid)) return NULL_ENTITY;
        grid = createGrid->getEntity();
    }
    auto* createLayer = new CreateEntityCmd(project, sceneId, "Objects", EntityCreationType::OBJECT_LAYER, grid, addToPrefab);
    if (!history->addCommandNoMerge(createLayer)) {
        levelEditRollBack(history, mark);
        return NULL_ENTITY;
    }
    history->groupSince(mark, "Create Object Layer");
    return createLayer->getEntity();
}

Entity editor::leveledit::createLevelFromMenu(Project* project, uint32_t sceneId, Entity selected, bool addToPrefab) {
    Scene* scene = levelEditScene(project, sceneId);
    if (!scene) return NULL_ENTITY;
    if (selected != NULL_ENTITY && !scene->isEntityCreated(selected)) selected = NULL_ENTITY;
    NewLevel level;
    level.addToPrefab = addToPrefab;
    Entity parent = selected;
    Entity neighbour = NULL_ENTITY;
    if (selected != NULL_ENTITY && scene->findComponent<LevelComponent>(selected) && !scene->findComponent<LevelWorldComponent>(selected)) {
        parent = levels::parentOf(scene, selected);
        neighbour = selected;
    } else {
        const std::vector<Entity> siblings = levels::levelsOf(scene, parent);
        if (parent != NULL_ENTITY && !siblings.empty()) neighbour = siblings.back();
    }
    const levels::LayoutSettings settings = levels::layoutOf(scene, parent);
    if (neighbour != NULL_ENTITY) {
        const levels::LevelBox box = levels::localBox(scene, neighbour);
        level.size = Vector2(box.width, box.height);
        level.beside = neighbour;
        level.side = settings.layout == LevelLayout::Vertical ? levels::LevelSide::South : levels::LevelSide::East;
    }
    if (settings.layout == LevelLayout::Grid && settings.cellSize.x > 0.0f && settings.cellSize.y > 0.0f && neighbour == NULL_ENTITY) {
        level.size = settings.cellSize;
    }
    CommandHistory* history = CommandHandle::get(sceneId);
    const size_t mark = history->mark();
    const LevelPlan plan = createLevel(project, sceneId, parent, level);
    if (!plan.error.empty()) return NULL_ENTITY;
    project->setSelectedEntity(sceneId, plan.entity);
    history->groupSince(mark, "Create Level");
    return plan.entity;
}
