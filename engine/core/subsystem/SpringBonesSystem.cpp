// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "SpringBonesSystem.h"

#include "Scene.h"
#include "animation/AnimatorInstance.h"
#include "animation/ModelWear.h"
#include "animation/SpringBones.h"
#include "component/AnimatorComponent.h"
#include "component/MeshComponent.h"
#include "component/ModelComponent.h"
#include "component/RagdollComponent.h"
#include "component/SpringBonesComponent.h"
#include "component/Transform.h"
#include "device/QualityResolver.h"
#include "subsystem/TransformPropagation.h"

#include <algorithm>
#include <unordered_map>

using namespace jasperengine;

SpringBonesSystem::SpringBonesSystem(Scene* scene): SubSystem(scene){
    signature.set(scene->getComponentId<SpringBonesComponent>());
    declareNoHookTypes();
}

SpringBonesSystem::~SpringBonesSystem(){
}

void SpringBonesSystem::load(){
}

void SpringBonesSystem::draw(){
}

void SpringBonesSystem::destroy(){
}

void SpringBonesSystem::reset(Entity entity){
    if (SpringBonesComponent* springs = scene->findComponent<SpringBonesComponent>(entity)) springs->resetRequested = true;
}

bool SpringBonesSystem::ragdollSimulated(Entity entity) const{
#ifndef JASPERENGINE_PHYSICS_3D
    // no ragdolls without the 3D physics module
    (void)entity;
    return false;
#else
    Entity current = entity;
    for (int guard = 0; current != NULL_ENTITY && guard < 4096; guard++){
        if (const RagdollComponent* ragdoll = scene->findComponent<RagdollComponent>(current)){
            if (ragdoll->simulated && ragdoll->appliedState == 1) return true;
        }
        const Transform* transform = scene->findComponent<Transform>(current);
        current = transform ? transform->parent : NULL_ENTITY;
    }
    return false;
#endif
}

bool SpringBonesSystem::animatorCulled(Entity entity) const{
    // the Animator on the GameObject or its nearest ancestor
    Entity current = entity;
    for (int guard = 0; current != NULL_ENTITY && guard < 4096; guard++){
        if (const AnimatorComponent* animator = scene->findComponent<AnimatorComponent>(current)){
            return animator->enabled && animator->runtime && animator->runtime->culled;
        }
        const Transform* transform = scene->findComponent<Transform>(current);
        current = transform ? transform->parent : NULL_ENTITY;
    }
    return false;
}

std::string SpringBonesSystem::pausedReason(Entity entity) const{
    const SpringBonesComponent* springs = scene->findComponent<SpringBonesComponent>(entity);
    if (!springs) return "no Spring Bones";
    if (!springs->enabled || !scene->isEntityActiveInHierarchy(entity)) return "disabled";
    if (!QualityResolver::springBones()) return "the Device Tier turns Spring Bones off";
    if (ragdollSimulated(entity)) return "a simulated Ragdoll owns the bones";
    if (animatorCulled(entity)) return "the Animator culls";
    return std::string();
}

void SpringBonesSystem::bind(Entity entity, SpringBonesComponent& springs){
    if (!springs.runtime) springs.runtime = std::make_shared<anim::SpringBonesRuntime>();
    anim::SpringBonesRuntime& runtime = *springs.runtime;
    // compared in place: no allocation while nothing changes
    bool sameChains = runtime.boundRoots.size() == springs.chains.size() && runtime.chains.size() == springs.chains.size();
    for (size_t c = 0; c < springs.chains.size() && sameChains; c++) sameChains = runtime.boundRoots[c] == springs.chains[c].rootBone;
    bool sameColliders = runtime.boundColliderBones.size() == springs.colliders.size();
    for (size_t k = 0; k < springs.colliders.size() && sameColliders; k++) sameColliders = runtime.boundColliderBones[k] == springs.colliders[k].bone;
    if (sameChains && sameColliders && runtime.wear == scene->getRigInputsRevision() && runtime.names == scene->nameRevision()){
        if (runtime.hierarchy == scene->hierarchyRevision()) return;
        // a hierarchy change elsewhere: the chains keep their bones while each still hangs where it did
        bool kept = true;
        for (const anim::SpringChainRuntime& chain : runtime.chains){
            for (size_t b = 0; b < chain.bones.size() && kept; b++){
                const Transform* transform = scene->isEntityCreated(chain.bones[b]) ? scene->findComponent<Transform>(chain.bones[b]) : nullptr;
                kept = transform && (b == 0 ? transform->parent == chain.rootParent : transform->parent == chain.bones[(size_t)chain.parents[b]]);
            }
        }
        for (Entity bone : runtime.colliderBones) kept = kept && (bone == NULL_ENTITY || scene->isEntityCreated(bone));
        if (kept){
            runtime.hierarchy = scene->hierarchyRevision();
    runtime.names = scene->nameRevision();
            return;
        }
    }
    // the colliders' bones, found once
    runtime.boundColliderBones.clear();
    runtime.colliderBones.clear();
    for (const SpringBoneCollider& collider : springs.colliders){
        runtime.boundColliderBones.push_back(collider.bone);
        runtime.colliderBones.push_back(collider.bone.empty() ? entity : anim::findSpringBone(scene, entity, collider.bone));
    }

    bool bonesChanged = !sameChains;
    std::vector<anim::SpringChainRuntime> previous = std::move(runtime.chains);
    runtime.chains.clear();
    runtime.chains.resize(springs.chains.size());
    for (size_t c = 0; c < springs.chains.size(); c++){
        anim::SpringChainRuntime& chain = runtime.chains[c];
        std::vector<Entity> bones;
        std::vector<int> parents;
        chain.valid = anim::springChainBones(scene, entity, springs.chains[c], bones, parents);
        // the same bones keep their state (a hierarchy change elsewhere)
        if (sameChains && c < previous.size() && previous[c].bones == bones && previous[c].parents == parents){
            chain = std::move(previous[c]);
            continue;
        }
        bonesChanged = true;
        // a chain that leaves gives its bones back
        if (c < previous.size()){
            anim::SpringChainRuntime& old = previous[c];
            for (size_t b = 0; b < old.bones.size() && b < old.wrote.size(); b++){
                Transform* transform = scene->isEntityCreated(old.bones[b]) ? scene->findComponent<Transform>(old.bones[b]) : nullptr;
                if (transform && old.wrote[b] && transform->rotation == old.lastWritten[b]){
                    transform->rotation = old.lastAnimated[b];
                    transform->needUpdate = true;
                }
            }
        }
        chain.bones = bones;
        chain.parents = parents;
        const Transform* rootTransform = bones.empty() ? nullptr : scene->findComponent<Transform>(bones[0]);
        chain.rootParent = rootTransform ? rootTransform->parent : NULL_ENTITY;
        chain.sim.build(parents);
        chain.pose.localPosition.assign(bones.size(), Vector3(0, 0, 0));
        chain.pose.localRotation.assign(bones.size(), Quaternion());
        chain.pose.localScale.assign(bones.size(), Vector3(1, 1, 1));
        chain.lastWritten.assign(bones.size(), Quaternion());
        chain.lastAnimated.assign(bones.size(), Quaternion());
        chain.wrote.assign(bones.size(), 0);
        chain.localOut.assign(bones.size(), Quaternion());
        chain.worldOut.assign(bones.size(), Matrix4());
    }
    // chains removed give their bones back too
    for (size_t c = springs.chains.size(); c < previous.size(); c++){
        anim::SpringChainRuntime& old = previous[c];
        for (size_t b = 0; b < old.bones.size() && b < old.wrote.size(); b++){
            Transform* transform = scene->isEntityCreated(old.bones[b]) ? scene->findComponent<Transform>(old.bones[b]) : nullptr;
            if (transform && old.wrote[b] && transform->rotation == old.lastWritten[b]){
                transform->rotation = old.lastAnimated[b];
                transform->needUpdate = true;
            }
        }
    }
    runtime.boundRoots.clear();
    for (const SpringBoneChain& chain : springs.chains) runtime.boundRoots.push_back(chain.rootBone);
    runtime.hierarchy = scene->hierarchyRevision();
    // the Animators that must write these bones (Write Bones Exposed) bind again
    if (bonesChanged) scene->bumpRigInputsRevision();
    runtime.wear = scene->getRigInputsRevision();

    // the skin joints on simulated bones, of every model (an outfit wearing them too)
    runtime.patches.clear();
    std::unordered_map<Entity, std::pair<uint32_t, uint32_t>> boneOf;
    for (size_t c = 0; c < runtime.chains.size(); c++){
        for (size_t b = 0; b < runtime.chains[c].bones.size(); b++) boneOf.emplace(runtime.chains[c].bones[b], std::make_pair((uint32_t)c, (uint32_t)b));
    }
    auto models = scene->getComponentArray<ModelComponent>();
    for (size_t i = 0; i < models->size(); i++){
        const ModelComponent& model = models->getComponentFromIndex(i);
        for (size_t s = 0; s < model.skinBindings.size(); s++){
            const ModelSkinBinding& binding = model.skinBindings[s];
            for (size_t j = 0; j < binding.joints.size(); j++){
                auto found = boneOf.find(binding.joints[j]);
                if (found == boneOf.end()) continue;
                runtime.patches.push_back({models->getEntity(i), (uint32_t)s, (uint32_t)j, found->second.first, found->second.second});
            }
        }
    }
    runtime.colliders.reserve(springs.colliders.size());
}

void SpringBonesSystem::stop(SpringBonesComponent& springs){
    if (!springs.runtime) return;
    for (anim::SpringChainRuntime& chain : springs.runtime->chains){
        if (!chain.active) continue;
        // the bones show the animation again (a bone no driver writes would keep the spring's turn)
        for (size_t b = 0; b < chain.bones.size(); b++){
            Transform* transform = scene->isEntityCreated(chain.bones[b]) ? scene->findComponent<Transform>(chain.bones[b]) : nullptr;
            if (transform && chain.wrote[b] && transform->rotation == chain.lastWritten[b]){
                transform->rotation = chain.lastAnimated[b];
                transform->needUpdate = true;
            }
            chain.wrote[b] = 0;
        }
        chain.active = false;
        chain.sim.fresh = true;
    }
    springs.runtime->active = false;
}

void SpringBonesSystem::simulate(Entity entity, SpringBonesComponent& springs, float dt){
    anim::SpringBonesRuntime& runtime = *springs.runtime;
    runtime.colliders.clear();
    for (size_t k = 0; k < springs.colliders.size() && k < runtime.colliderBones.size(); k++){
        anim::SpringColliderWorld world;
        if (anim::springColliderWorldOn(scene, runtime.colliderBones[k], springs.colliders[k], world)) runtime.colliders.push_back(world);
    }
    const Vector3 impulse = springs.pendingImpulse;
    springs.pendingImpulse = Vector3(0, 0, 0);
    const bool reset = springs.resetRequested;
    springs.resetRequested = false;
    for (size_t c = 0; c < runtime.chains.size() && c < springs.chains.size(); c++){
        anim::SpringChainRuntime& chain = runtime.chains[c];
        const SpringBoneChain& def = springs.chains[c];
        if (!chain.valid || chain.bones.empty()) continue;
        if (!def.enabled){
            if (chain.active){
                for (size_t b = 0; b < chain.bones.size(); b++){
                    Transform* transform = scene->findComponent<Transform>(chain.bones[b]);
                    if (transform && chain.wrote[b] && transform->rotation == chain.lastWritten[b]){
                        transform->rotation = chain.lastAnimated[b];
                        transform->needUpdate = true;
                    }
                    chain.wrote[b] = 0;
                }
                chain.active = false;
            }
            chain.sim.fresh = true;
            continue;
        }
        // the pose the drivers left (D6)
        bool ok = true;
        for (size_t b = 0; b < chain.bones.size() && ok; b++){
            Transform* transform = scene->findComponent<Transform>(chain.bones[b]);
            if (!transform){
                ok = false;
                break;
            }
            if (!(chain.wrote[b] && transform->rotation == chain.lastWritten[b])) chain.lastAnimated[b] = transform->rotation;
            chain.pose.localPosition[b] = transform->position;
            chain.pose.localRotation[b] = chain.lastAnimated[b];
            chain.pose.localScale[b] = transform->scale;
        }
        if (!ok) continue;
        const Transform& root = scene->getComponent<Transform>(chain.bones[0]);
        if (root.parent != NULL_ENTITY && scene->findComponent<Transform>(root.parent)){
            const TransformPose parent = computeWorldPose(*scene, root.parent);
            chain.pose.parentPosition = parent.position;
            chain.pose.parentRotation = parent.rotation;
            chain.pose.parentScale = parent.scale;
        }
        if (reset || !chain.active) chain.sim.fresh = true;
        chain.sim.setAnimated(chain.pose);
        chain.sim.advance(dt, anim::springSettingsOf(def), runtime.colliders, springs.teleportDistance, impulse);
        chain.sim.solve(chain.pose, chain.localOut, chain.worldOut);
        for (size_t b = 0; b < chain.bones.size(); b++){
            Transform& transform = scene->getComponent<Transform>(chain.bones[b]);
            if (transform.rotation != chain.localOut[b]){
                transform.rotation = chain.localOut[b];
                transform.needUpdate = true;
            }
            chain.lastWritten[b] = chain.localOut[b];
            chain.wrote[b] = 1;
        }
        chain.active = true;
    }
    // skins whose palette an Animator wrote from its own pose: the simulated joints from here
    for (const anim::SpringSkinPatch& patch : runtime.patches){
        const anim::SpringChainRuntime& chain = runtime.chains[patch.chain];
        if (!chain.active) continue;
        ModelComponent* model = scene->findComponent<ModelComponent>(patch.model);
        if (!model || patch.binding >= model->skinBindings.size()) continue;
        const ModelSkinBinding& binding = model->skinBindings[patch.binding];
        if (!binding.animatorDriven || patch.joint >= binding.inverseBindMatrices.size()) continue;
        MeshComponent* mesh = scene->findComponent<MeshComponent>(binding.mesh);
        if (!mesh || !mesh->bonesMatrix.validIndex((int)patch.joint) || !scene->findComponent<Transform>(binding.mesh)) continue;
        const Matrix4 inverseMesh = computeWorldPose(*scene, binding.mesh).modelMatrix.inverse();
        mesh->bonesMatrix[patch.joint] = inverseMesh * chain.worldOut[patch.bone] * binding.inverseBindMatrices[patch.joint];
        mesh->needUpdateBones = true;
        mesh->needUpdateAABB = true;
    }
    runtime.active = true;
}

void SpringBonesSystem::update(double dt){
    if (paused) return;
    // worn outfits' own bones that carry something else follow the character first (Wear on
    // Skeleton R3), so Spring Bones on an outfit's cape see where it hangs
    anim::followWornBones(scene);
    auto components = scene->getComponentArray<SpringBonesComponent>();
    if (components->size() == 0) return;
    const bool tier = QualityResolver::springBones();
    for (size_t i = 0; i < components->size(); i++){
        SpringBonesComponent& springs = components->getComponentFromIndex(i);
        const Entity entity = components->getEntity(i);
        // on or off changes what an Animator in Write Bones Exposed writes for the chains
        if (!springs.runtime) springs.runtime = std::make_shared<anim::SpringBonesRuntime>();
        if (springs.runtime->writes != (springs.enabled && tier)){
            springs.runtime->writes = springs.enabled && tier;
            scene->bumpRigInputsRevision();
        }
        const bool run = springs.enabled && tier && scene->isEntityActiveInHierarchy(entity) && !ragdollSimulated(entity) &&
                         !animatorCulled(entity);
        if (!run){
            stop(springs);
            continue;
        }
        bind(entity, springs);
        simulate(entity, springs, (float)dt);
    }
}
