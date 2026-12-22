// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "PostProcessingVolume.h"
#include "render/PostProcessingResolve.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;

PostProcessingVolume::PostProcessingVolume(Scene* scene): GameObject(scene){
    addComponent<PostProcessingVolumeComponent>();
}

PostProcessingVolume::PostProcessingVolume(Scene* scene, Entity entity): GameObject(scene, entity){
}

PostProcessingVolume::~PostProcessingVolume(){
}

PostProcessingVolume::PostProcessingVolume(const PostProcessingVolume& rhs) = default;
PostProcessingVolume& PostProcessingVolume::operator=(const PostProcessingVolume& rhs) = default;
PostProcessingVolume::PostProcessingVolume(PostProcessingVolume&& rhs) noexcept = default;
PostProcessingVolume& PostProcessingVolume::operator=(PostProcessingVolume&& rhs) noexcept = default;

void PostProcessingVolume::setShape(PostProcessingVolumeShape shape){
    getComponent<PostProcessingVolumeComponent>().shape = shape;
}

PostProcessingVolumeShape PostProcessingVolume::getShape() const{
    return getComponent<PostProcessingVolumeComponent>().shape;
}

void PostProcessingVolume::setSize(Vector3 size){
    getComponent<PostProcessingVolumeComponent>().size = size;
}

void PostProcessingVolume::setSize(const float x, const float y, const float z){
    setSize(Vector3(x, y, z));
}

Vector3 PostProcessingVolume::getSize() const{
    return getComponent<PostProcessingVolumeComponent>().size;
}

void PostProcessingVolume::setBlendDistance(float blendDistance){
    getComponent<PostProcessingVolumeComponent>().blendDistance = std::isfinite(blendDistance) ? std::max(blendDistance, 0.0f) : 0.0f;
}

float PostProcessingVolume::getBlendDistance() const{
    return getComponent<PostProcessingVolumeComponent>().blendDistance;
}

void PostProcessingVolume::setPriority(int priority){
    getComponent<PostProcessingVolumeComponent>().priority = priority;
}

int PostProcessingVolume::getPriority() const{
    return getComponent<PostProcessingVolumeComponent>().priority;
}

void PostProcessingVolume::setWeight(float weight){
    getComponent<PostProcessingVolumeComponent>().weight = std::isfinite(weight) ? std::clamp(weight, 0.0f, 1.0f) : 0.0f;
}

float PostProcessingVolume::getWeight() const{
    return getComponent<PostProcessingVolumeComponent>().weight;
}

void PostProcessingVolume::setProfile(const std::string& profile){
    getComponent<PostProcessingVolumeComponent>().profile = profile;
}

std::string PostProcessingVolume::getProfile() const{
    const AssetRef& profile = getComponent<PostProcessingVolumeComponent>().profile;
    return !profile.path.empty() || profile.guid.isNull() ? profile.path : profile.guid.str();
}

float PostProcessingVolume::getCurrentWeight() const{
    return PostProcessingScene::currentWeight(scene, entity);
}
