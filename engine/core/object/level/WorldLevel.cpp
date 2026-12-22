// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "object/level/WorldLevel.h"

#include "component/LevelComponent.h"
#include "component/Transform.h"
#include "level/LevelQueries.h"

using namespace jasperengine;

WorldLevel::WorldLevel(Scene* scene): GameObject(scene){
    LevelComponent level;
    level.color = levels::newLevelColor(scene);
    addComponent<LevelComponent>(level);
}

WorldLevel::WorldLevel(Scene* scene, Entity entity): GameObject(scene, entity){
}

WorldLevel::~WorldLevel(){
}

WorldLevel::WorldLevel(const WorldLevel& rhs) = default;
WorldLevel& WorldLevel::operator=(const WorldLevel& rhs) = default;
WorldLevel::WorldLevel(WorldLevel&& rhs) noexcept = default;
WorldLevel& WorldLevel::operator=(WorldLevel&& rhs) noexcept = default;

bool WorldLevel::isLevel() const{
    return scene && entity != NULL_ENTITY && scene->isEntityCreated(entity) && scene->findComponent<LevelComponent>(entity);
}

Rect WorldLevel::getRect() const{
    if (!isLevel()) return Rect(0.0f, 0.0f, 0.0f, 0.0f);
    const levels::LevelBox box = levels::worldBox(scene, entity);
    return Rect(box.x, box.y, box.width, box.height);
}

// a handle of a GameObject without a Level (removed since, or never one) reads the defaults and
// writes nothing: Lua calls it through C frames a thrown lookup would cross
namespace {
    LevelComponent* worldLevelComponent(Scene* scene, Entity entity){
        if (!scene || entity == NULL_ENTITY || !scene->isEntityCreated(entity)) return nullptr;
        return scene->findComponent<LevelComponent>(entity);
    }
}

void WorldLevel::setSize(Vector2 size){
    if (LevelComponent* level = worldLevelComponent(scene, entity)) level->size = size;
}

Vector2 WorldLevel::getSize() const{
    const LevelComponent* level = worldLevelComponent(scene, entity);
    return level ? level->size : LevelComponent().size;
}

void WorldLevel::setDepth(int depth){
    if (LevelComponent* level = worldLevelComponent(scene, entity)) level->depth = depth;
}

int WorldLevel::getDepth() const{
    const LevelComponent* level = worldLevelComponent(scene, entity);
    return level ? level->depth : 0;
}

void WorldLevel::setColor(Vector4 color){
    if (LevelComponent* level = worldLevelComponent(scene, entity)) level->color = color;
}

Vector4 WorldLevel::getColor() const{
    const LevelComponent* level = worldLevelComponent(scene, entity);
    return level ? level->color : LevelComponent().color;
}

bool WorldLevel::isLevelActive() const{
    return isLevel() && isActive();
}

bool WorldLevel::contains(const Vector3& point) const{
    return isLevel() && levels::worldBox(scene, entity).contains(point.x, point.y);
}

Rect WorldLevel::getCellRect(Entity grid) const{
    if (!isLevel()) return Rect(0.0f, 0.0f, 0.0f, 0.0f);
    const CellRect cells = levels::cellRect(scene, entity, grid);
    if (cells.isEmpty()) return Rect(0.0f, 0.0f, 0.0f, 0.0f);
    return Rect((float)cells.minX, (float)cells.minY, (float)cells.width(), (float)cells.height());
}
