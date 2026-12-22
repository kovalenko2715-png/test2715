// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "SpringBones.h"

#include "Scene.h"
#include "animation/ClipBinding.h"
#include "component/SpringBonesComponent.h"
#include "component/Transform.h"
#include "device/QualityResolver.h"
#include "subsystem/TransformPropagation.h"

#include <algorithm>
#include <cctype>
#include <cmath>

using namespace jasperengine;

namespace{

    constexpr float kSpringEpsilon = 1e-6f;
    constexpr float kSpringDegreesPerRadian = 57.29577951f;

    float springClamp01(float value, float fallback){
        return std::isfinite(value) ? std::min(std::max(value, 0.0f), 1.0f) : fallback;
    }

    Vector3 springMul(const Vector3& a, const Vector3& b){
        return Vector3(a.x * b.x, a.y * b.y, a.z * b.z);
    }

    // the shortest rotation taking direction a onto direction b (both normalized)
    Quaternion springFromTo(const Vector3& a, const Vector3& b){
        const float d = a.dotProduct(b);
        if (d < -0.999999f){
            Vector3 axis = Vector3(1.0f, 0.0f, 0.0f).crossProduct(a);
            if (axis.length() < 1e-4f) axis = Vector3(0.0f, 1.0f, 0.0f).crossProduct(a);
            axis = axis.normalized();
            return Quaternion(0.0f, axis.x, axis.y, axis.z);
        }
        const Vector3 c = a.crossProduct(b);
        return Quaternion(1.0f + d, c.x, c.y, c.z).normalized();
    }

    Quaternion springConj(const Quaternion& q){
        return Quaternion(q.w, -q.x, -q.y, -q.z);
    }

    Vector3 springClosestOnSegment(const Vector3& a, const Vector3& b, const Vector3& p){
        const Vector3 ab = b - a;
        const float lengthSq = ab.dotProduct(ab);
        if (lengthSq < kSpringEpsilon) return a;
        const float t = std::min(std::max((p - a).dotProduct(ab) / lengthSq, 0.0f), 1.0f);
        return a + ab * t;
    }

    float springAngleBetween(const Vector3& a, const Vector3& b){
        const float la = a.length(), lb = b.length();
        if (la < kSpringEpsilon || lb < kSpringEpsilon) return 0.0f;
        const float c = std::min(1.0f, std::max(-1.0f, a.dotProduct(b) / (la * lb)));
        return std::acos(c) * kSpringDegreesPerRadian;
    }

    // the tip's offset in its leaf bone's space: the parent-to-leaf offset continued
    Vector3 springTipOffset(const Vector3& localPosition, const Quaternion& localRotation){
        return springConj(localRotation.normalized()) * localPosition;
    }

    // lower-case word tokens of a bone name ("Hair_01", "ponyTail2", "mixamorig:LeftEar")
    std::vector<std::string> springNameTokens(const std::string& name){
        std::vector<std::string> out;
        std::string current;
        const size_t colon = name.rfind(':');
        const std::string text = colon == std::string::npos ? name : name.substr(colon + 1);
        for (size_t i = 0; i < text.size(); i++){
            const unsigned char c = (unsigned char)text[i];
            const bool letter = std::isalpha(c) != 0;
            const bool upper = std::isupper(c) != 0;
            if (!letter || (upper && !current.empty() && std::islower((unsigned char)text[i - 1]))){
                if (!current.empty()) out.push_back(current);
                current.clear();
            }
            if (letter) current += (char)std::tolower(c);
        }
        if (!current.empty()) out.push_back(current);
        return out;
    }

    bool isSpringBoneName(const std::string& name){
        static const char* const kWords[] = {"hair", "ponytail", "tail", "ear", "ears", "skirt", "cape", "cloth", "antenna", "braid", "tassel"};
        for (const std::string& token : springNameTokens(name)){
            for (const char* word : kWords){
                if (token == word) return true;
            }
            // "ponytail", "hairtail": a word inside a longer token (not "ear" inside "rear")
            for (const char* word : {"hair", "tail", "skirt", "cape", "antenna", "braid"}){
                if (token.find(word) != std::string::npos) return true;
            }
        }
        return false;
    }

}

namespace jasperengine::anim{

SpringSettings springSettingsOf(const SpringBoneChain& chain){
    SpringSettings out;
    out.stiffness = springClamp01(chain.stiffness, 0.1f);
    out.damping = springClamp01(chain.damping, 0.2f);
    out.drag = springClamp01(chain.drag, 0.4f);
    out.gravity = (std::isfinite(chain.gravity.x) && std::isfinite(chain.gravity.y) && std::isfinite(chain.gravity.z)) ? chain.gravity
                                                                                                                       : Vector3(0.0f, -9.81f, 0.0f);
    out.angleLimit = std::isfinite(chain.angleLimit) ? std::min(std::max(chain.angleLimit, 0.0f), 180.0f) : 60.0f;
    out.radius = std::isfinite(chain.radius) ? std::max(chain.radius, 0.0f) : 0.02f;
    return out;
}

void SpringChainSim::build(const std::vector<int>& parents){
    boneParent = parents;
    const size_t bones = parents.size();
    particleParent.assign(bones, -1);
    particleBone.assign(bones, -1);
    tipOf.assign(bones, -1);
    aimOf.assign(bones, -1);
    std::vector<int> children(bones, 0);
    for (size_t i = 0; i < bones; i++){
        particleParent[i] = parents[i];
        particleBone[i] = (int)i;
        if (parents[i] >= 0){
            children[(size_t)parents[i]]++;
            if (aimOf[(size_t)parents[i]] < 0) aimOf[(size_t)parents[i]] = (int)i;
        }
    }
    for (size_t i = 0; i < bones; i++){
        if (children[i] > 0) continue;
        aimOf[i] = (int)particleParent.size();
        particleParent.push_back((int)i);
        particleBone.push_back(-1);
        tipOf.push_back((int)i);
    }
    const size_t count = particleParent.size();
    position.assign(count, Vector3(0, 0, 0));
    previous.assign(count, Vector3(0, 0, 0));
    stepStart.assign(count, Vector3(0, 0, 0));
    animated.assign(count, Vector3(0, 0, 0));
    display.assign(count, Vector3(0, 0, 0));
    boneWorldPosition.assign(bones, Vector3(0, 0, 0));
    boneWorldRotation.assign(bones, Quaternion());
    boneWorldScale.assign(bones, Vector3(1, 1, 1));
    solvedPosition.assign(bones, Vector3(0, 0, 0));
    solvedRotation.assign(bones, Quaternion());
    solvedScale.assign(bones, Vector3(1, 1, 1));
    accumulator = 0.0f;
    fresh = true;
}

void SpringChainSim::setAnimated(const SpringBonePose& pose){
    const size_t bones = boneParent.size();
    for (size_t i = 0; i < bones && i < pose.localPosition.size(); i++){
        const int parent = boneParent[i];
        const Vector3 pPos = parent < 0 ? pose.parentPosition : boneWorldPosition[(size_t)parent];
        const Quaternion pRot = parent < 0 ? pose.parentRotation : boneWorldRotation[(size_t)parent];
        const Vector3 pScale = parent < 0 ? pose.parentScale : boneWorldScale[(size_t)parent];
        boneWorldPosition[i] = pPos + pRot * springMul(pScale, pose.localPosition[i]);
        boneWorldRotation[i] = (pRot * pose.localRotation[i]).normalized();
        boneWorldScale[i] = springMul(pScale, pose.localScale[i]);
        animated[i] = boneWorldPosition[i];
    }
    for (size_t p = bones; p < particleParent.size(); p++){
        const size_t leaf = (size_t)tipOf[p];
        animated[p] = boneWorldPosition[leaf] +
                      boneWorldRotation[leaf] * springMul(boneWorldScale[leaf], springTipOffset(pose.localPosition[leaf], pose.localRotation[leaf]));
    }
}

void SpringChainSim::reset(){
    position = animated;
    previous = animated;
    stepStart = animated;
    display = animated;
    accumulator = 0.0f;
    fresh = false;
    lastRoot = animated.empty() ? Vector3(0, 0, 0) : animated[0];
}

int SpringChainSim::advance(float dt, const SpringSettings& settings, const std::vector<SpringColliderWorld>& colliders, float teleportDistance,
                            const Vector3& impulse){
    if (animated.empty()) return 0;
    if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
    const Vector3 rootMove = animated[0] - lastRoot;
    if (fresh || dt > SPRING_MAX_FRAME || !(rootMove.length() <= std::max(teleportDistance, 0.0f))){
        reset();
        return 0;
    }
    lastRoot = animated[0];
    // Drag: the part of the root's movement the free particles are carried with (no velocity)
    const Vector3 carry = rootMove * (1.0f - settings.drag);
    const bool kick = impulse.x != 0.0f || impulse.y != 0.0f || impulse.z != 0.0f;
    for (size_t p = 1; p < position.size(); p++){
        position[p] += carry;
        previous[p] += carry;
        stepStart[p] += carry;
        if (kick) previous[p] -= impulse * SPRING_STEP;
    }
    accumulator += dt;
    int steps = (int)std::floor(accumulator / SPRING_STEP);
    if (steps > SPRING_MAX_STEPS){
        steps = SPRING_MAX_STEPS;
        accumulator = 0.0f;
    }else{
        accumulator -= (float)steps * SPRING_STEP;
        accumulator = std::max(accumulator, 0.0f);
    }
    for (int s = 0; s < steps; s++){
        stepStart = position;
        step(settings, colliders);
    }
    const float alpha = std::min(accumulator / SPRING_STEP, 1.0f);
    for (size_t p = 0; p < position.size(); p++) display[p] = stepStart[p] + (position[p] - stepStart[p]) * alpha;
    display[0] = animated[0];
    return steps;
}

void SpringChainSim::step(const SpringSettings& settings, const std::vector<SpringColliderWorld>& colliders){
    position[0] = animated[0];
    previous[0] = animated[0];
    const Vector3 gravityStep = settings.gravity * (SPRING_STEP * SPRING_STEP);
    const bool limited = settings.angleLimit < 180.0f;
    const float limit = settings.angleLimit / kSpringDegreesPerRadian;
    const float cosLimit = std::cos(limit), sinLimit = std::sin(limit);
    for (size_t p = 1; p < position.size(); p++){
        const size_t parent = (size_t)particleParent[p];
        const Vector3 velocity = (position[p] - previous[p]) * (1.0f - settings.damping);
        previous[p] = position[p];
        Vector3 next = position[p] + velocity + gravityStep;
        const Vector3 rest = animated[p] - animated[parent];
        const float restLength = rest.length();
        // the pull back toward where the animation puts it, from the simulated parent
        next += (position[parent] + rest - next) * settings.stiffness;
        if (restLength > kSpringEpsilon){
            const Vector3 restDir = rest / restLength;
            Vector3 dir = next - position[parent];
            const float length = dir.length();
            dir = length > kSpringEpsilon ? dir / length : restDir;
            if (limited){
                const float c = dir.dotProduct(restDir);
                if (c < cosLimit){
                    Vector3 side = dir - restDir * c;
                    const float sideLength = side.length();
                    if (sideLength > kSpringEpsilon) side = side / sideLength;
                    else{
                        side = Vector3(1.0f, 0.0f, 0.0f).crossProduct(restDir);
                        if (side.length() < 1e-4f) side = Vector3(0.0f, 0.0f, 1.0f).crossProduct(restDir);
                        side = side.normalized();
                    }
                    dir = restDir * cosLimit + side * sinLimit;
                }
            }
            next = position[parent] + dir * restLength;
        }
        // colliders push the bone out (its radius included) and its length holds again: a few
        // rounds, so the length does not pull it back in
        for (int round = 0; round < 4 && !colliders.empty(); round++){
            bool pushed = false;
            for (const SpringColliderWorld& collider : colliders){
                const Vector3 closest = springClosestOnSegment(collider.a, collider.b, next);
                Vector3 away = next - closest;
                const float minimum = collider.radius + settings.radius;
                const float distance = away.length();
                if (distance >= minimum) continue;
                away = distance > kSpringEpsilon ? away / distance : Vector3(0.0f, 1.0f, 0.0f);
                next = closest + away * minimum;
                pushed = true;
            }
            if (!pushed) break;
            if (restLength > kSpringEpsilon){
                Vector3 dir = next - position[parent];
                const float length = dir.length();
                if (length > kSpringEpsilon) next = position[parent] + dir * (restLength / length);
            }
        }
        position[p] = next;
    }
}

void SpringChainSim::solve(const SpringBonePose& pose, std::vector<Quaternion>& localRotation, std::vector<Matrix4>& world) const{
    const size_t bones = boneParent.size();
    localRotation.resize(bones);
    world.resize(bones);
    std::vector<Vector3>& positions = solvedPosition;
    std::vector<Quaternion>& rotations = solvedRotation;
    std::vector<Vector3>& scales = solvedScale;
    for (size_t i = 0; i < bones; i++){
        const int parent = boneParent[i];
        const Vector3 pPos = parent < 0 ? pose.parentPosition : positions[(size_t)parent];
        const Quaternion pRot = parent < 0 ? pose.parentRotation : rotations[(size_t)parent];
        const Vector3 pScale = parent < 0 ? pose.parentScale : scales[(size_t)parent];
        const Vector3 pos = pPos + pRot * springMul(pScale, pose.localPosition[i]);
        Quaternion rot = (pRot * pose.localRotation[i]).normalized();
        const Vector3 scale = springMul(pScale, pose.localScale[i]);
        const int aim = aimOf[i];
        if (aim >= 0){
            const int child = particleBone[(size_t)aim];
            const Vector3 offset = child >= 0 ? pose.localPosition[(size_t)child] : springTipOffset(pose.localPosition[i], pose.localRotation[i]);
            Vector3 now = rot * springMul(scale, offset);
            Vector3 want = display[(size_t)aim] - pos;
            const float nowLength = now.length(), wantLength = want.length();
            if (nowLength > kSpringEpsilon && wantLength > kSpringEpsilon){
                rot = (springFromTo(now / nowLength, want / wantLength) * rot).normalized();
            }
        }
        positions[i] = pos;
        rotations[i] = rot;
        scales[i] = scale;
        localRotation[i] = (springConj(pRot) * rot).normalized();
        world[i] = Matrix4::composeTRS(pos, rot, scale);
    }
}

float SpringChainSim::deflection(size_t particle) const{
    if (particle == 0 || particle >= particleParent.size()) return 0.0f;
    const size_t parent = (size_t)particleParent[particle];
    return springAngleBetween(display[particle] - display[parent], animated[particle] - animated[parent]);
}

namespace{

    // a chain's bones as the scene holds them now, and the world pose of its root's parent
    void springPoseFromScene(Scene* scene, const std::vector<Entity>& bones, SpringBonePose& pose){
        pose.localPosition.resize(bones.size());
        pose.localRotation.resize(bones.size());
        pose.localScale.resize(bones.size());
        for (size_t b = 0; b < bones.size(); b++){
            const Transform& transform = scene->getComponent<Transform>(bones[b]);
            pose.localPosition[b] = transform.position;
            pose.localRotation[b] = transform.rotation;
            pose.localScale[b] = transform.scale;
        }
        const Transform& root = scene->getComponent<Transform>(bones[0]);
        if (root.parent != NULL_ENTITY && scene->findComponent<Transform>(root.parent)){
            const TransformPose parent = computeWorldPose(*scene, root.parent);
            pose.parentPosition = parent.position;
            pose.parentRotation = parent.rotation;
            pose.parentScale = parent.scale;
        }else{
            pose.parentPosition = Vector3(0, 0, 0);
            pose.parentRotation = Quaternion();
            pose.parentScale = Vector3(1, 1, 1);
        }
    }

}

std::vector<SpringChainReport> simulateSpringBones(Scene* scene, Entity owner, const SpringBonesComponent& springs, float seconds,
                                                   const Vector3& impulse){
    std::vector<SpringChainReport> out;
    std::vector<SpringColliderWorld> colliders;
    for (const SpringBoneCollider& collider : springs.colliders){
        SpringColliderWorld world;
        if (springColliderWorld(scene, owner, collider, world)) colliders.push_back(world);
    }
    const int steps = std::max(1, (int)std::lround(std::max(seconds, 0.0f) / SPRING_STEP));
    const int window = (int)std::lround(0.25f / SPRING_STEP);
    constexpr float kSettled = 0.5f;
    for (size_t c = 0; c < springs.chains.size(); c++){
        const SpringBoneChain& chain = springs.chains[c];
        SpringChainReport report;
        report.name = chain.name;
        report.root = chain.rootBone;
        std::vector<Entity> bones;
        std::vector<int> parents;
        if (!springChainBones(scene, owner, chain, bones, parents)){
            out.push_back(report);
            continue;
        }
        report.found = true;
        report.bones = (int)bones.size();
        SpringChainSim sim;
        sim.build(parents);
        SpringBonePose pose;
        springPoseFromScene(scene, bones, pose);
        // running (Play): the bones hold the spring's own turn; the pose is what the drivers left
        if (springs.runtime && c < springs.runtime->chains.size()){
            const SpringChainRuntime& live = springs.runtime->chains[c];
            if (live.active && live.bones == bones){
                for (size_t b = 0; b < bones.size(); b++) if (live.wrote[b]) pose.localRotation[b] = live.lastAnimated[b];
            }
        }
        sim.setAnimated(pose);
        sim.reset();
        const SpringSettings settings = springSettingsOf(chain);
        for (size_t p = 1; p < sim.position.size(); p++) sim.previous[p] -= impulse * SPRING_STEP;
        const size_t particles = sim.particleCount();
        std::vector<float> deflections((size_t)steps * particles, 0.0f);
        // each bone's direction (a bone circling at a constant angle has not settled)
        std::vector<Vector3> directions((size_t)steps * particles, Vector3(0, 0, 0));
        for (int s = 0; s < steps; s++){
            sim.step(settings, colliders);
            sim.display = sim.position;
            for (size_t p = 1; p < particles; p++){
                const float d = sim.deflection(p);
                deflections[(size_t)s * particles + p] = d;
                directions[(size_t)s * particles + p] = sim.position[p] - sim.position[(size_t)sim.particleParent[p]];
                report.maxDeflection = std::max(report.maxDeflection, d);
                if (settings.angleLimit < 180.0f && d >= settings.angleLimit - 0.5f) report.atLimit = true;
            }
        }
        const float* last = deflections.data() + (size_t)(steps - 1) * particles;
        for (size_t p = 1; p < particles; p++) report.finalDeflection = std::max(report.finalDeflection, last[p]);
        // settled: every bone within kSettled of its end from some step on, and for the last window
        int from = steps;
        for (int s = steps - 1; s >= 0; s--){
            bool near = true;
            for (size_t p = 1; p < particles && near; p++){
                near = springAngleBetween(directions[(size_t)s * particles + p], directions[(size_t)(steps - 1) * particles + p]) <= kSettled;
            }
            if (!near) break;
            from = s;
        }
        report.settled = steps - from >= std::min(window, steps);
        report.settleSeconds = report.settled ? (float)from * SPRING_STEP : -1.0f;
        out.push_back(report);
    }
    return out;
}

Entity findSpringBone(Scene* scene, Entity owner, const std::string& name){
    if (owner == NULL_ENTITY || name.empty()) return NULL_ENTITY;
    // breadth first: the nearest of several bones with the name
    std::vector<Entity> level = {owner};
    for (int depth = 0; depth < 256 && !level.empty(); depth++){
        std::vector<Entity> next;
        for (Entity entity : level){
            if (scene->getEntityNameRef(entity) == name) return entity;
            for (Entity child : getChildren(scene, entity)) next.push_back(child);
        }
        level.swap(next);
    }
    return NULL_ENTITY;
}

bool springChainBones(Scene* scene, Entity owner, const SpringBoneChain& chain, std::vector<Entity>& bones, std::vector<int>& parents){
    bones.clear();
    parents.clear();
    const Entity root = findSpringBone(scene, owner, chain.rootBone);
    if (root == NULL_ENTITY || !scene->findComponent<Transform>(root)) return false;
    // depth first, parents first
    std::vector<std::pair<Entity, int>> stack = {{root, -1}};
    while (!stack.empty() && bones.size() < 1024){
        const auto [entity, parent] = stack.back();
        stack.pop_back();
        if (!scene->findComponent<Transform>(entity)) continue;
        const int index = (int)bones.size();
        bones.push_back(entity);
        parents.push_back(parent);
        std::vector<Entity> children = getChildren(scene, entity);
        for (auto it = children.rbegin(); it != children.rend(); ++it) stack.push_back({*it, index});
    }
    return true;
}

bool springColliderWorld(Scene* scene, Entity owner, const SpringBoneCollider& collider, SpringColliderWorld& out){
    return springColliderWorldOn(scene, collider.bone.empty() ? owner : findSpringBone(scene, owner, collider.bone), collider, out);
}

bool springColliderWorldOn(Scene* scene, Entity bone, const SpringBoneCollider& collider, SpringColliderWorld& out){
    if (bone == NULL_ENTITY || !scene->isEntityCreated(bone) || !scene->findComponent<Transform>(bone)) return false;
    const TransformPose pose = computeWorldPose(*scene, bone);
    const float scale = std::max(std::fabs(pose.scale.x), std::max(std::fabs(pose.scale.y), std::fabs(pose.scale.z)));
    const Vector3 centre = pose.position + pose.rotation * springMul(pose.scale, collider.offset);
    out.radius = std::max(collider.radius, 0.0f) * scale;
    if (collider.shape == SpringColliderShape::CAPSULE && collider.length > 0.0f){
        const Vector3 axis = collider.direction == CapsuleDirection::X_AXIS ? Vector3(1, 0, 0)
                           : collider.direction == CapsuleDirection::Z_AXIS ? Vector3(0, 0, 1) : Vector3(0, 1, 0);
        const Vector3 half = pose.rotation * (axis * (collider.length * 0.5f * scale));
        out.a = centre - half;
        out.b = centre + half;
    }else{
        out.a = out.b = centre;
    }
    return true;
}

bool applySpringPreset(const std::string& preset, SpringBoneChain& chain){
    std::string key = preset;
    for (char& c : key) c = (char)std::tolower((unsigned char)c);
    struct Preset{ const char* name; float stiffness, damping, drag, angleLimit, gravity, radius; };
    static const Preset kPresets[] = {
        {"hair", 0.08f, 0.15f, 0.6f, 70.0f, -9.81f, 0.02f},
        {"tail", 0.2f, 0.25f, 0.4f, 50.0f, -4.0f, 0.03f},
        {"cloth", 0.05f, 0.3f, 0.7f, 80.0f, -9.81f, 0.03f},
        {"antenna", 0.4f, 0.1f, 0.2f, 40.0f, 0.0f, 0.01f},
    };
    for (const Preset& p : kPresets){
        if (key != p.name) continue;
        chain.stiffness = p.stiffness;
        chain.damping = p.damping;
        chain.drag = p.drag;
        chain.angleLimit = p.angleLimit;
        chain.gravity = Vector3(0.0f, p.gravity, 0.0f);
        chain.radius = p.radius;
        return true;
    }
    return false;
}

const std::vector<std::string>& springPresetNames(){
    static const std::vector<std::string> names = {"hair", "tail", "cloth", "antenna"};
    return names;
}

std::string springPresetFor(const std::string& boneName){
    for (const std::string& token : springNameTokens(boneName)){
        if (token.find("antenna") != std::string::npos) return "antenna";
        if (token.find("skirt") != std::string::npos || token.find("cape") != std::string::npos || token.find("cloth") != std::string::npos ||
                token == "tassel") return "cloth";
        if (token.find("tail") != std::string::npos && token.find("pony") == std::string::npos && token.find("hair") == std::string::npos) return "tail";
    }
    return "hair";
}

SpringBoneChain springChainFor(const std::string& boneName, const std::string& preset){
    SpringBoneChain chain;
    chain.name = boneName;
    chain.rootBone = boneName;
    applySpringPreset(preset.empty() ? springPresetFor(boneName) : preset, chain);
    return chain;
}

std::vector<Entity> findSpringChainRoots(Scene* scene, Entity owner){
    std::vector<Entity> out;
    std::vector<Entity> stack = {owner};
    while (!stack.empty() && out.size() < 64){
        const Entity entity = stack.back();
        stack.pop_back();
        const bool matches = entity != owner && isSpringBoneName(scene->getEntityNameRef(entity));
        if (matches){
            out.push_back(entity);
            continue;       // its children belong to its chain
        }
        std::vector<Entity> children = getChildren(scene, entity);
        for (auto it = children.rbegin(); it != children.rend(); ++it) stack.push_back(*it);
    }
    return out;
}

void springWrittenEntities(Scene* scene, Entity owner, const SpringBonesComponent& springs, std::vector<Entity>& out){
    // off (the component or the tier): an Animator writes nothing for it
    if (!springs.enabled || !QualityResolver::springBones()) return;
    std::vector<Entity> bones;
    std::vector<int> parents;
    for (const SpringBoneChain& chain : springs.chains){
        if (!springChainBones(scene, owner, chain, bones, parents)) continue;
        out.insert(out.end(), bones.begin(), bones.end());
        // the root's ancestors up to the owner: the chain's frame
        Transform* transform = scene->findComponent<Transform>(bones[0]);
        Entity current = transform ? transform->parent : NULL_ENTITY;
        for (int guard = 0; current != NULL_ENTITY && guard < 4096; guard++){
            out.push_back(current);
            if (current == owner) break;
            Transform* t = scene->findComponent<Transform>(current);
            current = t ? t->parent : NULL_ENTITY;
        }
    }
}

}
