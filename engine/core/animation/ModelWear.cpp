// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ModelWear.h"

#include "Scene.h"
#include "animation/VertexAnimation.h"
#include "component/ModelComponent.h"
#include "component/Transform.h"
#include "component/VertexAnimatorComponent.h"
#include "math/Matrix4.h"
#include "math/Quaternion.h"
#include "math/Vector3.h"
#include "pose/HumanBones.h"
#include "pose/HumanoidMap.h"
#include "pose/ModelRig.h"
#include "subsystem/TransformPropagation.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cmath>
#include <map>
#include <set>

using namespace jasperengine;

namespace{

    const std::vector<Entity>& wearOwnJoints(const ModelSkinBinding& binding){
        return binding.ownJoints.empty() ? binding.joints : binding.ownJoints;
    }

    // the humanoid map of a model when every required slot maps ("" slots otherwise)
    bool wearHumanoidOf(Scene* scene, Entity model, pose::HumanoidMap& out){
        pose::ModelRigInfo info;
        std::vector<Entity> boneEntities;
        if (!pose::buildModelRig(scene, model, info, boneEntities, nullptr, nullptr)) return false;
        pose::Skeleton skeleton;
        std::vector<Entity> bones;
        if (!pose::buildSkeleton(scene, model, skeleton, bones)) return false;
        if (!pose::validateHumanoid(skeleton, info.humanoid, nullptr)) return false;
        out = info.humanoid;
        return true;
    }

    float wearAngleDegrees(const Quaternion& a, const Quaternion& b){
        const float dot = std::fabs(a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z);
        return 2.0f * std::acos(std::min(1.0f, dot)) * 57.2957795f;
    }

}

namespace jasperengine::anim{

std::string wearNameKey(const std::string& name){
    const size_t colon = name.rfind(':');
    std::string key = colon == std::string::npos ? name : name.substr(colon + 1);
    for (char& c : key) c = (char)std::tolower((unsigned char)c);
    return key;
}

std::vector<Entity> wearChain(Scene* scene, Entity wearer, Entity source, std::string* error){
    std::vector<Entity> chain;
    std::vector<Entity> seen = {wearer};
    Entity current = source;
    for (int guard = 0; current != NULL_ENTITY && guard < 64; guard++){
        if (!scene->isEntityCreated(current)){
            if (error) *error = "the Root Bone Source is not a GameObject of this scene";
            return {};
        }
        const ModelComponent* model = scene->findComponent<ModelComponent>(current);
        if (!model){
            if (error) *error = "\"" + scene->getEntityName(current) + "\" has no Model: the Root Bone Source is the GameObject holding the character's Model";
            return {};
        }
        if (std::find(seen.begin(), seen.end(), current) != seen.end()){
            // name the loop: wearer -> ... -> the repeated one
            std::string names;
            for (Entity entity : seen) names += "\"" + scene->getEntityName(entity) + "\" -> ";
            names += "\"" + scene->getEntityName(current) + "\"";
            if (error) *error = current == wearer && chain.empty() ? std::string("a model cannot wear its own skeleton")
                                                                     : "a cycle of Root Bone Sources: " + names;
            return {};
        }
        seen.push_back(current);
        chain.push_back(current);
        // a link whose own source was destroyed wears nothing
        current = model->wornSourceLost ? NULL_ENTITY : model->rootBoneSource;
    }
    return chain;
}

std::string wearSourceError(Scene* scene, Entity wearer, Entity source){
    if (source == NULL_ENTITY) return std::string();
    if (source == wearer) return "a model cannot wear its own skeleton";
    std::string error;
    wearChain(scene, wearer, source, &error);
    return error;
}

WearMatch matchWear(Scene* scene, Entity wearer, Entity source){
    WearMatch out;
    out.source = source;
    out.error = wearSourceError(scene, wearer, source);
    if (source == NULL_ENTITY && out.error.empty()) out.error = "no Root Bone Source";
    if (!out.error.empty()) return out;
    const ModelComponent* model = scene->findComponent<ModelComponent>(wearer);
    if (!model){
        out.error = "\"" + scene->getEntityName(wearer) + "\" has no Model";
        return out;
    }
    // a source that wears another wears it all the way: the bones that move are the chain's end's,
    // and an intermediate's own extra bones (they follow their matched parents)
    const std::vector<Entity> chain = wearChain(scene, wearer, source, nullptr);
    out.chain = chain;

    // the source's own nodes (its file's GameObjects), by name and by name key; the first in node
    // order wins a name twice
    std::map<std::string, Entity> byName, byKey;
    auto addCandidate = [&](Entity entity){
        if (entity == NULL_ENTITY || !scene->isEntityCreated(entity)) return;
        const std::string& name = scene->getEntityNameRef(entity);
        byName.emplace(name, entity);
        byKey.emplace(wearNameKey(name), entity);
    };
    for (auto it = chain.rbegin(); it != chain.rend(); ++it){
        const ModelComponent* from = scene->findComponent<ModelComponent>(*it);
        for (const auto& [node, entity] : from->nodesIdMapping) addCandidate(entity);
        for (const auto& [name, entity] : from->bonesNameMapping) addCandidate(entity);
        for (const ModelSkinBinding& binding : from->skinBindings) for (Entity joint : wearOwnJoints(binding)) addCandidate(joint);
    }
    const Entity end = chain.back();

    // the humanoid slot route, only when both have a full map
    pose::HumanoidMap wearerMap, sourceMap;
    bool humanoid = false;
    bool humanoidTried = false;

    std::map<Entity, Entity> matchOf;       // wearer joint -> source bone (NULL_ENTITY: none)
    std::set<Entity> viaHumanoid;
    out.joints.resize(model->skinBindings.size());
    for (size_t b = 0; b < model->skinBindings.size(); b++){
        const std::vector<Entity>& joints = wearOwnJoints(model->skinBindings[b]);
        out.joints[b].assign(joints.size(), NULL_ENTITY);
        for (size_t j = 0; j < joints.size(); j++){
            const Entity joint = joints[j];
            if (joint == NULL_ENTITY || !scene->isEntityCreated(joint)) continue;
            auto known = matchOf.find(joint);
            if (known == matchOf.end()){
                const std::string& name = scene->getEntityNameRef(joint);
                Entity found = NULL_ENTITY;
                auto exact = byName.find(name);
                if (exact != byName.end()) found = exact->second;
                if (found == NULL_ENTITY){
                    auto key = byKey.find(wearNameKey(name));
                    if (key != byKey.end()) found = key->second;
                }
                if (found == NULL_ENTITY){
                    if (!humanoidTried){
                        humanoidTried = true;
                        humanoid = wearHumanoidOf(scene, wearer, wearerMap) && wearHumanoidOf(scene, end, sourceMap);
                    }
                    if (humanoid){
                        for (int s = 0; s < pose::HUMAN_BONE_COUNT; s++){
                            if (wearerMap.bones[(size_t)s] != name || sourceMap.bones[(size_t)s].empty()) continue;
                            auto slot = byName.find(sourceMap.bones[(size_t)s]);
                            if (slot != byName.end()){
                                found = slot->second;
                                viaHumanoid.insert(joint);
                            }
                            break;
                        }
                    }
                }
                known = matchOf.emplace(joint, found).first;
                out.total++;
                if (found != NULL_ENTITY) out.matched++;
                else out.unmatched.push_back(name);
            }
            out.joints[b][j] = known->second;
        }
    }
    out.byHumanoid = (int)viaHumanoid.size();

    // the bind poses: each matched joint that a source skin binds too
    std::map<Entity, Matrix4> sourceBind;
    for (Entity link : chain){
        for (const ModelSkinBinding& binding : scene->getComponent<ModelComponent>(link).skinBindings){
            const std::vector<Entity>& joints = wearOwnJoints(binding);
            for (size_t j = 0; j < joints.size() && j < binding.inverseBindMatrices.size(); j++){
                sourceBind.emplace(joints[j], binding.inverseBindMatrices[j].inverse());
            }
        }
    }
    for (size_t b = 0; b < model->skinBindings.size(); b++){
        const ModelSkinBinding& binding = model->skinBindings[b];
        for (size_t j = 0; j < out.joints[b].size() && j < binding.inverseBindMatrices.size(); j++){
            auto bind = sourceBind.find(out.joints[b][j]);
            if (bind == sourceBind.end()) continue;
            Vector3 wp, ws, sp, ss;
            Quaternion wr, sr;
            binding.inverseBindMatrices[j].inverse().decompose(wp, ws, wr);
            bind->second.decompose(sp, ss, sr);
            const float distance = (wp - sp).length();
            const float angle = wearAngleDegrees(wr, sr);
            if (distance > out.bindDistance || angle > out.bindAngleDeg){
                const bool worse = distance / WEAR_BIND_DISTANCE + angle / WEAR_BIND_ANGLE_DEG >
                                   out.bindDistance / WEAR_BIND_DISTANCE + out.bindAngleDeg / WEAR_BIND_ANGLE_DEG;
                out.bindDistance = std::max(out.bindDistance, distance);
                out.bindAngleDeg = std::max(out.bindAngleDeg, angle);
                if (worse) out.worstBone = scene->getEntityName(wearOwnJoints(binding)[j]);
            }
        }
    }
    if (out.bindDistance > WEAR_BIND_DISTANCE || out.bindAngleDeg > WEAR_BIND_ANGLE_DEG){
        out.bindMismatch = true;
        char text[256];
        std::snprintf(text, sizeof(text), "the two rigs' bind poses differ by up to %.3f m and %.1f degrees (at %s): the outfit was made on "
                      "another rest pose and will distort; export it on the character's rest pose",
                      out.bindDistance, out.bindAngleDeg, out.worstBone.c_str());
        out.warnings.push_back(text);
    }

    // a source moved only by a Vertex Animator in Bones mode moves no bone
    if (const VertexAnimatorComponent* vat = scene->findComponent<VertexAnimatorComponent>(end)){
        if (vat->gpuMode == vat::VatMode::Bones){
            out.warnings.push_back("\"" + scene->getEntityName(end) + "\" plays a Vertex Animation in Bones mode, which moves no bone "
                                   "GameObject: the outfit stays in its bind pose there");
        }
    }
    return out;
}

void followWornBones(Scene* scene){
    auto models = scene->getComponentArray<ModelComponent>();
    int deepest = 0;
    for (size_t i = 0; i < models->size(); i++){
        const ModelComponent& model = models->getComponentFromIndex(i);
        if (!model.wornFollow.empty()) deepest = std::max(deepest, model.wornDepth);
    }
    // a source that wears another follows first (its own extra bones are the outer outfit's)
    for (int depth = deepest; depth >= 1; depth--){
        for (size_t i = 0; i < models->size(); i++){
            const ModelComponent& model = models->getComponentFromIndex(i);
            if (model.wornDepth != depth || model.wornSource == NULL_ENTITY) continue;
            for (const auto& [own, followed] : model.wornFollow){
                Transform* transform = scene->isEntityCreated(own) ? scene->findComponent<Transform>(own) : nullptr;
                if (!transform || !scene->isEntityCreated(followed) || !scene->findComponent<Transform>(followed)) continue;
                const TransformPose world = computeWorldPose(*scene, followed);
                Vector3 position = world.position;
                Quaternion rotation = world.rotation;
                if (transform->parent != NULL_ENTITY && scene->findComponent<Transform>(transform->parent)){
                    const TransformPose parent = computeWorldPose(*scene, transform->parent);
                    const Quaternion inverse = parent.rotation.inverse();
                    const Vector3 offset = inverse * (world.position - parent.position);
                    position = Vector3(parent.scale.x != 0.0f ? offset.x / parent.scale.x : offset.x,
                                       parent.scale.y != 0.0f ? offset.y / parent.scale.y : offset.y,
                                       parent.scale.z != 0.0f ? offset.z / parent.scale.z : offset.z);
                    rotation = (inverse * world.rotation).normalized();
                }
                if (transform->position != position || transform->rotation != rotation){
                    transform->position = position;
                    transform->rotation = rotation;
                    transform->needUpdate = true;
                }
            }
        }
    }
}

}
