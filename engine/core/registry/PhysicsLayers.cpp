// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "PhysicsLayers.h"
#include "Log.h"
#include "physics/PhysicsQueryDebug.h"

#include <cmath>

using namespace jasperengine;

namespace{

    bool validLayer(int layer){
        return layer >= 0 && layer < MAX_LAYERS;
    }

    bool checkLayers(const char* function, int layer1, int layer2){
        if (!validLayer(layer1) || !validLayer(layer2)){
            Log::error("%s: layer numbers must be between 0 and %d (got %d and %d)", function, MAX_LAYERS - 1, layer1, layer2);
            return false;
        }
        return true;
    }

}

LayerCollisionMatrix::LayerCollisionMatrix(){
    for (int layer = 0; layer < MAX_LAYERS; layer++){
        rows[layer].store(LAYER_MASK_EVERYTHING, std::memory_order_relaxed);
    }
    version.store(0, std::memory_order_relaxed);
    allEnabled.store(true, std::memory_order_relaxed);
}

void LayerCollisionMatrix::refreshAllEnabled(){
    bool all = true;
    for (int layer = 0; layer < MAX_LAYERS && all; layer++){
        all = rows[layer].load(std::memory_order_relaxed) == LAYER_MASK_EVERYTHING;
    }
    allEnabled.store(all, std::memory_order_relaxed);
}

bool LayerCollisionMatrix::setIgnore(int layer1, int layer2, bool ignore){
    if (!validLayer(layer1) || !validLayer(layer2)){
        return false;
    }
    const uint32_t bit1 = 1u << layer1;
    const uint32_t bit2 = 1u << layer2;
    if (ignore){
        rows[layer1].fetch_and(~bit2, std::memory_order_relaxed);
        rows[layer2].fetch_and(~bit1, std::memory_order_relaxed);
    }else{
        rows[layer1].fetch_or(bit2, std::memory_order_relaxed);
        rows[layer2].fetch_or(bit1, std::memory_order_relaxed);
    }
    refreshAllEnabled();
    version.fetch_add(1, std::memory_order_release);
    return true;
}

bool LayerCollisionMatrix::isIgnored(int layer1, int layer2) const{
    if (!validLayer(layer1) || !validLayer(layer2)){
        return false;
    }
    return !collides((unsigned int)layer1, (unsigned int)layer2);
}

uint32_t LayerCollisionMatrix::getMask(int layer) const{
    if (!validLayer(layer)){
        return LAYER_MASK_EVERYTHING;
    }
    return rows[layer].load(std::memory_order_relaxed);
}

bool LayerCollisionMatrix::setMask(int layer, uint32_t layerMask){
    if (!validLayer(layer)){
        return false;
    }
    const uint32_t bit = 1u << layer;
    rows[layer].store(layerMask, std::memory_order_relaxed);
    for (int other = 0; other < MAX_LAYERS; other++){
        if (other == layer){
            continue;
        }
        if ((layerMask >> other) & 1u){
            rows[other].fetch_or(bit, std::memory_order_relaxed);
        }else{
            rows[other].fetch_and(~bit, std::memory_order_relaxed);
        }
    }
    refreshAllEnabled();
    version.fetch_add(1, std::memory_order_release);
    return true;
}

void LayerCollisionMatrix::reset(){
    for (int layer = 0; layer < MAX_LAYERS; layer++){
        rows[layer].store(LAYER_MASK_EVERYTHING, std::memory_order_relaxed);
    }
    allEnabled.store(true, std::memory_order_relaxed);
    version.fetch_add(1, std::memory_order_release);
}

void LayerCollisionMatrix::setRows(const uint32_t newRows[MAX_LAYERS]){
    bool changed = false;
    for (int layer = 0; layer < MAX_LAYERS; layer++){
        uint32_t row = 0;
        for (int other = 0; other < MAX_LAYERS; other++){
            if (((newRows[layer] >> other) & 1u) && ((newRows[other] >> layer) & 1u)){
                row |= 1u << other;
            }
        }
        if (rows[layer].load(std::memory_order_relaxed) != row){
            rows[layer].store(row, std::memory_order_relaxed);
            changed = true;
        }
    }
    if (changed){
        refreshAllEnabled();
        version.fetch_add(1, std::memory_order_release);
    }
}

void LayerCollisionMatrix::getRows(uint32_t outRows[MAX_LAYERS]) const{
    for (int layer = 0; layer < MAX_LAYERS; layer++){
        outRows[layer] = rows[layer].load(std::memory_order_relaxed);
    }
}

// Physics

LayerCollisionMatrix& Physics::getLayerCollisionMatrix(){
    // function-local, so a scene built during static initialization still sees it
    static LayerCollisionMatrix matrix;
    return matrix;
}

void Physics::ignoreLayerCollision(int layer1, int layer2, bool ignore){
    if (checkLayers("Physics.ignoreLayerCollision", layer1, layer2)){
        getLayerCollisionMatrix().setIgnore(layer1, layer2, ignore);
    }
}

bool Physics::getIgnoreLayerCollision(int layer1, int layer2){
    if (!checkLayers("Physics.getIgnoreLayerCollision", layer1, layer2)){
        return false;
    }
    return getLayerCollisionMatrix().isIgnored(layer1, layer2);
}

uint32_t Physics::getLayerCollisionMask(int layer){
    if (!validLayer(layer)){
        Log::error("Physics.getLayerCollisionMask: layer must be between 0 and %d (got %d)", MAX_LAYERS - 1, layer);
        return LAYER_MASK_NOTHING;
    }
    return getLayerCollisionMatrix().getMask(layer);
}

void Physics::setLayerCollisionMask(int layer, uint32_t layerMask){
    if (!getLayerCollisionMatrix().setMask(layer, layerMask)){
        Log::error("Physics.setLayerCollisionMask: layer must be between 0 and %d (got %d)", MAX_LAYERS - 1, layer);
    }
}

void Physics::resetLayerCollisionMatrix(){
    getLayerCollisionMatrix().reset();
}

// Physics2D

LayerCollisionMatrix& Physics2D::getLayerCollisionMatrix(){
    static LayerCollisionMatrix matrix;
    return matrix;
}

void Physics2D::ignoreLayerCollision(int layer1, int layer2, bool ignore){
    if (checkLayers("Physics2D.ignoreLayerCollision", layer1, layer2)){
        getLayerCollisionMatrix().setIgnore(layer1, layer2, ignore);
    }
}

bool Physics2D::getIgnoreLayerCollision(int layer1, int layer2){
    if (!checkLayers("Physics2D.getIgnoreLayerCollision", layer1, layer2)){
        return false;
    }
    return getLayerCollisionMatrix().isIgnored(layer1, layer2);
}

uint32_t Physics2D::getLayerCollisionMask(int layer){
    if (!validLayer(layer)){
        Log::error("Physics2D.getLayerCollisionMask: layer must be between 0 and %d (got %d)", MAX_LAYERS - 1, layer);
        return LAYER_MASK_NOTHING;
    }
    return getLayerCollisionMatrix().getMask(layer);
}

void Physics2D::setLayerCollisionMask(int layer, uint32_t layerMask){
    if (!getLayerCollisionMatrix().setMask(layer, layerMask)){
        Log::error("Physics2D.setLayerCollisionMask: layer must be between 0 and %d (got %d)", MAX_LAYERS - 1, layer);
    }
}

void Physics2D::resetLayerCollisionMatrix(){
    getLayerCollisionMatrix().reset();
}

// Queries

#if defined(JASPERENGINE_PHYSICS_2D) || defined(JASPERENGINE_PHYSICS_3D)
namespace{

    // A Unity-style origin/direction/distance cast as a Ray whose direction spans the
    // whole distance; the hit fraction is then turned back into a distance
    bool makeDistanceRay(const char* function, const Vector3& origin, Vector3 direction, float maxDistance, Ray& ray){
        const float length = direction.length();
        if (!(length > 0.0f) || !std::isfinite(length)){
            Log::error("%s: direction must be a non-zero vector", function);
            return false;
        }
        if (!(maxDistance > 0.0f) || !std::isfinite(maxDistance)){
            Log::error("%s: maxDistance must be a positive finite number", function);
            return false;
        }
        ray = Ray(origin, direction * (maxDistance / length));
        return true;
    }

    void toDistance(RayReturn& hit, float maxDistance){
        if (hit.hit){
            hit.distance *= maxDistance;
        }
    }

    // a ray counts as a query (monitors) and is drawn as a zero-radius cast (debug draw)
    void noteRay(Scene* scene, const Ray& ray, const RayReturn* hits, size_t count, bool is2D){
        Physics::countQuery(count);
        if (!physics::recordingQueries()){
            return;
        }
        physics::QueryShape shape;
        shape.type = is2D ? physics::QueryShape::Type::Circle2D : physics::QueryShape::Type::Sphere;
        shape.a = ray.getOrigin();
        const Vector3 direction = ray.getDirection();
        const float length = direction.length();
        Vector3 points[PhysicsQueryDebug::MAX_HIT_POINTS];
        size_t pointCount = 0;
        for (size_t i = 0; i < count && pointCount < PhysicsQueryDebug::MAX_HIT_POINTS; i++){
            points[pointCount++] = hits[i].point;
        }
        const float reach = count > 0 ? (hits[count - 1].point - shape.a).length() : length;
        physics::recordQuery(scene, shape, length > 0.0f ? direction / length : direction, reach, true, points, pointCount, count > 0);
    }

}
#endif

namespace {
    std::atomic<bool> queriesHitTriggers3D{true};
    std::atomic<bool> queriesHitBackfaces3D{false};
    std::atomic<bool> queriesHitTriggers2D{true};
    std::atomic<bool> queriesStartInColliders2D{false};
    std::atomic<bool> newSceneContinuousChains2D{false};
    std::atomic<bool> newSceneContinuousPairs2D{false};

#if defined(JASPERENGINE_PHYSICS_2D) || defined(JASPERENGINE_PHYSICS_3D)
    QueryOptions layerMaskOptions(uint32_t layerMask){
        QueryOptions options;
        options.layerMask = layerMask;
        return options;
    }
#endif
}

void Physics::setQueriesHitTriggers(bool hitTriggers){
    queriesHitTriggers3D.store(hitTriggers, std::memory_order_relaxed);
}

bool Physics::getQueriesHitTriggers(){
    return queriesHitTriggers3D.load(std::memory_order_relaxed);
}

void Physics::setQueriesHitBackfaces(bool hitBackfaces){
    queriesHitBackfaces3D.store(hitBackfaces, std::memory_order_relaxed);
}

bool Physics::getQueriesHitBackfaces(){
    return queriesHitBackfaces3D.load(std::memory_order_relaxed);
}

bool Physics::hitsTriggers(const QueryOptions& options){
    return options.triggers == QueryTriggerInteraction::COLLIDE ||
           (options.triggers == QueryTriggerInteraction::USE_GLOBAL && getQueriesHitTriggers());
}

bool Physics::hitsBackfaces(const QueryOptions& options){
    return options.hitBackfaces.value_or(getQueriesHitBackfaces());
}

void Physics2D::setQueriesHitTriggers(bool hitTriggers){
    queriesHitTriggers2D.store(hitTriggers, std::memory_order_relaxed);
}

bool Physics2D::getQueriesHitTriggers(){
    return queriesHitTriggers2D.load(std::memory_order_relaxed);
}

void Physics2D::setQueriesStartInColliders(bool startInColliders){
    queriesStartInColliders2D.store(startInColliders, std::memory_order_relaxed);
}

void Physics2D::setNewSceneSweeps(bool continuousChains, bool continuousPairs){
    newSceneContinuousChains2D.store(continuousChains, std::memory_order_relaxed);
    newSceneContinuousPairs2D.store(continuousPairs, std::memory_order_relaxed);
}

bool Physics2D::getNewSceneContinuousChains(){
    return newSceneContinuousChains2D.load(std::memory_order_relaxed);
}

bool Physics2D::getNewSceneContinuousPairs(){
    return newSceneContinuousPairs2D.load(std::memory_order_relaxed);
}

bool Physics2D::getQueriesStartInColliders(){
    return queriesStartInColliders2D.load(std::memory_order_relaxed);
}

bool Physics2D::hitsTriggers(const QueryOptions& options){
    return options.triggers == QueryTriggerInteraction::COLLIDE ||
           (options.triggers == QueryTriggerInteraction::USE_GLOBAL && getQueriesHitTriggers());
}

bool Physics2D::startsInColliders(const QueryOptions& options){
    return options.startInColliders.value_or(getQueriesStartInColliders());
}

#ifdef JASPERENGINE_PHYSICS_3D
RayReturn Physics::raycast(Scene* scene, const Ray& ray, uint32_t layerMask){
    return raycast(scene, ray, layerMaskOptions(layerMask));
}

RayReturn Physics::raycast(Scene* scene, Vector3 origin, Vector3 direction, float maxDistance, uint32_t layerMask){
    return raycast(scene, origin, direction, maxDistance, layerMaskOptions(layerMask));
}

RayReturn Physics::raycast(Scene* scene, const Ray& ray, const QueryOptions& options){
    const RayReturn hit = ray.cast(scene, RayFilter::BODY_3D, -1, false, (uint16_t)~0u, (uint16_t)~0u, options.ignore, options.layerMask, nullptr, &options);
    noteRay(scene, ray, &hit, hit.hit ? 1 : 0, false);
    return hit;
}

RayReturn Physics::raycast(Scene* scene, Vector3 origin, Vector3 direction, float maxDistance, const QueryOptions& options){
    Ray ray;
    if (!makeDistanceRay("Physics.raycast", origin, direction, maxDistance, ray)){
        return Ray::NO_HIT;
    }
    RayReturn hit = raycast(scene, ray, options);
    toDistance(hit, maxDistance);
    return hit;
}

std::vector<RayReturn> Physics::raycastAll(Scene* scene, const Ray& ray, uint32_t layerMask){
    return raycastAll(scene, ray, layerMaskOptions(layerMask));
}

std::vector<RayReturn> Physics::raycastAll(Scene* scene, Vector3 origin, Vector3 direction, float maxDistance, uint32_t layerMask){
    return raycastAll(scene, origin, direction, maxDistance, layerMaskOptions(layerMask));
}

std::vector<RayReturn> Physics::raycastAll(Scene* scene, const Ray& ray, const QueryOptions& options){
    std::vector<RayReturn> hits;
    ray.cast(scene, RayFilter::BODY_3D, -1, false, (uint16_t)~0u, (uint16_t)~0u, options.ignore, options.layerMask, &hits, &options);
    if (hits.size() > options.maxHits){
        hits.resize(options.maxHits);
    }
    noteRay(scene, ray, hits.data(), hits.size(), false);
    return hits;
}

std::vector<RayReturn> Physics::raycastAll(Scene* scene, Vector3 origin, Vector3 direction, float maxDistance, const QueryOptions& options){
    Ray ray;
    if (!makeDistanceRay("Physics.raycastAll", origin, direction, maxDistance, ray)){
        return {};
    }
    std::vector<RayReturn> hits = raycastAll(scene, ray, options);
    for (RayReturn& hit : hits){
        toDistance(hit, maxDistance);
    }
    return hits;
}
#endif

#ifdef JASPERENGINE_PHYSICS_2D
RayReturn Physics2D::raycast(Scene* scene, const Ray& ray, uint32_t layerMask){
    return raycast(scene, ray, layerMaskOptions(layerMask));
}

RayReturn Physics2D::raycast(Scene* scene, Vector2 origin, Vector2 direction, float distance, uint32_t layerMask){
    return raycast(scene, origin, direction, distance, layerMaskOptions(layerMask));
}

RayReturn Physics2D::raycast(Scene* scene, const Ray& ray, const QueryOptions& options){
    const RayReturn hit = ray.cast(scene, RayFilter::BODY_2D, -1, false, (uint16_t)~0u, (uint16_t)~0u, options.ignore, options.layerMask, nullptr, &options);
    noteRay(scene, ray, &hit, hit.hit ? 1 : 0, true);
    return hit;
}

RayReturn Physics2D::raycast(Scene* scene, Vector2 origin, Vector2 direction, float distance, const QueryOptions& options){
    Ray ray;
    if (!makeDistanceRay("Physics2D.raycast", Vector3(origin.x, origin.y, 0), Vector3(direction.x, direction.y, 0), distance, ray)){
        return Ray::NO_HIT;
    }
    RayReturn hit = raycast(scene, ray, options);
    toDistance(hit, distance);
    return hit;
}

std::vector<RayReturn> Physics2D::raycastAll(Scene* scene, const Ray& ray, uint32_t layerMask){
    return raycastAll(scene, ray, layerMaskOptions(layerMask));
}

std::vector<RayReturn> Physics2D::raycastAll(Scene* scene, Vector2 origin, Vector2 direction, float distance, uint32_t layerMask){
    return raycastAll(scene, origin, direction, distance, layerMaskOptions(layerMask));
}

std::vector<RayReturn> Physics2D::raycastAll(Scene* scene, const Ray& ray, const QueryOptions& options){
    std::vector<RayReturn> hits;
    ray.cast(scene, RayFilter::BODY_2D, -1, false, (uint16_t)~0u, (uint16_t)~0u, options.ignore, options.layerMask, &hits, &options);
    if (hits.size() > options.maxHits){
        hits.resize(options.maxHits);
    }
    noteRay(scene, ray, hits.data(), hits.size(), true);
    return hits;
}

std::vector<RayReturn> Physics2D::raycastAll(Scene* scene, Vector2 origin, Vector2 direction, float distance, const QueryOptions& options){
    Ray ray;
    if (!makeDistanceRay("Physics2D.raycastAll", Vector3(origin.x, origin.y, 0), Vector3(direction.x, direction.y, 0), distance, ray)){
        return {};
    }
    std::vector<RayReturn> hits = raycastAll(scene, ray, options);
    for (RayReturn& hit : hits){
        toDistance(hit, distance);
    }
    return hits;
}
#endif

namespace {
    std::atomic<bool> physicsDebugDraw{false};
    std::atomic<bool> physicsDebugDrawContacts{false};
    std::atomic<bool> physicsDebugDrawQueries{false};
    std::atomic<int> physicsDebugDrawColor{(int)PhysicsDebugColor::BODY_TYPE};
    std::atomic<uint64_t> physicsQueryCount{0};
    std::atomic<uint64_t> physicsQueryHitCount{0};
}

void Physics::setDebugDrawQueries(bool debugDrawQueries){
    physicsDebugDrawQueries.store(debugDrawQueries, std::memory_order_relaxed);
}

bool Physics::isDebugDrawQueries(){
    return physicsDebugDrawQueries.load(std::memory_order_relaxed);
}

void Physics::setDebugDrawColor(PhysicsDebugColor color){
    physicsDebugDrawColor.store((int)color, std::memory_order_relaxed);
}

PhysicsDebugColor Physics::getDebugDrawColor(){
    return (PhysicsDebugColor)physicsDebugDrawColor.load(std::memory_order_relaxed);
}

Vector4 Physics::debugMaterialColor(const std::string& path, bool scriptMade){
    if (path.empty()){
        return scriptMade ? Vector4(1.0f, 1.0f, 1.0f, 1.0f) : Vector4(0.5f, 0.5f, 0.5f, 1.0f);
    }
    // FNV-1a of the path, its hue on a bright wheel: the same colour in every run and view
    uint32_t hash = 2166136261u;
    for (char c : path){
        hash ^= (uint8_t)c;
        hash *= 16777619u;
    }
    const float hue = (float)(hash % 360u) / 60.0f;
    const float x = 1.0f - std::fabs(std::fmod(hue, 2.0f) - 1.0f);
    float r = 0.0f, g = 0.0f, b = 0.0f;
    switch ((int)hue){
        case 0: r = 1.0f; g = x; break;
        case 1: r = x; g = 1.0f; break;
        case 2: g = 1.0f; b = x; break;
        case 3: g = x; b = 1.0f; break;
        case 4: r = x; b = 1.0f; break;
        default: r = 1.0f; b = x; break;
    }
    // lifted off black so dark hues stay visible over dark scenes
    return Vector4(0.25f + 0.75f * r, 0.25f + 0.75f * g, 0.25f + 0.75f * b, 1.0f);
}

uint64_t Physics::getQueryCount(){
    return physicsQueryCount.load(std::memory_order_relaxed);
}

uint64_t Physics::getQueryHitCount(){
    return physicsQueryHitCount.load(std::memory_order_relaxed);
}

void Physics::countQuery(size_t hits){
    physicsQueryCount.fetch_add(1, std::memory_order_relaxed);
    if (hits > 0){
        physicsQueryHitCount.fetch_add(hits, std::memory_order_relaxed);
    }
}

void Physics::setDebugDraw(bool debugDraw){
    physicsDebugDraw.store(debugDraw, std::memory_order_relaxed);
}

bool Physics::isDebugDraw(){
    return physicsDebugDraw.load(std::memory_order_relaxed);
}

void Physics::setDebugDrawContacts(bool debugDrawContacts){
    physicsDebugDrawContacts.store(debugDrawContacts, std::memory_order_relaxed);
}

bool Physics::isDebugDrawContacts(){
    return physicsDebugDrawContacts.load(std::memory_order_relaxed);
}
