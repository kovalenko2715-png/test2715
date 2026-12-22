// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "SpringBones.h"

#include "Log.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;

SpringBones::SpringBones(Scene* scene, Entity entity): EntityHandle(scene, entity){
    if (!scene->findComponent<SpringBonesComponent>(entity)){
        scene->addComponent<SpringBonesComponent>(entity, {});
    }
}

SpringBones::~SpringBones(){
}

SpringBones::SpringBones(const SpringBones& rhs) = default;
SpringBones& SpringBones::operator=(const SpringBones& rhs) = default;

void SpringBones::setEnabled(bool enabled){
    getComponent<SpringBonesComponent>().enabled = enabled;
    markChanged<SpringBonesComponent>();
}

bool SpringBones::isEnabled() const{
    return getComponent<SpringBonesComponent>().enabled;
}

void SpringBones::reset(){
    getComponent<SpringBonesComponent>().resetRequested = true;
}

int SpringBones::getChainCount() const{
    return (int)getComponent<SpringBonesComponent>().chains.size();
}

int SpringBones::findChain(const std::string& name) const{
    const std::vector<SpringBoneChain>& chains = getComponent<SpringBonesComponent>().chains;
    for (size_t i = 0; i < chains.size(); i++) if (chains[i].name == name) return (int)i;
    return -1;
}

SpringBoneChain SpringBones::getChain(int index) const{
    const std::vector<SpringBoneChain>& chains = getComponent<SpringBonesComponent>().chains;
    if (index < 0 || (size_t)index >= chains.size()){
        Log::error("SpringBones '%s': no chain %d (it has %d)", scene->getEntityName(entity).c_str(), index, (int)chains.size());
        return SpringBoneChain();
    }
    return chains[(size_t)index];
}

void SpringBones::setChain(int index, const SpringBoneChain& chain){
    std::vector<SpringBoneChain>& chains = getComponent<SpringBonesComponent>().chains;
    if (index < 0 || (size_t)index >= chains.size()){
        Log::error("SpringBones '%s': no chain %d (it has %d)", scene->getEntityName(entity).c_str(), index, (int)chains.size());
        return;
    }
    auto unit = [](float value, float fallback){ return std::isfinite(value) ? std::min(std::max(value, 0.0f), 1.0f) : fallback; };
    SpringBoneChain value = chain;
    value.stiffness = unit(value.stiffness, chains[(size_t)index].stiffness);
    value.damping = unit(value.damping, chains[(size_t)index].damping);
    value.drag = unit(value.drag, chains[(size_t)index].drag);
    value.angleLimit = std::isfinite(value.angleLimit) ? std::min(std::max(value.angleLimit, 0.0f), 180.0f) : chains[(size_t)index].angleLimit;
    value.radius = std::isfinite(value.radius) ? std::max(value.radius, 0.0f) : chains[(size_t)index].radius;
    chains[(size_t)index] = value;
    markChanged<SpringBonesComponent>();
}

void SpringBones::addImpulse(Vector3 velocity){
    if (!std::isfinite(velocity.x) || !std::isfinite(velocity.y) || !std::isfinite(velocity.z)){
        Log::error("SpringBones '%s': addImpulse needs a finite velocity", scene->getEntityName(entity).c_str());
        return;
    }
    getComponent<SpringBonesComponent>().pendingImpulse += velocity;
}
