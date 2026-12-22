// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "EntityHandle.h"

#include <algorithm>
#include <vector>

using namespace jasperengine;

namespace {

    // Where a moved GameObject is now: its scene (identified by its lifetime and its unload count,
    // as a handle identifies it) and its id there
    struct EntityMoveTarget {
        Scene* scene = nullptr;
        std::weak_ptr<char> life;
        uint32_t unloads = 0;
        Entity entity = NULL_ENTITY;
    };

    // The GameObjects that left one scene (as loaded once: a handle stamped with another unload
    // count is not one of its handles), by their old id. A record never redirects a handle of
    // another GameObject: user ids are never reused in a scene (EntityManager.h, "user ids
    // (1001..) count up and are never reused"), so no GameObject made after the move has the old
    // (scene, id) pair, and a deleted scene's lifetime stays pinned by `life` (a new Scene at the
    // same address is another scene).
    struct EntityMovedFrom {
        Scene* scene = nullptr;
        std::weak_ptr<char> life;
        uint32_t unloads = 0;
        std::unordered_map<Entity, EntityMoveTarget> targets;
    };

    // Usually one or two entries (the levels something left): a handle's read scans them. Never
    // destroyed: a game's global Scene, made before this file's statics, forgets the moves into it
    // in the exit handlers (forgetMovesInto)
    std::vector<EntityMovedFrom>& entityMovesFrom(){
        static auto* value = new std::vector<EntityMovedFrom>();
        return *value;
    }

    bool sameEntityMoveLifetime(const std::weak_ptr<char>& a, const std::weak_ptr<char>& b){
        return !a.owner_before(b) && !b.owner_before(a);
    }

    bool entityMoveTargetAlive(const EntityMoveTarget& target){
        return target.scene && !target.life.expired() && target.scene->getUnloadCount() == target.unloads &&
               target.scene->isEntityCreated(target.entity);
    }

    size_t countEntityMoves(){
        size_t count = 0;
        for (const EntityMovedFrom& from : entityMovesFrom())
            count += from.targets.size();
        return count;
    }

}

size_t EntityHandle::moveRecordCount = 0;

EntityHandle::EntityHandle(Scene* scene){
    this->scene = scene;
    this->entity = scene->createEntity();
    this->entityOwned = true;
    this->sceneLifetime = scene->getLifetime();
    this->sceneUnloads = scene->getUnloadCount();
}

EntityHandle::EntityHandle(Scene* scene, Entity entity){
    this->scene = scene;
    this->entity = entity;
    this->entityOwned = false;
    if (scene){
        this->sceneLifetime = scene->getLifetime();
        this->sceneUnloads = scene->getUnloadCount();
    }
}

// The entity goes with its owning handle, unless the scene went first: it destroyed the
// entity with the others, and its pointer is dangling.
EntityHandle::~EntityHandle(){
    if (ownsLiveEntity())
        scene->destroyEntity(entity);
}

bool EntityHandle::ownsLiveEntity() const{
    return entityOwned && hasLiveScene() && scene->isEntityCreated(entity);
}

// A copy is stamped with its scene's unload count of now, not the one its source was made at: a
// handle reaches Lua as a copy (a pushed value), and one the engine, the editor or a test holds in
// C++ across a Play stop (the editor plays the same Scene again; an HTML UI document's handle) is
// pushed to the next Play's scripts, which must find it live. A handle a script kept is the copy
// made when it was pushed, and Lua never copies it again, so it stays stale (hasLoadedScene)
uint32_t EntityHandle::unloadsForCopy() const{
    return hasLiveScene() ? scene->getUnloadCount() : sceneUnloads;
}

// Copies are non-owning observers: at most one handle may own an entity, otherwise the
// owned entity would be destroyed (and its sub-resources cleared) more than once. Use a
// move when you want to transfer ownership.
EntityHandle::EntityHandle(const EntityHandle& rhs){
    scene = rhs.scene;
    entity = rhs.entity;
    entityOwned = false;
    sceneLifetime = rhs.sceneLifetime;
    sceneUnloads = rhs.unloadsForCopy();
}

EntityHandle& EntityHandle::operator=(const EntityHandle& rhs){
    if (this != &rhs){
        scene = rhs.scene;
        entity = rhs.entity;
        entityOwned = false;
        sceneLifetime = rhs.sceneLifetime;
        sceneUnloads = rhs.unloadsForCopy();
    }

    return *this;
}

// Moves transfer ownership: the source is left as a non-owning observer (of the same scene)
// so only the destination destroys the entity.
EntityHandle::EntityHandle(EntityHandle&& rhs) noexcept{
    scene = rhs.scene;
    entity = rhs.entity;
    entityOwned = rhs.entityOwned;
    sceneLifetime = rhs.sceneLifetime;
    sceneUnloads = rhs.unloadsForCopy();
    rhs.entityOwned = false;
}

EntityHandle& EntityHandle::operator=(EntityHandle&& rhs) noexcept{
    if (this != &rhs){
        scene = rhs.scene;
        entity = rhs.entity;
        entityOwned = rhs.entityOwned;
        sceneLifetime = rhs.sceneLifetime;
        sceneUnloads = rhs.unloadsForCopy();
        rhs.entityOwned = false;
    }

    return *this;
}

Scene* EntityHandle::getScene() const{
    return hasLiveScene() ? scene : nullptr;
}

Entity EntityHandle::getEntity() const{
    return entity;
}

bool EntityHandle::hasLiveScene() const{
    return scene && !sceneLifetime.expired();
}

bool EntityHandle::hasLoadedScene() const{
    return hasLiveScene() && scene->getUnloadCount() == sceneUnloads;
}

Scene* EntityHandle::getLoadedScene() const{
    return hasLoadedScene() ? scene : nullptr;
}

bool EntityHandle::existsInLoadedScene() const{
    return hasLoadedScene() && entity != NULL_ENTITY && scene->isEntityCreated(entity);
}

bool EntityHandle::exists() const{
    return hasLiveScene() && entity != NULL_ENTITY && scene->isEntityCreated(entity);
}

EntityHandle::operator bool() const{
    return exists();
}

void EntityHandle::setName(const std::string& name){
    scene->setEntityName(entity, name);
}

std::string EntityHandle::getName() const{
    return scene->getEntityName(entity);
}

void EntityHandle::setActive(bool active){
    scene->setEntityActive(entity, active);
}

bool EntityHandle::isActive() const{
    return scene->isEntityActive(entity);
}

bool EntityHandle::isActiveInHierarchy() const{
    return scene->isEntityActiveInHierarchy(entity);
}

void EntityHandle::setTag(const std::string& tag){
    // Unity refuses a tag missing from Project Settings > Tags and Layers
    if (!TagManager::isTagDefined(tag)){
        Log::error("Tag: %s is not defined.", tag.c_str());
        return;
    }
    scene->setEntityTag(entity, tag);
}

std::string EntityHandle::getTag() const{
    return scene->getEntityTag(entity);
}

bool EntityHandle::compareTag(const std::string& tag) const{
    if (!TagManager::isTagDefined(tag)){
        Log::error("Tag: %s is not defined.", tag.c_str());
        return false;
    }
    return scene->getEntityTag(entity) == tag;
}

void EntityHandle::setLayer(int layer){
    if (layer < 0 || layer >= MAX_LAYERS){
        Log::error("A GameObject can only be in one layer. The layer needs to be in the range [0...31]");
        return;
    }
    scene->setEntityLayer(entity, layer);
}

int EntityHandle::getLayer() const{
    return scene->getEntityLayer(entity);
}

bool EntityHandle::isEntityOwned() const{
    return entityOwned;
}

void EntityHandle::rebind(Scene* scene, Entity entity){
    this->scene = scene;
    this->entity = entity;
    sceneLifetime = scene ? scene->getLifetime() : std::weak_ptr<char>();
    sceneUnloads = scene ? scene->getUnloadCount() : 0;
}

void EntityHandle::setEntityOwned(bool entityOwned){
    this->entityOwned = entityOwned;
}
void EntityHandle::recordMove(Scene* from, Scene* to, const std::unordered_map<Entity, Entity>& moved){
    if (!from || !to || from == to || moved.empty())
        return;
    const std::weak_ptr<char> fromLife = from->getLifetime();
    const uint32_t fromUnloads = from->getUnloadCount();
    auto targetIn = [to](Entity entity){
        EntityMoveTarget target;
        target.scene = to;
        target.life = to->getLifetime();
        target.unloads = to->getUnloadCount();
        target.entity = entity;
        return target;
    };
    // a chain collapses: what led into a GameObject that moves on now leads to its new place
    for (EntityMovedFrom& earlier : entityMovesFrom()){
        for (auto& record : earlier.targets){
            EntityMoveTarget& target = record.second;
            if (target.scene != from || target.unloads != fromUnloads || !sameEntityMoveLifetime(target.life, fromLife))
                continue;
            auto next = moved.find(target.entity);
            if (next != moved.end())
                target = targetIn(next->second);
        }
    }
    auto it = std::find_if(entityMovesFrom().begin(), entityMovesFrom().end(), [&](const EntityMovedFrom& entry){
        return entry.scene == from && entry.unloads == fromUnloads && sameEntityMoveLifetime(entry.life, fromLife);
    });
    if (it == entityMovesFrom().end()){
        EntityMovedFrom entry;
        entry.scene = from;
        entry.life = fromLife;
        entry.unloads = fromUnloads;
        entityMovesFrom().push_back(std::move(entry));
        it = entityMovesFrom().end() - 1;
    }
    for (const auto& [oldEntity, newEntity] : moved)
        it->targets[oldEntity] = targetIn(newEntity);
    sweepMoves();
}

void EntityHandle::sweepMoves(){
    std::vector<EntityMovedFrom>& moves = entityMovesFrom();
    for (EntityMovedFrom& from : moves){
        for (auto it = from.targets.begin(); it != from.targets.end();){
            it = entityMoveTargetAlive(it->second) ? std::next(it) : from.targets.erase(it);
        }
    }
    moves.erase(std::remove_if(moves.begin(), moves.end(),
        [](const EntityMovedFrom& from){ return from.targets.empty(); }), moves.end());
    moveRecordCount = countEntityMoves();
}

void EntityHandle::forgetMovesInto(Scene* scene){
    if (!scene || entityMovesFrom().empty())
        return;
    for (EntityMovedFrom& from : entityMovesFrom()){
        for (auto it = from.targets.begin(); it != from.targets.end();){
            it = it->second.scene == scene ? from.targets.erase(it) : std::next(it);
        }
    }
    sweepMoves();
}

void EntityHandle::clearMoves(){
    entityMovesFrom().clear();
    moveRecordCount = 0;
}

size_t EntityHandle::getMoveRecordCount(){
    return moveRecordCount;
}

bool EntityHandle::followMove(){
    std::vector<EntityMovedFrom>& moves = entityMovesFrom();
    for (auto from = moves.begin(); from != moves.end(); ++from){
        if (from->scene != scene || from->unloads != sceneUnloads || !sameEntityMoveLifetime(from->life, sceneLifetime))
            continue;
        auto record = from->targets.find(entity);
        if (record == from->targets.end())
            return false;
        if (!entityMoveTargetAlive(record->second)){
            // destroyed since (or its scene went): the handle stays, and says so
            from->targets.erase(record);
            if (from->targets.empty())
                moves.erase(from);
            moveRecordCount = countEntityMoves();
            return false;
        }
        const EntityMoveTarget target = record->second;
        rebind(target.scene, target.entity);
        return true;
    }
    return false;
}
