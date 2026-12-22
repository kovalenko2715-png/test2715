// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ModelLoadCmd.h"
#include "component/BoneComponent.h"
#include "component/MeshComponent.h"
#include "component/ModelComponent.h"
#include "component/Transform.h"
#include "sceneview/SurfacePlacement.h"
#include "model/ModelHeader.h"
#include "model/ModelImportSettings.h"
#include "util/FbxImporter.h"
#include "util/FileUtils.h"
#include "util/Util.h"

#include "Stream.h"
#include "animation/PreviewOwner.h"
#include "pose/ModelRig.h"
#include "pose/PoseEditSession.h"
#include "tiny_gltf.h"
#include "util/ProjectUtils.h"
#include "component/ActionComponent.h"
#include "component/AnimationComponent.h"
#include "component/AnimationPlayerComponent.h"
#include "component/AnimatorComponent.h"
#include "command/type/MultiPropertyCmd.h"
#include "Engine.h"
#include "subsystem/MeshSystem.h"
#include "io/FileData.h"
#include "Backend.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>
#include <unordered_map>
#include <unordered_set>

using namespace jasperengine;
namespace fs = std::filesystem;

struct editor::ModelLoadCmd::SavedSubmeshes {
    MeshSystem::SubmeshOverrides overrides;
};

editor::ModelLoadCmd::ModelLoadCmd(Project* project, uint32_t sceneId, Entity entity, const std::string& modelPath){
    this->project = project;
    this->sceneId = sceneId;
    this->entity = entity;
    this->modelPath = modelPath;

    this->wasModified = project->getScene(sceneId)->isModified;
}

editor::ModelLoadCmd::ModelLoadCmd(Project* project, uint32_t sceneId, Entity entity, const std::string& modelPath, bool mergeStaticMeshes)
    : ModelLoadCmd(project, sceneId, entity, modelPath) {
    hasMergeStaticMeshesOverride = true;
    mergeStaticMeshesOverride = mergeStaticMeshes;
}

editor::ModelLoadCmd::ModelLoadCmd(Project* project, uint32_t sceneId, const std::string& entityName, const Vector3& position, const std::string& modelPath){
    this->project = project;
    this->sceneId = sceneId;
    this->entity = NULL_ENTITY;
    this->modelPath = modelPath;

    this->wasModified = project->getScene(sceneId)->isModified;

    createEntityCmd = new CreateEntityCmd(project, sceneId, entityName, EntityCreationType::MODEL);
    createEntityCmd->addProperty<Vector3>(ComponentType::Transform, "position", position);
    dropPoint = position;
}

void editor::ModelLoadCmd::setDropSurface(const Vector3& normal, bool align){
    hasDropSurface = true;
    dropNormal = normal;
    dropAlign = align;
}

editor::ModelLoadCmd::ModelLoadCmd(Project* project, uint32_t sceneId, const std::string& entityName, Entity parent, const Vector3& position, const Quaternion& rotation, const Vector3& scale, const std::string& modelPath){
    this->project = project;
    this->sceneId = sceneId;
    this->entity = NULL_ENTITY;
    this->modelPath = modelPath;

    this->wasModified = project->getScene(sceneId)->isModified;

    createEntityCmd = new CreateEntityCmd(project, sceneId, entityName, EntityCreationType::MODEL, parent);
    createEntityCmd->setQuiet(true);
    createEntityCmd->addProperty<Vector3>(ComponentType::Transform, "position", position);
    createEntityCmd->addProperty<Quaternion>(ComponentType::Transform, "rotation", rotation);
    createEntityCmd->addProperty<Vector3>(ComponentType::Transform, "scale", scale);
}

editor::ModelLoadCmd::~ModelLoadCmd(){
    if (cancelFlag) cancelFlag->store(true);
    if (asyncPending){
        // a closed scene's history goes after the scene (Project::closeScene): its loads were
        // cancelled with it (deleteSceneProject), and there is no MeshSystem left to ask
        const SceneProject* sceneProject = project->getScene(sceneId);
        if (sceneProject && sceneProject->scene)
            sceneProject->scene->getSystem<MeshSystem>()->cancelAsyncModelLoad(entity, modelPath);
        setAsyncPending(false);
    }
    delete oldSubEntitiesDeleteCmd;
    delete createEntityCmd;
}

std::vector<Entity> editor::ModelLoadCmd::collectModelDeleteRoots(Scene* scene, const ModelComponent& model) {
    std::vector<Entity> roots;
    roots.insert(roots.end(), model.animations.begin(), model.animations.end());

    if (!model.nodesIdMapping.empty()) {
        // Nodes still under a model node go with it; a part the user moved out is its own root
        std::vector<Entity> nodeRoots;
        for (const auto& node : model.nodesIdMapping) {
            Transform* transform = scene->findComponent<Transform>(node.second);
            if (transform && !ProjectUtils::isModelNode(model, transform->parent)) {
                nodeRoots.push_back(node.second);
            }
        }
        // Undo restores each root at its old transform index, so earlier roots must come first
        std::sort(nodeRoots.begin(), nodeRoots.end(), [scene](Entity a, Entity b) {
            return ProjectUtils::getTransformIndex(scene, a) < ProjectUtils::getTransformIndex(scene, b);
        });
        roots.insert(roots.end(), nodeRoots.begin(), nodeRoots.end());
        return roots;
    }

    if (model.skeleton != NULL_ENTITY) {
        roots.push_back(model.skeleton);
    }
    for (const auto& node : model.meshNodesMapping) {
        roots.push_back(node.second);
    }
    return roots;
}

bool editor::ModelLoadCmd::isMappedMeshNode(const ModelComponent& model, Entity entity) {
    for (const auto& node : model.meshNodesMapping) {
        if (node.second == entity) {
            return true;
        }
    }
    return false;
}

editor::ModelLoadCmd::NodeRef editor::ModelLoadCmd::makeNodeRef(const ModelComponent& model, int nodeIndex, bool bone) {
    // Use the file's name even if the user renamed the entity; unnamed nodes use their index.
    return {nodeIndex, MeshSystem::getModelNodeName(model, nodeIndex), bone};
}

Entity editor::ModelLoadCmd::findModelNode(const ModelComponent& model, const NodeRef& ref) {
    if (ref.index < 0) {
        return NULL_ENTITY;
    }

    // The flat path keeps parts and bones in their own maps, and a re-export can switch paths
    const std::map<int, Entity>* nodes = &model.nodesIdMapping;
    if (nodes->empty()) {
        nodes = ref.bone ? &model.bonesIdMapping : &model.meshNodesMapping;
    }
    // Same index and name first, then the name alone, then the index alone.
    auto sameIndex = nodes->find(ref.index);
    if (sameIndex != nodes->end() && MeshSystem::getModelNodeName(model, ref.index) == ref.name) {
        return sameIndex->second;
    }
    if (!ref.name.empty()) {
        for (const auto& node : *nodes) {
            if (MeshSystem::getModelNodeName(model, node.first) == ref.name) {
                return node.second;
            }
        }
    }
    return sameIndex != nodes->end() ? sameIndex->second : NULL_ENTITY;
}

// The local is kept: an offset from a bone is the user's placement, the file drives the rest
void editor::ModelLoadCmd::attachLocal(Scene* scene, Entity child, Entity parent, const LocalPose& pose) {
    scene->addEntityChild(parent, child, false);
    Transform& transform = scene->getComponent<Transform>(child);
    transform.position = pose.position;
    transform.rotation = pose.rotation;
    transform.scale = pose.scale;
    transform.needUpdate = true;
}

void editor::ModelLoadCmd::recordArrangement(SceneProject* sceneProject, const ModelComponent& model) {
    Scene* scene = sceneProject->scene;

    std::unordered_map<Entity, NodeRef> modelNodes;
    for (const auto& node : model.nodesIdMapping) {
        modelNodes.emplace(node.second, makeNodeRef(model, node.first, scene->findComponent<BoneComponent>(node.second) != nullptr));
    }
    for (const auto& node : model.meshNodesMapping) {
        modelNodes.emplace(node.second, makeNodeRef(model, node.first, false));
    }
    for (const auto& bone : model.bonesIdMapping) {
        modelNodes.emplace(bone.second, makeNodeRef(model, bone.first, true));
    }

    for (Entity candidate : sceneProject->entities) {
        Transform* transform = scene->findComponent<Transform>(candidate);
        if (!transform || candidate == entity || modelNodes.count(candidate)) {
            continue;
        }
        auto parent = modelNodes.find(transform->parent);
        if (parent == modelNodes.end()) {
            continue;
        }
        ParkedEntity parked;
        parked.entity = candidate;
        parked.oldParent = transform->parent;
        parked.parent = parent->second;
        parked.pose = {transform->position, transform->rotation, transform->scale};
        parkedEntities.push_back(parked);
    }

    std::map<int, Entity> defaults = scene->getSystem<MeshSystem>()->getModelNodeDefaultParents(entity, model);
    for (const auto& node : model.meshNodesMapping) {
        Transform* transform = scene->findComponent<Transform>(node.second);
        auto defaultParent = defaults.find(node.first);
        if (!transform || defaultParent == defaults.end() || transform->parent == defaultParent->second) {
            continue;
        }
        MovedPart moved;
        moved.part = makeNodeRef(model, node.first, false);
        auto parent = modelNodes.find(transform->parent);
        if (parent != modelNodes.end()) {
            moved.nodeParent = parent->second;
        } else {
            moved.userParent = transform->parent;
        }
        moved.pose = {transform->position, transform->rotation, transform->scale};
        movedParts.push_back(moved);
    }
}

void editor::ModelLoadCmd::recordMorphWeights(Scene* scene, const ModelComponent& model) {
    savedMorphWeights.clear();
    // the weights a part owns: the targets they cover (MeshComponent::morphTargetCount), so the
    // targets a re-exported file gained keep the defaults the rebuild gives them
    auto weightsOf = [scene](Entity part) {
        std::vector<float> weights;
        const MeshComponent* mesh = scene->findComponent<MeshComponent>(part);
        if (mesh && mesh->morphWeightsSet) {
            const int count = std::clamp(mesh->morphTargetCount, 0, MAX_MORPHTARGETS);
            weights.assign(mesh->morphWeights, mesh->morphWeights + count);
        }
        return weights;
    };
    for (const auto& node : model.meshNodesMapping) {
        std::vector<float> weights = weightsOf(node.second);
        if (!weights.empty()) savedMorphWeights[node.first] = weights;
    }
    // the model entity's own mesh (a lone mesh, a skin without its nodes): the one mesh node
    // no part stands for
    if (model.gltfModel) {
        int unmapped = -1;
        size_t count = 0;
        for (size_t i = 0; i < model.gltfModel->nodes.size(); i++) {
            if (model.gltfModel->nodes[i].mesh < 0 || model.meshNodesMapping.count((int)i)) continue;
            unmapped = (int)i;
            count++;
        }
        if (count == 1) {
            std::vector<float> weights = weightsOf(entity);
            if (!weights.empty()) savedMorphWeights[unmapped] = weights;
        }
    }
}

void editor::ModelLoadCmd::restoreMorphWeights(Scene* scene, const ModelComponent& model) {
    for (const auto& saved : savedMorphWeights) {
        Entity part = NULL_ENTITY;
        auto mesh = model.meshNodesMapping.find(saved.first);
        if (mesh != model.meshNodesMapping.end()) {
            part = mesh->second;
        } else {
            auto node = model.nodesIdMapping.find(saved.first);
            if (node != model.nodesIdMapping.end()) part = node->second;
        }
        MeshComponent* component = part != NULL_ENTITY && scene->isEntityCreated(part) ? scene->findComponent<MeshComponent>(part) : nullptr;
        if (!component) continue;
        for (size_t i = 0; i < MAX_MORPHTARGETS && i < saved.second.size(); i++) {
            component->morphWeights[i] = saved.second[i];
        }
        // the parts are new entities (their load gave them the file's defaults): the carried
        // weights are theirs now, kept by later reloads like saved ones (MeshComponent::morphWeightsSet)
        component->morphWeightsSet = true;
        component->morphTargetCount = std::max(component->morphTargetCount, (int)saved.second.size());
    }
}

namespace {
    template <typename From, typename To>
    void copyPartMeshSettings(const From& from, To& to) {
        to.castShadows = from.castShadows;
        to.receiveShadows = from.receiveShadows;
        to.staticShadowCaster = from.staticShadowCaster;
        to.receiveLights = from.receiveLights;
        to.receiveIBL = from.receiveIBL;
        to.cullingMode = from.cullingMode;
        to.lodEnabled = from.lodEnabled;
        to.lodBias = from.lodBias;
        to.transparent = from.transparent;
        to.autoTransparency = from.autoTransparency;
        to.customShader = from.customShader;
        to.customDepthShader = from.customDepthShader;
        to.renderInReflectionProbes = from.renderInReflectionProbes;
        to.shadowsBillboard = from.shadowsBillboard;
        to.allowGpuInstancing = from.allowGpuInstancing;
        to.renderOnTop = from.renderOnTop;
        to.lodFadeMode = from.lodFadeMode;
        to.lodAnimateCrossFading = from.lodAnimateCrossFading;
        to.lodFadeTransitionWidth = from.lodFadeTransitionWidth;
        to.lodCullBelow = from.lodCullBelow;
        to.shaderUniforms = from.shaderUniforms;
    }
}

void editor::ModelLoadCmd::recordPartMeshSettings(Scene* scene, const ModelComponent& model) {
    savedPartSettings.clear();
    for (const auto& node : model.meshNodesMapping) {
        const MeshComponent* mesh = scene->findComponent<MeshComponent>(node.second);
        if (!mesh) continue;
        PartMeshSettings settings;
        settings.part = makeNodeRef(model, node.first, false);
        copyPartMeshSettings(*mesh, settings);
        savedPartSettings.push_back(std::move(settings));
    }
}

void editor::ModelLoadCmd::restorePartMeshSettings(Scene* scene, const ModelComponent& model) {
    for (const PartMeshSettings& settings : savedPartSettings) {
        const Entity part = findModelNode(model, settings.part);
        MeshComponent* mesh = part != NULL_ENTITY && scene->isEntityCreated(part) ? scene->findComponent<MeshComponent>(part) : nullptr;
        if (!mesh) continue;
        copyPartMeshSettings(settings, *mesh);
        // the shader, its variants and the uniform blocks follow the settings
        mesh->needReload = true;
        mesh->needUpdateShaderUniforms = true;
    }
}

void editor::ModelLoadCmd::recordRetargets(Scene* scene, const ModelComponent& model) {
    retargetedActions.clear();
    std::unordered_map<Entity, NodeRef> modelNodes;
    for (const auto& node : model.nodesIdMapping) {
        modelNodes.emplace(node.second, makeNodeRef(model, node.first, scene->findComponent<BoneComponent>(node.second) != nullptr));
    }
    for (const auto& node : model.meshNodesMapping) {
        modelNodes.emplace(node.second, makeNodeRef(model, node.first, false));
    }
    for (const auto& bone : model.bonesIdMapping) {
        modelNodes.emplace(bone.second, makeNodeRef(model, bone.first, true));
    }
    if (modelNodes.empty()) return;

    // the loader's own animations go with the model and come back from the file
    std::unordered_set<Entity> generated(model.animations.begin(), model.animations.end());
    for (Entity animation : model.animations) {
        if (const AnimationComponent* component = scene->findComponent<AnimationComponent>(animation)) {
            for (const ActionFrame& frame : component->actions) generated.insert(frame.action);
        }
    }
    auto actions = scene->getComponentArray<ActionComponent>();
    for (size_t i = 0; i < actions->size(); i++) {
        const Entity action = actions->getEntity(i);
        if (generated.count(action) || modelNodes.count(action)) continue;
        auto node = modelNodes.find(actions->getComponentFromIndex(i).target);
        if (node == modelNodes.end()) continue;
        retargetedActions.push_back({action, node->first, node->second});
    }
}

void editor::ModelLoadCmd::detachRetargets(Scene* scene) {
    for (const RetargetedAction& retarget : retargetedActions) {
        if (ActionComponent* action = scene->isEntityCreated(retarget.action) ? scene->findComponent<ActionComponent>(retarget.action) : nullptr) {
            action->target = NULL_ENTITY;
        }
    }
}

void editor::ModelLoadCmd::applyRetargets(Scene* scene, const ModelComponent& model) {
    for (const RetargetedAction& retarget : retargetedActions) {
        ActionComponent* action = scene->isEntityCreated(retarget.action) ? scene->findComponent<ActionComponent>(retarget.action) : nullptr;
        if (!action) continue;
        const Entity node = findModelNode(model, retarget.node);
        if (node == NULL_ENTITY) {
            Log::warn("Node %d '%s' is no longer in '%s': '%s' has no target now", retarget.node.index, retarget.node.name.c_str(),
                model.filename.c_str(), scene->getEntityName(retarget.action).c_str());
        }
        action->target = node;
    }
}

void editor::ModelLoadCmd::restoreRetargets(Scene* scene) {
    for (const RetargetedAction& retarget : retargetedActions) {
        if (ActionComponent* action = scene->isEntityCreated(retarget.action) ? scene->findComponent<ActionComponent>(retarget.action) : nullptr) {
            action->target = retarget.oldTarget;
        }
    }
}

void editor::ModelLoadCmd::parkEntities(SceneProject* sceneProject) {
    if (parkedEntities.empty()) return;
    Scene* scene = sceneProject->scene;
    for (const ParkedEntity& parked : parkedEntities) {
        if (scene->isEntityCreated(parked.entity)) {
            scene->addEntityChild(entity, parked.entity, true);
        }
    }
    ProjectUtils::sortEntitiesByTransformOrder(scene, sceneProject->entities);
}

void editor::ModelLoadCmd::unparkEntities(SceneProject* sceneProject) {
    if (parkedEntities.empty()) return;
    Scene* scene = sceneProject->scene;
    for (const ParkedEntity& parked : parkedEntities) {
        if (scene->isEntityCreated(parked.entity) && scene->isEntityCreated(parked.oldParent)) {
            attachLocal(scene, parked.entity, parked.oldParent, parked.pose);
        }
    }
    ProjectUtils::sortEntitiesByTransformOrder(scene, sceneProject->entities);
}

void editor::ModelLoadCmd::restoreArrangement(SceneProject* sceneProject, const ModelComponent& model) {
    if (parkedEntities.empty() && movedParts.empty()) return;
    Scene* scene = sceneProject->scene;
    std::shared_ptr<MeshSystem> meshSys = scene->getSystem<MeshSystem>();

    for (const ParkedEntity& parked : parkedEntities) {
        if (!scene->isEntityCreated(parked.entity)) {
            continue;
        }
        Entity parent = findModelNode(model, parked.parent);
        if (parent == NULL_ENTITY) {
            Log::warn("Node %d '%s' is no longer in '%s', '%s' was moved to the model", parked.parent.index,
                parked.parent.name.c_str(), model.filename.c_str(), scene->getEntityName(parked.entity).c_str());
            continue;
        }
        attachLocal(scene, parked.entity, parent, parked.pose);
    }

    // Validate against the complete new hierarchy before detaching any parts.
    struct Placement {
        Entity part;
        Entity parent;
        Entity defaultParent;
        const MovedPart* moved;
    };
    std::vector<Placement> placements;
    std::unordered_set<Entity> placedParts;
    for (const MovedPart& moved : movedParts) {
        Entity part = findModelNode(model, moved.part);
        Entity parent = moved.userParent != NULL_ENTITY ? moved.userParent : findModelNode(model, moved.nodeParent);
        std::string reason;
        if (part == NULL_ENTITY || !isMappedMeshNode(model, part)) {
            reason = "it is no longer a mesh part";
        } else if (placedParts.count(part)) {
            reason = "another saved part already matched this node";
        } else if (meshSys->canEditModelPart(model, part, &reason) && (parent == NULL_ENTITY || !scene->isEntityCreated(parent))) {
            reason = "its parent is gone";
        }
        if (!reason.empty()) {
            Log::warn("Mesh part %d '%s' of '%s' stays where the file puts it: %s", moved.part.index,
                moved.part.name.c_str(), model.filename.c_str(), reason.c_str());
            continue;
        }
        placedParts.insert(part);
        placements.push_back({part, parent, scene->getComponent<Transform>(part).parent, &moved});
    }
    // Detach all accepted parts so reversing a parent/child arrangement is independent of index order.
    for (const Placement& placement : placements) {
        scene->addEntityChild(entity, placement.part, false);
    }
    for (const Placement& placement : placements) {
        if (placement.part == placement.parent || scene->isParentOf(placement.part, placement.parent)) {
            Log::warn("Cannot restore mesh part %d '%s' of '%s': it would contain its parent",
                placement.moved->part.index, placement.moved->part.name.c_str(), model.filename.c_str());
            // Back to where the loader put it, unless that is now below the part as well
            if (!scene->isParentOf(placement.part, placement.defaultParent)) {
                scene->addEntityChild(placement.defaultParent, placement.part, false);
            }
            continue;
        }
        attachLocal(scene, placement.part, placement.parent, placement.moved->pose);
    }

    ProjectUtils::sortEntitiesByTransformOrder(scene, sceneProject->entities);
}

bool editor::ModelLoadCmd::tryLoad(){
    // an FBX whose import still runs has nothing to load yet: no error, the poll waits for it
    if (MeshSystem::isModelImportPending(modelPath)){
        return false;
    }
    Scene* scene = project->getScene(sceneId)->scene;
    std::shared_ptr<MeshSystem> meshSys = scene->getSystem<MeshSystem>();
    bool useAsync = Engine::isAsyncLoading();
    std::string ext = FileData::getFilePathExtension(modelPath);
    if (ext == "obj"){
        return meshSys->loadOBJ(entity, modelPath, useAsync);
    }
    return meshSys->loadGLTF(entity, modelPath, useAsync, reuseHierarchy, isNewModel);
}

void editor::ModelLoadCmd::finalizeLoad(){
    SceneProject* sceneProject = project->getScene(sceneId);
    Scene* scene = sceneProject->scene;

    ModelComponent& newModel = scene->getComponent<ModelComponent>(entity);
    newModel.needUpdateModel = false;

    std::vector<Entity> newSubEntities;
    ProjectUtils::collectModelEntities(scene, newModel, newSubEntities);
    for (const auto& e : newSubEntities){
        if (std::find(sceneProject->entities.begin(), sceneProject->entities.end(), e) == sceneProject->entities.end()){
            sceneProject->entities.push_back(e);
        }
    }
    // the nodes came in glTF index order, children before parents: the list (and so the
    // generated scene code) creates parents first, as the Transform array has them
    ProjectUtils::sortEntitiesByTransformOrder(scene, sceneProject->entities);

    for (Entity reused : reusedEntities) {
        if (!isMappedMeshNode(newModel, reused)) {
            Log::warn("Mesh part '%s' is no longer in '%s' and became a plain entity",
                scene->getEntityName(reused).c_str(), newModel.filename.c_str());
        }
    }

    restoreArrangement(sceneProject, newModel);
    applyRetargets(scene, newModel);
    restorePartMeshSettings(scene, newModel);
    if (switchesLayout) {
        restoreMorphWeights(scene, newModel);
    }

    relayoutRoot(scene, newModel);

    // the values a creation gave win over the file's root, whenever the load ends
    if (isNewModel && (keepPosition || keepRotation || keepScale)){
        Transform& transform = scene->getComponent<Transform>(entity);
        if (keepPosition) transform.position = keptPosition;
        if (keepRotation) transform.rotation = keptRotation;
        if (keepScale) transform.scale = keptScale;
        transform.needUpdate = true;
    }

    // a drop rests the loaded model on the surface it was dropped on
    if (hasDropSurface && isNewModel){
        Transform& transform = scene->getComponent<Transform>(entity);
        Vector3 position;
        Quaternion rotation;
        sceneview::restOnSurface(dropPoint, dropNormal, sceneview::familyLocalBounds(scene, entity), transform.scale, transform.rotation,
                                 dropAlign, position, rotation);
        transform.position = position;
        transform.rotation = rotation;
        transform.needUpdate = true;
    }

    // Put back on whichever mesh the primitive ended up in, which a merge change moves.
    if (savedSubmeshOverrides) scene->getSystem<MeshSystem>()->applySubmeshOverrides(savedSubmeshOverrides->overrides, entity, newModel);
    syncMaterialLinks(scene, newModel);

    if (pairingParts || droppedPartValues > 0) {
        reportReimport(scene, newModel);
    }
    // a reimport that kept the parts and changed none of their values changed nothing the scene
    // (or a prefab instance) stores: the meshes come from the file
    const bool keptAsTheyWere = pairingParts && !takeKeptParts(scene, newModel) && addedLinks.empty() && droppedLinks.empty();
    if (keptAsTheyWere) {
        return;
    }

    sceneProject->isModified = true;

    // The model's file, node mappings and the mesh it built are the instance's now
    project->recordPrefabEdit(sceneId, entity, ComponentType::ModelComponent, {});
    project->recordPrefabEdit(sceneId, entity, ComponentType::MeshComponent, {});
}

void editor::ModelLoadCmd::syncMaterialLinks(Scene* scene, const ModelComponent& model){
    droppedLinks.clear();
    addedLinks.clear();
    const MeshComponent* ownMesh = scene->findComponent<MeshComponent>(entity);
    for (const MaterialLink& link : linksBefore) {
        const bool kept = ownMesh && link.submesh < ownMesh->numSubmeshes &&
            fs::path(ownMesh->submeshes[link.submesh].material.name.path).lexically_normal().generic_string() == link.file;
        if (!kept) {
            project->unlinkMaterialFile(sceneId, link.entity, link.submesh);
            droppedLinks.push_back(link);
        }
    }
    std::vector<Entity> meshEntities{entity};
    ProjectUtils::collectModelEntities(scene, model, meshEntities);
    for (Entity meshEntity : meshEntities) {
        const MeshComponent* mesh = scene->findComponent<MeshComponent>(meshEntity);
        if (!mesh) continue;
        for (unsigned int i = 0; i < mesh->numSubmeshes; i++) {
            const std::string& name = mesh->submeshes[i].material.name.path;
            if (!Util::isMaterialFile(name) || !project->getMaterialFilePath(sceneId, meshEntity, i).empty()) continue;
            project->linkMaterialFile(sceneId, meshEntity, i, name);
            addedLinks.push_back({meshEntity, i, project->getMaterialFilePath(sceneId, meshEntity, i)});
        }
    }
}

void editor::ModelLoadCmd::restoreMaterialLinks(){
    for (const MaterialLink& link : addedLinks) {
        project->unlinkMaterialFile(sceneId, link.entity, link.submesh);
    }
    for (const MaterialLink& link : droppedLinks) {
        project->linkMaterialFile(sceneId, link.entity, link.submesh, link.file);
    }
    addedLinks.clear();
    droppedLinks.clear();
}

void editor::ModelLoadCmd::schedulePoll(){
    auto cancel = cancelFlag;
    auto poll = [this, cancel]() {
        if (cancel->load()) return;
        Scene* scene = project->getScene(sceneId)->scene;
        applyAutoAnimationEntities(scene->getComponent<ModelComponent>(entity));
        if (tryLoad()){
            setAsyncPending(false);
            finalizeLoad();
            return;
        }
        if (scene->getSystem<MeshSystem>()->isAsyncModelLoadPending(entity, modelPath) || MeshSystem::isModelImportPending(modelPath)){
            schedulePoll();
        } else {
            // Terminal worker failure — drop pending state; rollback happens via the next undo
            setAsyncPending(false);
        }
    };
    // an import takes seconds to minutes: the poll runs once it ends, not every frame
    if (MeshSystem::isModelImportPending(modelPath)){
        project->whenModelImported(project->resolveAssetPath(FileUtils::pathFromUtf8(modelPath)), poll);
        return;
    }
    Backend::getApp().enqueueMainThreadTask(poll);
}

void editor::ModelLoadCmd::applyAutoAnimationEntities(ModelComponent& model){
    // Project Settings > Animation > Animation Entities: Auto (S77 R38): a model placed with many
    // clips, or one an Animator or Animation Player plays (on it or an ancestor, S94 F47), makes no
    // Animation entity per clip. Only a first load: a reload keeps the user's choice.
    if (!isNewModel || !model.animationEntities || project->getModelSettings().animationEntities != AnimationEntitiesMode::Auto) {
        return;
    }
    {
        Scene* scene = project->getScene(sceneId)->scene;
        for (Entity current = entity; current != NULL_ENTITY && scene->isEntityCreated(current);) {
            if (scene->findComponent<AnimatorComponent>(current) || scene->findComponent<AnimationPlayerComponent>(current)) {
                autoClipCount = kAutoAnimationEntitiesClips;
                break;
            }
            const Transform* parent = scene->findComponent<Transform>(current);
            current = parent ? parent->parent : NULL_ENTITY;
        }
    }
    if (autoClipCount < 0) {
        const fs::path absolute = project->resolveAssetPath(FileUtils::pathFromUtf8(modelPath));
        const fs::path read = FbxImporter::isFbxFile(absolute) ? project->getImportedModelPath(absolute) : absolute;
        ModelHeader header;
        std::string headerError;
        if (readModelHeader(read, header, headerError)) {
            autoClipCount = header.animations;
        } else if (!MeshSystem::isModelImportPending(modelPath)) {
            autoClipCount = 0;
        }
    }
    if (autoClipCount >= kAutoAnimationEntitiesClips) {
        model.animationEntities = false;
    }
}

std::map<std::pair<uint32_t, Entity>, editor::ModelLoadCmd*>& editor::ModelLoadCmd::getPendingLoads(){
    static std::map<std::pair<uint32_t, Entity>, ModelLoadCmd*> pendingLoads;
    return pendingLoads;
}

void editor::ModelLoadCmd::setAsyncPending(bool pending){
    asyncPending = pending;
    auto& pendingLoads = getPendingLoads();
    const std::pair<uint32_t, Entity> key{sceneId, entity};
    if (pending){
        pendingLoads[key] = this;
    }else{
        auto it = pendingLoads.find(key);
        if (it != pendingLoads.end() && it->second == this){
            pendingLoads.erase(it);
        }
    }
}

namespace {
    std::string rootFieldNames(uint8_t fields){
        std::string out;
        if (fields & MeshSystem::ROOT_POSITION) out += "position";
        if (fields & MeshSystem::ROOT_ROTATION) out += std::string(out.empty() ? "" : ", ") + "rotation";
        if (fields & MeshSystem::ROOT_SCALE) out += std::string(out.empty() ? "" : ", ") + "scale";
        return out;
    }
}

void editor::ModelLoadCmd::relayoutRoot(Scene* scene, const ModelComponent& model){
    const std::shared_ptr<tinygltf::Model> from = relayoutFrom;
    relayoutFrom.reset();
    if (!from || !model.gltfModel || from == model.gltfModel){
        return;
    }
    const int before = MeshSystem::getCollapsedRootNode(*from);
    const int after = MeshSystem::getCollapsedRootNode(*model.gltfModel);
    if ((before >= 0) == (after >= 0)){
        return;
    }
    // the root's own values: the new file's collapsed node, or the old file's, a GameObject again
    const tinygltf::Model& file = after >= 0 ? *model.gltfModel : *from;
    const int node = after >= 0 ? after : before;
    Vector3 position, scale;
    Quaternion rotation;
    pose::gltfNodeLocal(file, node, position, rotation, scale);
    Transform& transform = scene->getComponent<Transform>(entity);
    const Matrix4 root = Matrix4::composeTRS(position, rotation, scale);
    const uint8_t moved = after >= 0 ? MeshSystem::takeRootTransform(transform, root) : MeshSystem::releaseRootTransform(transform, root);
    const uint8_t kept = static_cast<uint8_t>((MeshSystem::ROOT_POSITION | MeshSystem::ROOT_ROTATION | MeshSystem::ROOT_SCALE) & ~moved);
    const std::string name = file.nodes[static_cast<size_t>(node)].name;
    std::string line = "'" + scene->getEntityName(entity) + "' (" + model.filename + "): Collapse Single Root " + (after >= 0 ? "on" : "off");
    if (moved) line += after >= 0 ? "; " + rootFieldNames(moved) + " taken from '" + name + "'" : "; " + rootFieldNames(moved) + " given back to '" + name + "'";
    if (kept) line += "; " + rootFieldNames(kept) + " kept (the scene's)";
    if (after >= 0) {
        // what the node has that the instance did not take
        auto vec = [](const Vector3& v){
            char text[96];
            std::snprintf(text, sizeof(text), "(%g, %g, %g)", v.x, v.y, v.z);
            return std::string(text);
        };
        if ((kept & MeshSystem::ROOT_POSITION) && !(position == Vector3::ZERO)) line += "; '" + name + "''s position " + vec(position) + " not taken";
        if ((kept & MeshSystem::ROOT_ROTATION) && !(rotation == Quaternion::IDENTITY)) line += "; '" + name + "''s rotation not taken";
        if ((kept & MeshSystem::ROOT_SCALE) && !(scale == Vector3::UNIT_SCALE)) line += "; '" + name + "''s scale " + vec(scale) + " not taken";
    }
    Log::print("%s", line.c_str());
}

void editor::ModelLoadCmd::keepTransform(bool position, bool rotation, bool scale){
    keepPosition = position;
    keepRotation = rotation;
    keepScale = scale;
}

void editor::ModelLoadCmd::keepParts(std::shared_ptr<const ModelImportNodes> nodes){
    keptNodes = std::move(nodes);
}

bool editor::ModelLoadCmd::canPairParts(const ModelComponent& model) const{
    const std::shared_ptr<tinygltf::Model> from = pairedFrom ? pairedFrom : model.gltfModel;
    if (!keptNodes || !from) {
        return false;
    }
    ModelImportNodes loaded;
    FbxImporter::readNodes(*from, loaded);
    // Collapse Single Root turned on or off moves every node: rebuilt, with its relayout (spec S94 F51)
    if ((loaded.collapsedRoot >= 0) != (keptNodes->collapsedRoot >= 0)) {
        return false;
    }
    // the same nodes pair one to one; other nodes only without a skin or a clip, whose bones and
    // tracks the pairing cannot carry
    return loaded.sameNodes(*keptNodes) ||
        (loaded.skins == 0 && loaded.animations == 0 && keptNodes->skins == 0 && keptNodes->animations == 0);
}

bool editor::ModelLoadCmd::pairParts(SceneProject* sceneProject, ModelComponent& model){
    Scene* scene = sceneProject->scene;
    const ModelImportNodes& file = *keptNodes;
    ModelImportNodes loaded;
    FbxImporter::readNodes(*pairedFrom, loaded);
    const bool hierarchy = !model.nodesIdMapping.empty();
    const std::map<int, Entity> oldParts = hierarchy ? model.nodesIdMapping : model.meshNodesMapping;
    partMoves.clear();
    pairedParts.clear();
    createdParts.clear();
    removedPartNames.clear();
    movedChildNames.clear();

    // new node -> the GameObject that stands for it: the same index for the same nodes, else the
    // node of the same name, a name each file has once (a duplicate or empty name, and a renamed
    // node, cannot be told apart: its part is removed and the new node's made)
    std::map<int, Entity> paired;
    std::vector<Entity> removed;
    const bool sameNodes = loaded.sameNodes(file);
    // Removed Parts (#1061): the nodes the model leaves out get no GameObject, and a part standing
    // for one goes (a removal set through set_properties, the reload that applies it)
    const std::vector<bool> leftOut = MeshSystem::resolveRemovedParts(file.names, file.children, file.collapsedRoot, model.removedParts).nodes;
    auto isLeftOut = [&leftOut](int idx) {
        return idx >= 0 && static_cast<size_t>(idx) < leftOut.size() && leftOut[static_cast<size_t>(idx)];
    };
    std::unordered_set<Entity> leftOutParts;
    std::unordered_map<std::string, int> oldCount, newCount, newIndex;
    for (const std::string& name : loaded.names) oldCount[name]++;
    for (const std::string& name : file.names) newCount[name]++;
    for (size_t i = 0; i < file.names.size(); i++) {
        if (!file.names[i].empty() && newCount[file.names[i]] == 1) newIndex[file.names[i]] = static_cast<int>(i);
    }
    for (const auto& [idx, part] : oldParts) {
        if (!scene->isEntityCreated(part)) continue;
        int target = -1;
        if (sameNodes) {
            target = idx;
        } else if (idx >= 0 && idx < static_cast<int>(loaded.names.size()) && !loaded.names[idx].empty() && oldCount[loaded.names[idx]] == 1) {
            auto found = newIndex.find(loaded.names[idx]);
            if (found != newIndex.end() && file.meshes[found->second] == loaded.meshes[idx]) target = found->second;
        }
        if (target >= 0 && isLeftOut(target)) {
            removed.push_back(part);
            leftOutParts.insert(part);
        } else if (target >= 0 && !paired.count(target)) {
            paired[target] = part;
        } else {
            removed.push_back(part);
        }
    }
    for (const auto& node : paired) pairedParts.push_back(node.second);

    // where a GameObject of node i hangs by default: the GameObject of its parent node, else the
    // model (a collapsed root's children hang from the model)
    auto parentsOf = [](const ModelImportNodes& nodes) {
        std::vector<int> parents(nodes.children.size(), -1);
        for (size_t i = 0; i < nodes.children.size(); i++) {
            for (int child : nodes.children[i]) {
                if (child >= 0 && child < static_cast<int>(parents.size()) && static_cast<int>(i) != nodes.collapsedRoot) parents[child] = static_cast<int>(i);
            }
        }
        return parents;
    };
    const std::vector<int> oldParents = parentsOf(loaded);
    const std::vector<int> newParents = parentsOf(file);
    std::unordered_map<Entity, Entity> oldDefaultParent;
    for (const auto& [idx, part] : oldParts) {
        const int parent = hierarchy && idx >= 0 && idx < static_cast<int>(oldParents.size()) ? oldParents[idx] : -1;
        auto mapped = oldParts.find(parent);
        oldDefaultParent[part] = parent >= 0 && mapped != oldParts.end() ? mapped->second : entity;
    }
    auto moveTo = [&](Entity child, Entity parent, bool keepWorld) {
        const Transform& transform = scene->getComponent<Transform>(child);
        partMoves.push_back({child, transform.parent, {transform.position, transform.rotation, transform.scale}});
        scene->addEntityChild(parent, child, keepWorld);
    };

    // what hangs on a removed part: a kept part goes to the model until its node's parent takes
    // it, a GameObject of the user's to the model where it stands
    const std::unordered_set<Entity> removedSet(removed.begin(), removed.end());
    const std::unordered_set<Entity> pairedSet(pairedParts.begin(), pairedParts.end());
    std::vector<Entity> hung;
    for (Entity candidate : sceneProject->entities) {
        const Transform* transform = scene->findComponent<Transform>(candidate);
        if (transform && !removedSet.count(candidate) && removedSet.count(transform->parent)) hung.push_back(candidate);
    }
    std::sort(hung.begin(), hung.end(), [scene](Entity a, Entity b) {
        return ProjectUtils::getTransformIndex(scene, a) < ProjectUtils::getTransformIndex(scene, b);
    });
    for (Entity child : hung) {
        const bool part = pairedSet.count(child) > 0;
        if (!part) movedChildNames.push_back(scene->getEntityName(child));
        moveTo(child, entity, !part);
    }
    std::vector<Entity> removedRoots;
    for (Entity part : removed) {
        // (what the list leaves out is no news of the reimport)
        if (!leftOutParts.count(part)) removedPartNames.push_back(scene->getEntityName(part));
        if (!removedSet.count(scene->getComponent<Transform>(part).parent)) removedRoots.push_back(part);
    }
    std::sort(removedRoots.begin(), removedRoots.end(), [scene](Entity a, Entity b) {
        return ProjectUtils::getTransformIndex(scene, a) < ProjectUtils::getTransformIndex(scene, b);
    });
    if (!removedRoots.empty()) {
        oldSubEntitiesDeleteCmd = new DeleteEntityCmd(project, sceneId, removedRoots, true);
        if (!oldSubEntitiesDeleteCmd->execute()) {
            delete oldSubEntitiesDeleteCmd;
            oldSubEntitiesDeleteCmd = nullptr;
            return false;
        }
    }

    if (!hierarchy) {
        // the flat layout's loader makes the new nodes' parts, with the file's values
        model.meshNodesMapping = paired;
        return true;
    }
    model.nodesIdMapping = paired;
    model.meshNodesMapping.clear();
    for (const auto& [idx, part] : paired) {
        if (file.meshes[idx]) model.meshNodesMapping[idx] = part;
    }
    // a new node's GameObject (its values once the file is loaded), as buildGLTFNodeHierarchy makes it
    for (size_t i = 0; i < file.names.size(); i++) {
        const int idx = static_cast<int>(i);
        if (paired.count(idx) || (idx == file.collapsedRoot && !file.meshes[i]) || isLeftOut(idx)) continue;
        const Entity node = scene->createUserEntity();
        if (node == NULL_ENTITY) return false;
        scene->addComponent<Transform>(node);
        scene->setEntityName(node, file.names[i].empty() ? "Node " + std::to_string(i) : file.names[i]);
        if (file.meshes[i]) {
            scene->addComponent<MeshComponent>(node);
            model.meshNodesMapping[idx] = node;
        }
        model.nodesIdMapping[idx] = node;
        createdParts.push_back(node);
        scene->addEntityChild(entity, node, false);
    }
    // every node under its parent's GameObject: a kept one only where the file had put it
    const std::unordered_set<Entity> created(createdParts.begin(), createdParts.end());
    for (const auto& [idx, node] : model.nodesIdMapping) {
        const int parent = newParents[static_cast<size_t>(idx)];
        auto mapped = model.nodesIdMapping.find(parent);
        const Entity wanted = parent >= 0 && mapped != model.nodesIdMapping.end() ? mapped->second : entity;
        const Transform& transform = scene->getComponent<Transform>(node);
        if (created.count(node)) {
            if (transform.parent != wanted) scene->addEntityChild(wanted, node, false);
            continue;
        }
        const Entity wasDefault = oldDefaultParent[node];
        const bool atDefault = transform.parent == wasDefault || (removedSet.count(wasDefault) && transform.parent == entity);
        if (atDefault && transform.parent != wanted) moveTo(node, wanted, false);
    }
    return true;
}

void editor::ModelLoadCmd::recordKeptParts(Scene* scene, const ModelComponent& model){
    keptParts.clear();
    std::shared_ptr<MeshSystem> meshes = scene->getSystem<MeshSystem>();
    const bool hierarchy = !model.nodesIdMapping.empty();
    for (const auto& [node, part] : hierarchy ? model.nodesIdMapping : model.meshNodesMapping) {
        const Transform* transform = scene->findComponent<Transform>(part);
        if (!transform) continue;
        KeptPart kept;
        kept.part = part;
        kept.hierarchy = hierarchy;
        // the parse the part was loaded from (the source import or its cook): the same space as its values
        kept.oldRest = meshes->getModelPartRest(model.gltfModel, node, hierarchy);
        kept.before = {transform->position, transform->rotation, transform->scale};
        kept.after = kept.before;
        keptParts.push_back(kept);
    }
}

bool editor::ModelLoadCmd::takeKeptParts(Scene* scene, const ModelComponent& model){
    std::shared_ptr<MeshSystem> meshes = scene->getSystem<MeshSystem>();
    const bool hierarchy = !model.nodesIdMapping.empty();
    const std::map<int, Entity>& nodes = hierarchy ? model.nodesIdMapping : model.meshNodesMapping;
    std::unordered_set<Entity> kept;
    bool changed = false;
    for (KeptPart& part : keptParts) {
        kept.insert(part.part);
        Transform* transform = scene->isEntityCreated(part.part) ? scene->findComponent<Transform>(part.part) : nullptr;
        if (!transform) {
            changed = true;   // removed: its node is gone
            continue;
        }
        if (!keptPartsTaken) {
            // the node the part stands for in the new file
            auto node = std::find_if(nodes.begin(), nodes.end(), [&](const auto& entry) { return entry.second == part.part; });
            if (node != nodes.end()) {
                MeshSystem::takePartTransform(*transform, part.oldRest, meshes->getModelPartRest(model.gltfModel, node->first, part.hierarchy));
            }
            part.after = {transform->position, transform->rotation, transform->scale};
        } else {
            transform->position = part.after.position;
            transform->rotation = part.after.rotation;
            transform->scale = part.after.scale;
            transform->needUpdate = true;
        }
        changed = changed || !(part.after.position == part.before.position) || !(part.after.rotation == part.before.rotation) ||
            !(part.after.scale == part.before.scale);
    }
    keptPartsTaken = true;
    // a GameObject the load made for a new node takes the file's values whole (the flat layout's
    // loader gave them already)
    for (const auto& [idx, node] : nodes) {
        if (kept.count(node)) continue;
        changed = true;
        if (std::find(createdParts.begin(), createdParts.end(), node) == createdParts.end()) {
            createdParts.push_back(node);
        } else if (hierarchy) {
            Transform& transform = scene->getComponent<Transform>(node);
            meshes->getModelPartRest(model.gltfModel, idx, true).decompose(transform.position, transform.scale, transform.rotation);
            transform.needUpdate = true;
        }
    }
    return changed || !partMoves.empty();
}

void editor::ModelLoadCmd::restoreKeptParts(Scene* scene){
    for (auto move = partMoves.rbegin(); move != partMoves.rend(); ++move) {
        if (scene->isEntityCreated(move->entity) && scene->isEntityCreated(move->oldParent)) {
            attachLocal(scene, move->entity, move->oldParent, move->pose);
        }
    }
    for (const KeptPart& part : keptParts) {
        Transform* transform = scene->isEntityCreated(part.part) ? scene->findComponent<Transform>(part.part) : nullptr;
        if (!transform) continue;
        transform->position = part.before.position;
        transform->rotation = part.before.rotation;
        transform->scale = part.before.scale;
        transform->needUpdate = true;
    }
}

void editor::ModelLoadCmd::unpairParts(Scene* scene){
    // what execute did before the load: none of it is in the scene's list yet
    for (Entity part : createdParts) {
        if (scene->isEntityCreated(part)) scene->destroyEntity(part);
    }
    createdParts.clear();
    if (oldSubEntitiesDeleteCmd) {
        oldSubEntitiesDeleteCmd->undo();
        delete oldSubEntitiesDeleteCmd;
        oldSubEntitiesDeleteCmd = nullptr;
    }
    if (pairingParts) {
        restoreKeptParts(scene);
    }
}

void editor::ModelLoadCmd::reportReimport(Scene* scene, const ModelComponent& model){
    // once: a redo does what the first run said
    if (keptPartsTaken) {
        return;
    }
    const std::string name = "'" + scene->getEntityName(entity) + "' (" + model.filename.str() + ")";
    std::string line;
    if (droppedPartValues > 0) {
        line = name + ": its nodes changed and it has skins or clips, so its parts were rebuilt: the values the scene set on " +
            std::to_string(droppedPartValues) + " of them are the file's now";
        droppedPartValues = 0;
    } else if (!removedPartNames.empty()) {
        std::string names;
        for (const std::string& part : removedPartNames) names += (names.empty() ? "'" : ", '") + part + "'";
        line = name + ": " + std::to_string(removedPartNames.size()) + " part(s) are no longer in the file (by node name: a renamed or "
            "duplicated node is a new one) and were removed with what the scene set on them: " + names;
        if (!movedChildNames.empty()) {
            line += "; " + std::to_string(movedChildNames.size()) + " GameObject(s) hung on them moved to the model where they stand";
        }
    }
    if (line.empty()) {
        return;
    }
    Log::warn("%s", line.c_str());
    project->noteModelReloadWarning(line);
}

void editor::ModelLoadCmd::finishPendingLoad(){
    if (!asyncPending){
        return;
    }
    // The queued poll stands down: the load ends here, with what the worker parsed
    if (cancelFlag) cancelFlag->store(true);
    Scene* scene = project->getScene(sceneId)->scene;
    std::shared_ptr<MeshSystem> meshSys = scene->getSystem<MeshSystem>();
    bool loaded = false;
    while (!(loaded = tryLoad()) && meshSys->isAsyncModelLoadPending(entity, modelPath)){
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    setAsyncPending(false);
    if (loaded){
        finalizeLoad();
    }
}

bool editor::ModelLoadCmd::isLoadPending(uint32_t sceneId, Entity entity){
    return getPendingLoads().count({sceneId, entity}) > 0;
}

bool editor::ModelLoadCmd::isLoadOption(const std::string& property){
    return property == "animationEntities" || property == "preserveHierarchy" || property == "removedParts";
}

editor::Command* editor::ModelLoadCmd::setLoadOption(Project* project, uint32_t sceneId, Entity entity, const std::string& property, bool value){
    if (property != "animationEntities" && property != "preserveHierarchy") {
        return nullptr;
    }
    SceneProject* sceneProject = project->getScene(sceneId);
    const ModelComponent* model = sceneProject && sceneProject->scene ? sceneProject->scene->findComponent<ModelComponent>(entity) : nullptr;
    auto* multi = new MultiPropertyCmd();
    multi->addPropertyCmd<bool>(project, sceneId, entity, ComponentType::ModelComponent, property, value);
    // the value, then the reload that reads it (its undo puts the old entities back, the value's the old value)
    if (model && !model->filename.empty()) {
        multi->addCommand(std::make_unique<ModelLoadCmd>(project, sceneId, entity, model->filename.str(), model->mergeStaticMeshes));
    }
    multi->setNoMerge();
    return multi;
}

editor::Command* editor::ModelLoadCmd::setRemovedParts(Project* project, uint32_t sceneId, Entity entity,
                                                      const std::vector<std::string>& parts, std::string& error){
    SceneProject* sceneProject = project->getScene(sceneId);
    Scene* scene = sceneProject ? sceneProject->scene : nullptr;
    const ModelComponent* model = scene && scene->isEntityCreated(entity) ? scene->findComponent<ModelComponent>(entity) : nullptr;
    if (!model) {
        error = "removedParts: the GameObject has no Model.";
        return nullptr;
    }
    const std::string name = "\"" + scene->getEntityName(entity) + "\"";
    for (const std::string& part : parts) {
        if (part.empty()) {
            error = "removedParts: an empty path names the model itself: delete " + name + " instead.";
            return nullptr;
        }
    }
    // the parts of a prefab instance are the prefab's: the prefab leaves them out for every instance
    PrefabObjectRef ref;
    if (!project->isEditingPrefabAsset(sceneId, entity) && project->findPrefabObject(sceneId, entity, ref) && ref.instance) {
        error = "removedParts: " + name + " is in an instance of the prefab " + ref.path.generic_string() +
                ", whose parts are the prefab's: open the prefab (prefab_mode) and remove the part there, or hide it here "
                "(set_entity_state active false).";
        return nullptr;
    }
    const bool loaded = !model->filename.empty() && model->gltfModel;
    if (loaded) {
        const MeshSystem::RemovedParts resolved = MeshSystem::resolveRemovedParts(*model->gltfModel, parts);
        const bool clipEntities = model->animationEntities && !model->animations.empty();
        const std::string refusal = MeshSystem::removedPartsRefusal(*model->gltfModel, *model, resolved.nodes, clipEntities);
        if (!refusal.empty()) {
            error = "removedParts of " + name + " refused: " + refusal + ".";
            return nullptr;
        }
    }
    auto* multi = new MultiPropertyCmd();
    multi->addCommand(std::make_unique<PropertyCmd<std::vector<std::string>>>(project, sceneId, entity, ComponentType::ModelComponent,
                                                                              "removedParts", parts));
    // the value, then the reload that pairs the parts with the file's nodes and leaves the listed out
    if (loaded) {
        auto nodes = std::make_shared<ModelImportNodes>();
        FbxImporter::readNodes(*model->gltfModel, *nodes);
        auto load = std::make_unique<ModelLoadCmd>(project, sceneId, entity, model->filename.str(), model->mergeStaticMeshes);
        load->keepParts(nodes);
        multi->addCommand(std::move(load));
    }
    multi->setNoMerge();
    return multi;
}

Entity editor::ModelLoadCmd::findModelPart(Scene* scene, Entity part, std::string* path, int* node){
    const Entity model = scene && scene->isEntityCreated(part) ? ProjectUtils::getParentModel(scene, part) : NULL_ENTITY;
    const ModelComponent* component = model != NULL_ENTITY ? scene->findComponent<ModelComponent>(model) : nullptr;
    if (!component || !component->gltfModel) {
        return NULL_ENTITY;
    }
    for (const auto* mapping : {&component->nodesIdMapping, &component->meshNodesMapping, &component->bonesIdMapping}) {
        for (const auto& [index, mapped] : *mapping) {
            if (mapped != part) continue;
            if (path) *path = MeshSystem::getModelNodePath(*component->gltfModel, index);
            if (node) *node = index;
            return model;
        }
    }
    return NULL_ENTITY;
}

editor::Command* editor::ModelLoadCmd::keepOnlyPart(Project* project, uint32_t sceneId, Entity part, std::string& error){
    SceneProject* sceneProject = project->getScene(sceneId);
    Scene* scene = sceneProject ? sceneProject->scene : nullptr;
    int node = -1;
    const Entity model = findModelPart(scene, part, nullptr, &node);
    if (model == NULL_ENTITY) {
        error = "Keep Only This Part: \"" + (scene ? scene->getEntityName(part) : std::string()) + "\" is no part of a loaded model.";
        return nullptr;
    }
    const ModelComponent& component = scene->getComponent<ModelComponent>(model);
    std::vector<std::string> parts = component.removedParts;
    for (const std::string& path : MeshSystem::removedPartsKeepingOnly(*component.gltfModel, node)) {
        if (std::find(parts.begin(), parts.end(), path) == parts.end()) parts.push_back(path);
    }
    return setRemovedParts(project, sceneId, model, parts, error);
}

void editor::ModelLoadCmd::completePendingLoad(uint32_t sceneId, Entity entity){
    auto& pendingLoads = getPendingLoads();
    auto it = pendingLoads.find({sceneId, entity});
    if (it != pendingLoads.end()){
        it->second->finishPendingLoad();
    }
}

bool editor::ModelLoadCmd::execute(){
    // the reload records the arrangement and moves the parts from their rest, not from a preview
    // of the model (the clip and entity modes, the Inspector's, a pose): they restore first (9.R7)
    if (!createEntityCmd && entity != NULL_ENTITY) {
        SceneProject* previewed = project->getScene(sceneId);
        const ModelComponent* loaded = previewed && previewed->scene && previewed->scene->isEntityCreated(entity)
            ? previewed->scene->findComponent<ModelComponent>(entity) : nullptr;
        // A model with a file (loaded before, or a reload undone and redone before its async load
        // finished) is rebuilt from the rest. A first load stops only a preview of the entity's own
        // values (its Transform becomes oldTransform and decides the root transform): a model
        // created under a previewed root leaves that preview and Record running.
        if (loaded && (!loaded->filename.empty() || PreviewOwner::writes(sceneId, entity))){
            PoseEditSession::suspendActiveFor(sceneId, {entity});
        }
    }
    // An FBX loads from its import, queued here the first time: the load waits for it (S98 REQ-33)
    if (project->prepareModelFile(modelPath) == Project::ModelImport::Failed) {
        return false;
    }

    if (createEntityCmd) {
        if (!createEntityCmd->execute()) {
            return false;
        }
        entity = createEntityCmd->getEntity();
    }

    SceneProject* sceneProject = project->getScene(sceneId);
    Scene* scene = sceneProject->scene;

    Signature signature = scene->getSignature(entity);
    if (!signature.test(scene->getComponentId<Transform>())){
        Log::error("Entity %u does not have a Transform component", entity);
        return false;
    }
    if (!signature.test(scene->getComponentId<MeshComponent>())){
        Log::error("Entity %u does not have a MeshComponent", entity);
        return false;
    }
    if (!signature.test(scene->getComponentId<ModelComponent>())){
        Log::error("Entity %u does not have a ModelComponent", entity);
        return false;
    }

    Transform& transform = scene->getComponent<Transform>(entity);
    MeshComponent& mesh = scene->getComponent<MeshComponent>(entity);
    ModelComponent& model = scene->getComponent<ModelComponent>(entity);

    if (hasMergeStaticMeshesOverride && mergeStaticMeshesOverride) {
        std::string reason;
        if (!scene->getSystem<MeshSystem>()->canMergeStaticModel(model, &reason)) {
            Log::warn("Cannot merge static model '%s': %s", model.filename.c_str(), reason.c_str());
            return false;
        }
        if (ProjectUtils::hasCustomMeshParenting(scene, entity)) {
            Log::warn("Cannot merge static model '%s': reset the mesh parenting first", model.filename.c_str());
            return false;
        }
    }

    isNewModel = model.filename.empty();
    keptPosition = transform.position;
    keptRotation = transform.rotation;
    keptScale = transform.scale;

    // Save old component state
    const bool firstExecution = !oldModel.IsMap();
    // reset, not assignment: assigning to a yaml-cpp node that holds one keeps the old
    // memory alive with it, which would grow on every redo
    oldTransform.reset(Stream::encodeTransform(transform));
    oldMesh.reset(Stream::encodeMeshComponent(mesh, false, false));
    oldModel.reset(Stream::encodeModelComponent(model));

    // This is an import option for the current model asset, not an entity-wide preference.
    // A regular file assignment therefore returns to the default hierarchy behavior; the
    // explicit Hierarchy action is the only path that opts a model into static merging.
    const bool requestedMergeStaticMeshes = hasMergeStaticMeshesOverride
        ? mergeStaticMeshesOverride
        : false;
    const bool mergeStaticMeshesChanged = model.mergeStaticMeshes != requestedMergeStaticMeshes;

    const bool sameModelFile = MeshSystem::getModelFilenameKey(model.filename) == MeshSystem::getModelFilenameKey(modelPath);
    relayoutFrom = (sameModelFile && !isNewModel) ? model.gltfModel : nullptr;

    // A model on or under an Animation Player loads in the node-hierarchy layout (animation clips
    // spec 9.R3): one in another layout is rebuilt by this reload, the one step that switches it
    // (its arrangement is put back by node name below).
    if (firstExecution) {
        switchesLayout = sameModelFile && scene->getSystem<MeshSystem>()->needsNodeHierarchyReload(entity);
        movesLegacyRoot = switchesLayout && scene->getSystem<MeshSystem>()->getLegacyRootTransform(entity, legacyRoot);
    }

    // Only a reload that would throw away a local arrangement keeps the mesh children and
    // refreshes their geometry in place. Everything else rebuilds, so node changes still apply.
    // A reimport keeps the GameObjects of the nodes it still has, in every layout (keepParts).
    pairingParts = sameModelFile && !isNewModel && !mergeStaticMeshesChanged && !switchesLayout && canPairParts(model);
    reuseHierarchy = sameModelFile && !mergeStaticMeshesChanged && !switchesLayout && (pairingParts ||
        (model.nodesIdMapping.empty() && ProjectUtils::hasCustomMeshParenting(scene, entity)));

    reusedEntities.clear();
    if (reuseHierarchy && !pairingParts) {
        for (const auto& node : model.meshNodesMapping) {
            reusedEntities.push_back(node.second);
        }
    }
    if (firstExecution && pairingParts) {
        pairedFrom = model.gltfModel;
        recordKeptParts(scene, model);
    }
    // a reimport the pairing cannot take (nodes changed with skins or clips) rebuilds: the parts
    // holding a value the scene set are counted, as the rebuild drops those values
    if (firstExecution && keptNodes && !pairingParts && sameModelFile && model.gltfModel) {
        ModelImportNodes loaded;
        FbxImporter::readNodes(*model.gltfModel, loaded);
        if ((loaded.collapsedRoot >= 0) == (keptNodes->collapsedRoot >= 0)) {
            std::shared_ptr<MeshSystem> meshes = scene->getSystem<MeshSystem>();
            const bool hierarchy = !model.nodesIdMapping.empty();
            for (const auto& [node, part] : hierarchy ? model.nodesIdMapping : model.meshNodesMapping) {
                const Transform* placed = scene->findComponent<Transform>(part);
                if (!placed) continue;
                if (MeshSystem::restFields(*placed, meshes->getModelPartRest(model.gltfModel, node, hierarchy)) !=
                        (MeshSystem::ROOT_POSITION | MeshSystem::ROOT_ROTATION | MeshSystem::ROOT_SCALE)) {
                    droppedPartValues++;
                }
            }
        }
    }

    linksBefore.clear();
    for (unsigned int i = 0; i < mesh.numSubmeshes; i++) {
        const std::string linked = project->getMaterialFilePath(sceneId, entity, i);
        if (!linked.empty()) linksBefore.push_back({entity, i, linked});
    }

    // A different asset is a fresh import and its own materials win, but for a submesh linked to a
    // .material file, which keeps it (Unity's Mesh Renderer keeps its materials when its mesh
    // changes): the loader puts the linked values back on the submesh of the same index. Reloading
    // the same file keeps the submesh edits, taken now because the meshes holding them are deleted
    // below. A reuse keeps those meshes, so the loader restores them and these ordinals would be
    // the pre-remap ones.
    if (sameModelFile && !reuseHierarchy) {
        savedSubmeshOverrides = std::make_unique<SavedSubmeshes>();
        savedSubmeshOverrides->overrides = scene->getSystem<MeshSystem>()->collectSubmeshOverrides(entity, model);
    } else if (!sameModelFile) {
        for (unsigned int i = 0; i < mesh.numSubmeshes; i++) {
            const bool linked = Util::isMaterialFile(mesh.submeshes[i].material.name.path);
            mesh.submeshes[i].overrideFields = linked ? uint64_t(SubmeshOverride_Material) : 0;
        }
    }

    // Rebuilt nodes get the user's arrangement back by node name. Only the first run has the
    // parsed glTF to name the nodes; a redo reuses what it recorded.
    if (firstExecution && sameModelFile && !reuseHierarchy) {
        recordArrangement(sceneProject, model);
        recordRetargets(scene, model);
        recordPartMeshSettings(scene, model);
    }
    if (firstExecution && switchesLayout) {
        recordMorphWeights(scene, model);
    }
    parkEntities(sceneProject);
    detachRetargets(scene);

    std::vector<Entity> oldSubEntityRoots;
    if (!reuseHierarchy) {
        oldSubEntityRoots = collectModelDeleteRoots(scene, model);
    }
    prefabUndo.capture(project, sceneId, entity);
    if (pairingParts && !pairParts(sceneProject, model)) {
        unpairParts(scene);
        scene->getComponent<ModelComponent>(entity) = Stream::decodeModelComponent(oldModel);
        restoreRetargets(scene);
        unparkEntities(sceneProject);
        return false;
    }
    if (!oldSubEntityRoots.empty()) {
        // Unity: loading a model on a prefab instance's GameObject is an instance edit: its old
        // nodes that are prefab GameObjects become removed GameObject overrides, the new ones
        // added GameObjects (DeleteEntityCmd's default)
        oldSubEntitiesDeleteCmd = new DeleteEntityCmd(project, sceneId, oldSubEntityRoots, true);
        if (!oldSubEntitiesDeleteCmd->execute()) {
            delete oldSubEntitiesDeleteCmd;
            oldSubEntitiesDeleteCmd = nullptr;
            restoreRetargets(scene);
            unparkEntities(sceneProject);
            return false;
        }
    }

    // Clear stale model data before loading new model
    if (!reuseHierarchy) {
        model.skeleton = NULL_ENTITY;
        model.bonesIdMapping.clear();
        model.bonesNameMapping.clear();
        model.animations.clear();
        model.meshNodesMapping.clear();
        model.nodesIdMapping.clear();
        model.skinBindings.clear();
    }
    model.mergeStaticMeshes = requestedMergeStaticMeshes;

    applyAutoAnimationEntities(model);

    // The scene root node gets an entity of its own in the node hierarchy, which carries the
    // matrix the legacy model entity stood in for: taken off the entity, everything stays where
    // it was (undo puts oldTransform back)
    if (movesLegacyRoot) {
        Transform& rootTransform = scene->getComponent<Transform>(entity);
        const Matrix4 local = Matrix4::translateMatrix(rootTransform.position) *
            rootTransform.rotation.getRotationMatrix() * Matrix4::scaleMatrix(rootTransform.scale);
        (local * legacyRoot.inverse()).decompose(rootTransform.position, rootTransform.scale, rootTransform.rotation);
        rootTransform.needUpdate = true;
    }

    if (tryLoad()){
        finalizeLoad();
        return true;
    }

    if (Engine::isAsyncLoading() || MeshSystem::isModelImportPending(modelPath)){
        // Load (or the FBX's import) is in progress on a worker thread — accept the command and
        // finalize when ready
        setAsyncPending(true);
        cancelFlag = std::make_shared<std::atomic<bool>>(false);
        schedulePoll();
        return true;
    }

    // Synchronous failure — restore old state
    restoreTransform(scene);
    ProjectUtils::releaseMeshResources(scene, entity, scene->getComponent<MeshComponent>(entity));
    scene->getComponent<MeshComponent>(entity) = Stream::decodeMeshComponent(oldMesh);
    scene->getComponent<ModelComponent>(entity) = Stream::decodeModelComponent(oldModel);
    unpairParts(scene);
    restoreRetargets(scene);
    unparkEntities(sceneProject);
    if (createEntityCmd) {
        createEntityCmd->undo();
    }
    return false;
}

// The parent is not encoded, so the entity stays where it is in the hierarchy
void editor::ModelLoadCmd::restoreTransform(Scene* scene){
    Transform& transform = scene->getComponent<Transform>(entity);
    transform = Stream::decodeTransform(oldTransform, &transform);
    transform.needUpdate = true;
}

void editor::ModelLoadCmd::undo(){
    SceneProject* sceneProject = project->getScene(sceneId);
    Scene* scene = sceneProject->scene;
    // the reload rebuilds (and records) the model from its rest, not from a preview (clips 9.R7)
    // (a first load's undo writes oldTransform back: from the rest when the entity is previewed)
    if (entity != NULL_ENTITY && scene->isEntityCreated(entity) && (!isNewModel || PreviewOwner::writes(sceneId, entity))){
        PoseEditSession::suspendActiveFor(sceneId, {entity});
    }

    if (asyncPending) {
        // Async load still in flight — cancel it; no sub-entities have been created yet
        if (cancelFlag) cancelFlag->store(true);
        scene->getSystem<MeshSystem>()->cancelAsyncModelLoad(entity, modelPath);
        setAsyncPending(false);
    } else {
        // The attached entities sit on nodes this load created, which are removed below
        parkEntities(sceneProject);
        detachRetargets(scene);

        ModelComponent& model = scene->getComponent<ModelComponent>(entity);
        // a pairing reload removes only the GameObjects it made (below)
        std::vector<Entity> newSubEntityRoots = pairingParts ? std::vector<Entity>() : collectModelDeleteRoots(scene, model);
        if (reuseHierarchy) {
            // The kept children stay, so only the nodes this load added are removed
            newSubEntityRoots.erase(std::remove_if(newSubEntityRoots.begin(), newSubEntityRoots.end(),
                [this](Entity root) {
                    return std::find(reusedEntities.begin(), reusedEntities.end(), root) != reusedEntities.end();
                }), newSubEntityRoots.end());
        }
        if (!newSubEntityRoots.empty()) {
            DeleteEntityCmd newSubEntitiesDeleteCmd(project, sceneId, newSubEntityRoots, true);
            newSubEntitiesDeleteCmd.execute();
        }
    }

    // the GameObjects a pairing reload made for new nodes (those under another of them go with it)
    if (pairingParts) {
        const std::unordered_set<Entity> made(createdParts.begin(), createdParts.end());
        std::vector<Entity> madeRoots;
        for (Entity part : createdParts) {
            const Transform* transform = scene->isEntityCreated(part) ? scene->findComponent<Transform>(part) : nullptr;
            if (transform && !made.count(transform->parent)) madeRoots.push_back(part);
        }
        if (!madeRoots.empty()) {
            DeleteEntityCmd madeDeleteCmd(project, sceneId, madeRoots, true);
            madeDeleteCmd.execute();
        }
        createdParts.clear();
    }

    restoreMaterialLinks();

    // Restore old components
    restoreTransform(scene);
    ProjectUtils::releaseMeshResources(scene, entity, scene->getComponent<MeshComponent>(entity));
    scene->getComponent<MeshComponent>(entity) = Stream::decodeMeshComponent(oldMesh);
    scene->getComponent<ModelComponent>(entity) = Stream::decodeModelComponent(oldModel);

    if (oldSubEntitiesDeleteCmd) {
        oldSubEntitiesDeleteCmd->undo();
        delete oldSubEntitiesDeleteCmd;
        oldSubEntitiesDeleteCmd = nullptr;
    }
    restoreRetargets(scene);
    unparkEntities(sceneProject);
    if (pairingParts) {
        restoreKeptParts(scene);
        ProjectUtils::sortEntitiesByTransformOrder(scene, sceneProject->entities);
    }

    sceneProject->isModified = wasModified;

    prefabUndo.restore(project, sceneId);

    if (createEntityCmd) {
        createEntityCmd->undo();
        entity = NULL_ENTITY;
    }
}

std::string editor::ModelLoadCmd::describe() const{
    const std::string file = CommandNames::file(modelPath);
    if (createEntityCmd){
        return "Create Model " + file;
    }
    return "Load Model " + file + " (" + CommandNames::entity(project, sceneId, entity) + ")";
}

size_t editor::ModelLoadCmd::memoryBytes() const{
    return sizeof(*this) + yamlFootprint(oldTransform) + yamlFootprint(oldMesh) + yamlFootprint(oldModel) +
        (oldSubEntitiesDeleteCmd ? oldSubEntitiesDeleteCmd->memoryBytes() : 0) +
        (createEntityCmd ? createEntityCmd->memoryBytes() : 0) +
        reusedEntities.capacity() * sizeof(Entity) + parkedEntities.capacity() * sizeof(ParkedEntity) +
        movedParts.capacity() * sizeof(MovedPart) + keptParts.capacity() * sizeof(KeptPart) +
        partMoves.capacity() * sizeof(PartMove) + (pairedParts.capacity() + createdParts.capacity()) * sizeof(Entity) +
        (linksBefore.capacity() + droppedLinks.capacity() + addedLinks.capacity()) * sizeof(MaterialLink);
}
