// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "object/level/LevelWorld.h"

#include "component/LevelWorldComponent.h"
#include "component/Transform.h"
#include "level/LevelQueries.h"

#include <algorithm>

using namespace jasperengine;

LevelWorld::LevelWorld(Scene* scene): GameObject(scene){
    addComponent<LevelWorldComponent>(LevelWorldComponent());
}

LevelWorld::LevelWorld(Scene* scene, Entity entity): GameObject(scene, entity){
}

LevelWorld::~LevelWorld(){
}

LevelWorld::LevelWorld(const LevelWorld& rhs) = default;
LevelWorld& LevelWorld::operator=(const LevelWorld& rhs) = default;
LevelWorld::LevelWorld(LevelWorld&& rhs) noexcept = default;
LevelWorld& LevelWorld::operator=(LevelWorld&& rhs) noexcept = default;

// a handle of a GameObject without a Level World reads the defaults and writes nothing (see WorldLevel.cpp)
namespace {
    LevelWorldComponent* levelWorldComponent(Scene* scene, Entity entity){
        if (!scene || entity == NULL_ENTITY || !scene->isEntityCreated(entity)) return nullptr;
        return scene->findComponent<LevelWorldComponent>(entity);
    }
}

bool LevelWorld::isLevelWorld() const{
    return scene && entity != NULL_ENTITY && scene->isEntityCreated(entity) && scene->findComponent<LevelWorldComponent>(entity);
}

LevelLayout LevelWorld::getLayout() const{
    const LevelWorldComponent* world = levelWorldComponent(scene, entity);
    return world ? world->layout : LevelLayout::Free;
}

Vector2 LevelWorld::getCellSize() const{
    const LevelWorldComponent* world = levelWorldComponent(scene, entity);
    return world ? world->cellSize : LevelWorldComponent().cellSize;
}

float LevelWorld::getSpacing() const{
    const LevelWorldComponent* world = levelWorldComponent(scene, entity);
    return world ? world->spacing : 0.0f;
}

void LevelWorld::setStreaming(LevelStreaming streaming){
    if (LevelWorldComponent* world = levelWorldComponent(scene, entity)) {
        world->streaming = streaming;
        world->dirty = true;
    }
}

LevelStreaming LevelWorld::getStreaming() const{
    const LevelWorldComponent* world = levelWorldComponent(scene, entity);
    return world ? world->streaming : LevelStreaming::Off;
}

void LevelWorld::setNeighbourSteps(int steps){
    if (LevelWorldComponent* world = levelWorldComponent(scene, entity)) {
        world->neighbourSteps = std::max(0, steps);
        world->dirty = true;
    }
}

int LevelWorld::getNeighbourSteps() const{
    const LevelWorldComponent* world = levelWorldComponent(scene, entity);
    return world ? world->neighbourSteps : 0;
}

void LevelWorld::setConfineCamera(bool confine){
    if (LevelWorldComponent* world = levelWorldComponent(scene, entity)) {
        world->confineCamera = confine;
        world->dirty = true;
    }
}

bool LevelWorld::isConfineCamera() const{
    const LevelWorldComponent* world = levelWorldComponent(scene, entity);
    return world && world->confineCamera;
}

void LevelWorld::addFocus(Entity focus){
    LevelWorldComponent* found = levelWorldComponent(scene, entity);
    if (focus == NULL_ENTITY || !found) return;
    LevelWorldComponent& world = *found;
    world.removedFocus.erase(std::remove(world.removedFocus.begin(), world.removedFocus.end(), focus), world.removedFocus.end());
    if (std::find(world.addedFocus.begin(), world.addedFocus.end(), focus) == world.addedFocus.end()) world.addedFocus.push_back(focus);
    world.dirty = true;
}

void LevelWorld::removeFocus(Entity focus){
    LevelWorldComponent* found = levelWorldComponent(scene, entity);
    if (!found) return;
    LevelWorldComponent& world = *found;
    world.addedFocus.erase(std::remove(world.addedFocus.begin(), world.addedFocus.end(), focus), world.addedFocus.end());
    if (std::find(world.focus.begin(), world.focus.end(), focus) != world.focus.end() &&
            std::find(world.removedFocus.begin(), world.removedFocus.end(), focus) == world.removedFocus.end())
        world.removedFocus.push_back(focus);
    world.dirty = true;
}

std::vector<Entity> LevelWorld::getFocuses() const{
    const LevelWorldComponent* world = levelWorldComponent(scene, entity);
    return world ? levels::focusesOf(scene, *world) : std::vector<Entity>();
}

std::vector<WorldLevel> LevelWorld::getLevels() const{
    std::vector<WorldLevel> out;
    if (!isLevelWorld()) return out;
    for (Entity level : levels::levelsOf(scene, entity)) out.emplace_back(scene, level);
    return out;
}

WorldLevel LevelWorld::levelAt(const Vector3& point, std::optional<int> depth) const{
    if (!isLevelWorld()) return WorldLevel(scene, NULL_ENTITY);
    return WorldLevel(scene, levels::levelAt(scene, entity, point, depth ? std::optional<int32_t>(*depth) : std::nullopt));
}

std::vector<LevelNeighbourInfo> LevelWorld::getNeighbours(Entity level) const{
    std::vector<LevelNeighbourInfo> out;
    if (!isLevelWorld() || levels::worldOf(scene, level) != entity) return out;
    for (const levels::LevelNeighbourOf& neighbour : levels::neighboursOf(scene, level)) {
        out.push_back(LevelNeighbourInfo{WorldLevel(scene, neighbour.level), levels::sideName(neighbour.side), neighbour.from, neighbour.to});
    }
    return out;
}

WorldLevel LevelWorld::getCurrentLevel() const{
    const LevelWorldComponent* found = levelWorldComponent(scene, entity);
    if (!found) return WorldLevel(scene, NULL_ENTITY);
    const LevelWorldComponent& world = *found;
    // the system's answer while it follows the focuses; otherwise worked out now
    if (world.lastWork != 0) return WorldLevel(scene, world.currentLevel);
    const std::vector<Entity> focuses = levels::focusesOf(scene, world);
    if (focuses.empty()) return WorldLevel(scene, NULL_ENTITY);
    return WorldLevel(scene, levels::focusLevel(scene, entity, levels::levelsOf(scene, entity), focuses.front(), world.currentLevel));
}

FunctionSubscribe<void(WorldLevel, WorldLevel)>* LevelWorld::getOnLevelEntered(){
    LevelWorldComponent* world = levelWorldComponent(scene, entity);
    return world ? &world->onLevelEntered : nullptr;
}

FunctionSubscribe<void(WorldLevel)>* LevelWorld::getOnLevelActivated(){
    LevelWorldComponent* world = levelWorldComponent(scene, entity);
    return world ? &world->onLevelActivated : nullptr;
}

FunctionSubscribe<void(WorldLevel)>* LevelWorld::getOnLevelDeactivated(){
    LevelWorldComponent* world = levelWorldComponent(scene, entity);
    return world ? &world->onLevelDeactivated : nullptr;
}
