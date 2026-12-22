// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "subsystem/LevelWorldSystem.h"

#include "Scene.h"
#include "component/CameraFollowComponent.h"
#include "component/LevelComponent.h"
#include "component/LevelWorldComponent.h"
#include "component/Transform.h"
#include "level/LevelQueries.h"
#include "object/level/WorldLevel.h"

#include <algorithm>

using namespace jasperengine;

namespace {

    // Camera Follow's bounds on z when a Level sets them and it had none: no limit along the view
    constexpr float kLevelCameraDepthLimit = 1.0e9f;

    bool levelWorldFollows(LevelWorldComponent& world) {
        return world.streaming == LevelStreaming::Neighbours || world.confineCamera || world.onLevelEntered.hasSubscribers() ||
               world.onLevelActivated.hasSubscribers() || world.onLevelDeactivated.hasSubscribers();
    }

    bool levelWorldContains(const std::vector<Entity>& list, Entity entity) {
        return std::find(list.begin(), list.end(), entity) != list.end();
    }

    // a focus is a descendant of the Level (or the Level itself)
    bool levelHoldsFocus(Scene* scene, Entity level, const std::vector<Entity>& focuses) {
        for (Entity focus : focuses) {
            if (focus == level || scene->isParentOf(level, focus)) return true;
        }
        return false;
    }

}

LevelWorldSystem::LevelWorldSystem(Scene* scene): SubSystem(scene){
    signature.set(scene->getComponentId<LevelWorldComponent>());
    declareNoHookTypes();
}

void LevelWorldSystem::load(){
}

void LevelWorldSystem::draw(){
}

void LevelWorldSystem::destroy(){
}

void LevelWorldSystem::update(double dt){
    (void)dt;
    if (paused) return;
    auto worlds = scene->getComponentArray<LevelWorldComponent>();
    if (worlds->size() == 0) return;
    const size_t levelCount = scene->getComponentArray<LevelComponent>()->size();
    // by entity: an event's subscriber may add or remove Level Worlds
    std::vector<Entity> entities;
    entities.reserve(worlds->size());
    for (size_t i = 0; i < worlds->size(); i++) entities.push_back(worlds->getEntity(i));
    for (Entity entity : entities) {
        if (LevelWorldComponent* world = scene->findComponent<LevelWorldComponent>(entity)) updateWorld(entity, *world, levelCount);
    }
}

void LevelWorldSystem::updateWorld(Entity worldEntity, LevelWorldComponent& world, size_t levelCount){
    if (!levelWorldFollows(world) || !scene->isEntityActiveInHierarchy(worldEntity)) {
        // R91: nothing per frame; what streaming deactivated before it was turned off comes back
        if (!world.deactivated.empty()) restoreWorld(worldEntity, world, true);
        world.lastWork = 0;
        world.focusLevels.clear();
        world.currentLevel = NULL_ENTITY;
        return;
    }
    followedUpdates++;
    // the Levels are found again only when something may have changed them (R93: a frame where
    // no focus changes Level reads the focuses and their Levels' rectangles, nothing else)
    const bool changed = world.dirty || levelCount != world.seenLevels || world.lastWork == 0;
    if (changed) world.levels = levels::levelsOf(scene, worldEntity);
    const std::vector<Entity> focuses = levels::focusesOf(scene, world);
    std::vector<Entity> focusLevels(focuses.size(), NULL_ENTITY);
    for (size_t i = 0; i < focuses.size(); i++) {
        const Entity previous = i < world.focusLevels.size() ? world.focusLevels[i] : NULL_ENTITY;
        focusLevels[i] = levels::focusLevel(scene, worldEntity, world.levels, focuses[i], previous);
    }
    world.lastWork = 1;
    if (!changed && focusLevels == world.focusLevels) return;
    const std::vector<Entity> levelEntities = world.levels;
    evaluateWorld(worldEntity, world, levelEntities, focusLevels, levelCount);
}

void LevelWorldSystem::evaluateWorld(Entity worldEntity, LevelWorldComponent& world, const std::vector<Entity>& levelEntities,
                                     const std::vector<Entity>& focusLevels, size_t levelCount){
    evaluations++;
    const std::vector<Entity> focuses = levels::focusesOf(scene, world);
    std::vector<Entity> activated;
    std::vector<Entity> deactivated;

    if (world.streaming == LevelStreaming::Neighbours) {
        const std::vector<levels::LevelBox> boxes = levels::worldBoxes(scene, levelEntities);
        std::vector<size_t> starts;
        for (Entity level : focusLevels) {
            const auto it = std::find(levelEntities.begin(), levelEntities.end(), level);
            if (it != levelEntities.end()) starts.push_back(static_cast<size_t>(it - levelEntities.begin()));
        }
        const std::vector<size_t> keep = levels::withinSteps(boxes, starts, std::max(0, world.neighbourSteps));
        std::vector<bool> kept(levelEntities.size(), false);
        for (size_t index : keep) kept[index] = true;
        for (size_t i = 0; i < levelEntities.size(); i++) {
            const Entity level = levelEntities[i];
            if (kept[i]) {
                // only what this World deactivated: a Level saved inactive is never activated
                if (levelWorldContains(world.deactivated, level)) {
                    scene->setEntityActive(level, true);
                    world.deactivated.erase(std::remove(world.deactivated.begin(), world.deactivated.end(), level), world.deactivated.end());
                    activated.push_back(level);
                }
            } else if (scene->isEntityActive(level) && !levelHoldsFocus(scene, level, focuses)) {
                scene->setEntityActive(level, false);
                world.deactivated.push_back(level);
                deactivated.push_back(level);
            }
        }
        // a Level that left the World (destroyed, moved under another parent) is not ours any more
        world.deactivated.erase(std::remove_if(world.deactivated.begin(), world.deactivated.end(), [&](Entity level) {
            return !levelWorldContains(levelEntities, level);
        }), world.deactivated.end());
    } else if (!world.deactivated.empty()) {
        for (Entity level : world.deactivated) {
            if (scene->isEntityCreated(level)) {
                scene->setEntityActive(level, true);
                activated.push_back(level);
            }
        }
        world.deactivated.clear();
    }

    world.focusLevels = focusLevels;
    world.seenLevels = levelCount;
    world.dirty = false;
    world.lastWork = 2;
    const Entity current = focusLevels.empty() ? NULL_ENTITY : focusLevels.front();
    world.currentLevel = current;
    Entity previous = NULL_ENTITY;
    bool entered = false;
    if (current != NULL_ENTITY && current != world.enteredLevel) {
        previous = world.enteredLevel;
        world.enteredLevel = current;
        entered = true;
        if (world.confineCamera) confineCamera(focuses, current);
    }

    // the events last, by entity: a subscriber may change the World or remove it
    for (Entity level : activated) {
        if (LevelWorldComponent* now = scene->findComponent<LevelWorldComponent>(worldEntity)) now->onLevelActivated.call(WorldLevel(scene, level));
    }
    for (Entity level : deactivated) {
        if (LevelWorldComponent* now = scene->findComponent<LevelWorldComponent>(worldEntity)) now->onLevelDeactivated.call(WorldLevel(scene, level));
    }
    if (entered) {
        if (LevelWorldComponent* now = scene->findComponent<LevelWorldComponent>(worldEntity)) {
            now->onLevelEntered.call(WorldLevel(scene, current), WorldLevel(scene, previous));
        }
    }
}

void LevelWorldSystem::restoreWorld(Entity worldEntity, LevelWorldComponent& world, bool events){
    std::vector<Entity> activated;
    for (Entity level : world.deactivated) {
        if (scene->isEntityCreated(level)) {
            scene->setEntityActive(level, true);
            activated.push_back(level);
        }
    }
    world.deactivated.clear();
    if (!events) return;
    for (Entity level : activated) {
        if (LevelWorldComponent* now = scene->findComponent<LevelWorldComponent>(worldEntity)) now->onLevelActivated.call(WorldLevel(scene, level));
    }
}

void LevelWorldSystem::confineCamera(const std::vector<Entity>& focuses, Entity level){
    // R62: the main camera's Camera Follow, else one following the first focus
    CameraFollowComponent* follow = nullptr;
    const Entity camera = scene->getCamera();
    if (camera != NULL_ENTITY) follow = scene->findComponent<CameraFollowComponent>(camera);
    if (!follow && !focuses.empty()) {
        auto follows = scene->getComponentArray<CameraFollowComponent>();
        for (size_t i = 0; i < follows->size() && !follow; i++) {
            if (follows->getComponentFromIndex(i).target == focuses.front()) follow = &follows->getComponentFromIndex(i);
        }
    }
    if (!follow) return;
    const levels::LevelBox box = levels::worldBox(scene, level);
    if (!follow->useBounds) {
        follow->boundsMin.z = -kLevelCameraDepthLimit;
        follow->boundsMax.z = kLevelCameraDepthLimit;
    }
    follow->useBounds = true;
    follow->boundsMin.x = box.x;
    follow->boundsMin.y = box.y;
    follow->boundsMax.x = box.right();
    follow->boundsMax.y = box.top();
}

void LevelWorldSystem::clearSubscriptions(){
    auto worlds = scene->getComponentArray<LevelWorldComponent>();
    for (size_t i = 0; i < worlds->size(); i++) {
        LevelWorldComponent& world = worlds->getComponentFromIndex(i);
        world.forEachEvent([](auto& event) { event.clear(); });
        restoreWorld(worlds->getEntity(i), world, false);
        world.addedFocus.clear();
        world.removedFocus.clear();
        world.focusLevels.clear();
        world.levels.clear();
        world.currentLevel = NULL_ENTITY;
        world.enteredLevel = NULL_ENTITY;
        world.seenLevels = 0;
        world.dirty = true;
        world.lastWork = 0;
    }
}
