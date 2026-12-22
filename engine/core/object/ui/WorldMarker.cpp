// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "WorldMarker.h"

#include "Engine.h"
#include "Log.h"
#include "Scene.h"
#include "component/Transform.h"
#include "manager/ObjectManager.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;

namespace {

    float markerSetting(float value, float fallback){
        return std::isfinite(value) ? std::max(0.0f, value) : fallback;
    }

}

WorldMarker::WorldMarker(Scene* scene, Entity entity): EntityHandle(scene, entity){
    if (!scene->findComponent<WorldMarkerComponent>(entity)){
        scene->addComponent<WorldMarkerComponent>(entity, {});
    }
}

WorldMarker::~WorldMarker(){
}

WorldMarker::WorldMarker(const WorldMarker& rhs) = default;
WorldMarker& WorldMarker::operator=(const WorldMarker& rhs) = default;

std::string WorldMarker::offscreenToString(WorldMarkerOffscreen mode){
    switch (mode){
        case WorldMarkerOffscreen::Hide: return "hide";
        case WorldMarkerOffscreen::ClampToEdge: return "clamp_to_edge";
        case WorldMarkerOffscreen::ClampToEllipse: return "clamp_to_ellipse";
    }
    return "clamp_to_edge";
}

bool WorldMarker::offscreenFromString(const std::string& text, WorldMarkerOffscreen& out){
    if (text == "hide"){ out = WorldMarkerOffscreen::Hide; return true; }
    if (text == "clamp_to_edge"){ out = WorldMarkerOffscreen::ClampToEdge; return true; }
    if (text == "clamp_to_ellipse"){ out = WorldMarkerOffscreen::ClampToEllipse; return true; }
    return false;
}

void WorldMarker::setEnabled(bool enabled){
    getComponent<WorldMarkerComponent>().enabled = enabled;
}

bool WorldMarker::isEnabled() const{
    return getComponent<WorldMarkerComponent>().enabled;
}

void WorldMarker::setTarget(Scene* targetScene, Entity target){
    WorldMarkerComponent& marker = getComponent<WorldMarkerComponent>();
    marker.target = target;
    marker.targetScene = (target == NULL_ENTITY || targetScene == scene) ? nullptr : targetScene;
}

Entity WorldMarker::getTarget() const{
    return getComponent<WorldMarkerComponent>().target;
}

// another scene is given out only while the engine runs it (a level unloaded under the marker)
Scene* WorldMarker::getTargetScene() const{
    const WorldMarkerComponent& marker = getComponent<WorldMarkerComponent>();
    if (marker.target == NULL_ENTITY) return nullptr;
    if (!marker.targetScene) return scene;
    return Engine::isSceneRunning(marker.targetScene) ? marker.targetScene : nullptr;
}

void WorldMarker::setTargetPoint(Vector3 point, Scene* worldScene){
    WorldMarkerComponent& marker = getComponent<WorldMarkerComponent>();
    marker.target = NULL_ENTITY;
    marker.targetScene = nullptr;
    marker.targetPoint = point;
    // a point is in the camera's world: the scene given (else the main one), unless a camera is set
    if (marker.camera == NULL_ENTITY)
        marker.cameraScene = worldScene;
}

Vector3 WorldMarker::getTargetPoint() const{
    return getComponent<WorldMarkerComponent>().targetPoint;
}

void WorldMarker::setWorldOffset(Vector3 offset){
    getComponent<WorldMarkerComponent>().worldOffset = offset;
}

Vector3 WorldMarker::getWorldOffset() const{
    return getComponent<WorldMarkerComponent>().worldOffset;
}

void WorldMarker::setCamera(Scene* cameraScene, Entity camera){
    WorldMarkerComponent& marker = getComponent<WorldMarkerComponent>();
    marker.camera = camera;
    marker.cameraScene = (camera == NULL_ENTITY || cameraScene == scene) ? nullptr : cameraScene;
}

Entity WorldMarker::getCamera() const{
    return getComponent<WorldMarkerComponent>().camera;
}

Scene* WorldMarker::getCameraScene() const{
    const WorldMarkerComponent& marker = getComponent<WorldMarkerComponent>();
    if (marker.camera == NULL_ENTITY) return nullptr;
    if (!marker.cameraScene) return scene;
    return Engine::isSceneRunning(marker.cameraScene) ? marker.cameraScene : nullptr;
}

bool WorldMarker::setOffscreen(const std::string& mode){
    WorldMarkerOffscreen value;
    if (!offscreenFromString(mode, value))
        return false;
    getComponent<WorldMarkerComponent>().offscreen = value;
    return true;
}

std::string WorldMarker::getOffscreen() const{
    return offscreenToString(getComponent<WorldMarkerComponent>().offscreen);
}

void WorldMarker::setPadding(float padding){
    getComponent<WorldMarkerComponent>().padding = markerSetting(padding, 32.0f);
}

float WorldMarker::getPadding() const{
    return getComponent<WorldMarkerComponent>().padding;
}

void WorldMarker::setArrow(Entity arrow){
    getComponent<WorldMarkerComponent>().arrow = arrow;
}

Entity WorldMarker::getArrow() const{
    return getComponent<WorldMarkerComponent>().arrow;
}

void WorldMarker::setFadeByDistance(bool fade){
    getComponent<WorldMarkerComponent>().fadeByDistance = fade;
}

bool WorldMarker::isFadeByDistance() const{
    return getComponent<WorldMarkerComponent>().fadeByDistance;
}

void WorldMarker::setFadeStart(float distance){
    getComponent<WorldMarkerComponent>().fadeStart = markerSetting(distance, 20.0f);
}

float WorldMarker::getFadeStart() const{
    return getComponent<WorldMarkerComponent>().fadeStart;
}

void WorldMarker::setFadeEnd(float distance){
    getComponent<WorldMarkerComponent>().fadeEnd = markerSetting(distance, 60.0f);
}

float WorldMarker::getFadeEnd() const{
    return getComponent<WorldMarkerComponent>().fadeEnd;
}

void WorldMarker::setLifetime(float seconds){
    WorldMarkerComponent& marker = getComponent<WorldMarkerComponent>();
    marker.lifetime = markerSetting(seconds, 0.0f);
    marker.age = 0.0f;
}

float WorldMarker::getLifetime() const{
    return getComponent<WorldMarkerComponent>().lifetime;
}

bool WorldMarker::isOnScreen() const{
    return getComponent<WorldMarkerComponent>().onScreen;
}

bool WorldMarker::isClamped() const{
    return getComponent<WorldMarkerComponent>().clamped;
}

bool WorldMarker::isBehind() const{
    return getComponent<WorldMarkerComponent>().behind;
}

Vector2 WorldMarker::getScreenPosition() const{
    return getComponent<WorldMarkerComponent>().screenPosition;
}

float WorldMarker::getArrowAngle() const{
    return getComponent<WorldMarkerComponent>().arrowAngle;
}

float WorldMarker::getDistance() const{
    return getComponent<WorldMarkerComponent>().distance;
}

float WorldMarker::getAlpha() const{
    return getComponent<WorldMarkerComponent>().alpha;
}

float WorldMarker::getAge() const{
    return getComponent<WorldMarkerComponent>().age;
}

Entity WorldMarker::spawn(Scene* templateScene, Entity templateEntity, Vector3 point, Scene* worldScene, float lifetime){
    if (!templateScene || !templateScene->isEntityCreated(templateEntity) || !templateScene->findComponent<WorldMarkerComponent>(templateEntity))
        return NULL_ENTITY;
    const Transform* transform = templateScene->findComponent<Transform>(templateEntity);
    const Entity parent = transform ? transform->parent : NULL_ENTITY;
    const Entity copy = ObjectManager::instantiate(templateScene, templateEntity, templateScene, parent, false);
    if (copy == NULL_ENTITY)
        return NULL_ENTITY;
    templateScene->setEntityActive(copy, true);
    WorldMarker marker(templateScene, copy);
    marker.setCamera(nullptr, NULL_ENTITY);
    marker.setTargetPoint(point, worldScene);
    marker.setEnabled(true);
    if (lifetime >= 0.0f)
        marker.setLifetime(lifetime);
    WorldMarkerComponent& component = templateScene->getComponent<WorldMarkerComponent>(copy);
    component.age = 0.0f;
    component.expired = false;
    return copy;
}
