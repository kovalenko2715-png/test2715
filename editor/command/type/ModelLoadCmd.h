// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "command/Command.h"
#include "command/CommandNames.h"
#include "util/YamlFootprint.h"
#include "command/type/DeleteEntityCmd.h"
#include "command/type/CreateEntityCmd.h"
#include "Project.h"
#include "command/PrefabEditUndo.h"
#include "math/Vector3.h"
#include "math/Quaternion.h"
#include "math/Matrix4.h"
#include "asset/AssetRef.h"
#include "render/Render.h"
#include "shader/ShaderUniforms.h"
#include "yaml-cpp/yaml.h"

#include <atomic>
#include <map>
#include <memory>
#include <utility>

namespace tinygltf{
    class Model;
}

namespace jasperengine{
    struct ModelComponent;
    enum class LodFadeMode;
}

namespace jasperengine::editor{

    struct ModelImportNodes;

    class ModelLoadCmd: public Command{

    private:
        YAML::Node oldTransform;
        YAML::Node oldMesh;
        YAML::Node oldModel;
        DeleteEntityCmd* oldSubEntitiesDeleteCmd = nullptr;
        CreateEntityCmd* createEntityCmd = nullptr;

        Project* project;
        uint32_t sceneId;
        Entity entity;

        std::string modelPath;
        bool hasMergeStaticMeshesOverride = false;
        bool mergeStaticMeshesOverride = false;

        bool wasModified;
        PrefabEditUndo prefabUndo;
        bool isNewModel = false;
        // the file's clip count for Animation Entities: Auto (S77 R38), read on the first load
        // (-1 until it can be read: an FBX's first import may still run)
        int autoClipCount = -1;
        // A reload that switches the model to the node-hierarchy layout (animation clips spec 9.R3),
        // decided on the first run (the old component a redo starts from no longer says how it was
        // loaded), and the glTF scene root's matrix the legacy model entity stood in for
        bool switchesLayout = false;
        bool movesLegacyRoot = false;
        Matrix4 legacyRoot;
        bool reuseHierarchy = false;
        bool asyncPending = false;
        bool hasDropSurface = false;
        // the Transform values a creation gave (create_entity), which a first load keeps over the
        // file's scene root (taken when the load starts: an async load ends after the creation's steps)
        bool keepPosition = false;
        bool keepRotation = false;
        bool keepScale = false;
        Vector3 keptPosition;
        Quaternion keptRotation;
        Vector3 keptScale;
        // the parse a reload of the same file starts from: a Collapse Single Root change between it
        // and the new one gives the model's own Transform the root's values or takes them back
        // (MeshSystem::takeRootTransform / releaseRootTransform, spec S94 F51)
        std::shared_ptr<tinygltf::Model> relayoutFrom;
        Vector3 dropNormal = Vector3(0, 1, 0);
        bool dropAlign = false;
        Vector3 dropPoint;
        std::shared_ptr<std::atomic<bool>> cancelFlag;

        // Mesh children the reload keeps, so undo only removes the ones it created
        std::vector<Entity> reusedEntities;

        // A node hierarchy is rebuilt rather than refreshed, so a same-file reload records what the
        // user arranged and puts it back by node name once the new nodes exist.
        struct NodeRef {
            int index = -1;
            std::string name;
            bool bone = false; // a joint, which the flat skin path keeps apart from a mesh at the same index
        };
        struct LocalPose {
            Vector3 position;
            Quaternion rotation;
            Vector3 scale;
        };
        // An entity the user hung on a model node; parked at the model while the node is rebuilt
        struct ParkedEntity {
            Entity entity = NULL_ENTITY;
            Entity oldParent = NULL_ENTITY;
            NodeRef parent;
            LocalPose pose;
        };
        // An imported part the user moved away from where the file puts it
        struct MovedPart {
            NodeRef part;
            Entity userParent = NULL_ENTITY; // a local group or the model itself
            NodeRef nodeParent;              // when it was dropped on another model node
            LocalPose pose;
        };
        std::vector<ParkedEntity> parkedEntities;
        std::vector<MovedPart> movedParts;
        // A reimport (keepParts): the model's GameObjects stand for the new import's nodes of the
        // same name and reload in place, as reopening the scene does, so everything the scene set
        // on them stays. A part's position, rotation or scale still at the old file's value
        // (oldRest, read from the parse the part was loaded from) takes the new file's once the
        // load ends (MeshSystem::takePartTransform); a redo puts `after` back, an undo `before`.
        // A node the new file adds gets a GameObject; a part whose node is gone is removed (what
        // the user hung on it moves to the model), and the Console says which.
        struct KeptPart {
            Entity part = NULL_ENTITY;
            bool hierarchy = false;
            Matrix4 oldRest;
            LocalPose before;
            LocalPose after;
        };
        std::shared_ptr<const ModelImportNodes> keptNodes;
        // the parse the parts were loaded from, taken on the first run (an undo leaves the model without one)
        std::shared_ptr<tinygltf::Model> pairedFrom;
        // decided by each run: the reload pairs the parts (else it rebuilds them)
        bool pairingParts = false;
        bool keptPartsTaken = false;
        std::vector<KeptPart> keptParts;
        // the parent changes the pairing made, undone in reverse
        struct PartMove {
            Entity entity = NULL_ENTITY;
            Entity oldParent = NULL_ENTITY;
            LocalPose pose;
        };
        std::vector<PartMove> partMoves;
        std::vector<Entity> pairedParts;
        std::vector<Entity> createdParts;
        std::vector<std::string> removedPartNames;
        std::vector<std::string> movedChildNames;
        // a reimport that rebuilds the parts (nodes changed on a model with skins or clips): how
        // many held a value the scene set, which the rebuild drops (said once, and in an export's report)
        int droppedPartValues = 0;
        bool canPairParts(const ModelComponent& model) const;
        bool pairParts(SceneProject* sceneProject, ModelComponent& model);
        void recordKeptParts(Scene* scene, const ModelComponent& model);
        // whether the load changed what the scene stores of the parts
        bool takeKeptParts(Scene* scene, const ModelComponent& model);
        void restoreKeptParts(Scene* scene);
        // a run that fails before its load ends: the pairing taken back
        void unpairParts(Scene* scene);
        void reportReimport(Scene* scene, const ModelComponent& model);
        // An action of the user's (a track of an entity Animation, a tween) whose target is a model
        // node: kept out of the rebuild's delete (an action is a virtual child of its target) and
        // pointed at the rebuilt node of the same glTF node; undo gives it its old target back
        struct RetargetedAction {
            Entity action = NULL_ENTITY;
            Entity oldTarget = NULL_ENTITY;
            NodeRef node;
        };
        std::vector<RetargetedAction> retargetedActions;

        // The generated mesh entities are destroyed before the load, so their submesh edits are
        // taken aside here. Empty when the asset itself changed.
        // (MeshSystem::SubmeshOverrides, out of line: the header stays off the mesh component, whose
        // edits would rebuild every includer, tools/check_fanout.py)
        struct SavedSubmeshes;
        std::unique_ptr<SavedSubmeshes> savedSubmeshOverrides;
        // The blend shape weights of the mesh parts by glTF node, carried across a layout switch
        // (R3): its rebuild makes new mesh entities (a legacy model entity's own mesh moves to its
        // node's entity). Taken on the first run, put back after every load of it.
        std::map<int, std::vector<float>> savedMorphWeights;
        void recordMorphWeights(Scene* scene, const ModelComponent& model);
        void restoreMorphWeights(Scene* scene, const ModelComponent& model);

        // The mesh-wide settings of the parts (shadows, lights, shaders...) the user set, carried by
        // node to the parts a same-file rebuild makes, like the arrangement. Not the winding order:
        // the loader derives it from the node's transform, which a re-export may mirror
        struct PartMeshSettings {
            NodeRef part;
            bool castShadows = true;
            bool receiveShadows = true;
            bool staticShadowCaster = false;
            bool receiveLights = true;
            bool receiveIBL = true;
            CullingMode cullingMode = CullingMode::BACK;
            bool lodEnabled = false;
            float lodBias = 1.0f;
            bool transparent = false;
            bool autoTransparency = true;
            ShaderRef customShader;
            ShaderRef customDepthShader;
            bool renderInReflectionProbes = true;
            bool shadowsBillboard = false;
            bool allowGpuInstancing = false;
            bool renderOnTop = false;
            LodFadeMode lodFadeMode = LodFadeMode();
            bool lodAnimateCrossFading = false;
            float lodFadeTransitionWidth = 0.0f;
            float lodCullBelow = 0.0f;
            ShaderUniformValues shaderUniforms;
        };
        std::vector<PartMeshSettings> savedPartSettings;
        void recordPartMeshSettings(Scene* scene, const ModelComponent& model);
        void restorePartMeshSettings(Scene* scene, const ModelComponent& model);

        // The .material links of the project's table (Project::linkMaterialFile) follow what the
        // load put in the submeshes: a link of the Model's own mesh whose submesh no longer names
        // the file is dropped, a submesh that names one without a link (a part the load made) is
        // linked. Undo puts the table back.
        struct MaterialLink {
            Entity entity = NULL_ENTITY;
            unsigned int submesh = 0;
            std::string file;
        };
        std::vector<MaterialLink> linksBefore;
        std::vector<MaterialLink> droppedLinks;
        std::vector<MaterialLink> addedLinks;
        void syncMaterialLinks(Scene* scene, const ModelComponent& model);
        void restoreMaterialLinks();

        static std::vector<Entity> collectModelDeleteRoots(Scene* scene, const ModelComponent& model);
        static bool isMappedMeshNode(const ModelComponent& model, Entity entity);
        static NodeRef makeNodeRef(const ModelComponent& model, int nodeIndex, bool bone);
        static Entity findModelNode(const ModelComponent& model, const NodeRef& ref);
        static void attachLocal(Scene* scene, Entity child, Entity parent, const LocalPose& pose);

        // a Collapse Single Root change of this reload: the root values the instance takes or gives back

        void relayoutRoot(Scene* scene, const ModelComponent& model);

        void recordArrangement(SceneProject* sceneProject, const ModelComponent& model);
        void restoreArrangement(SceneProject* sceneProject, const ModelComponent& model);
        void recordRetargets(Scene* scene, const ModelComponent& model);
        // the actions point at nothing while the old nodes go and the new ones come
        void detachRetargets(Scene* scene);
        void applyRetargets(Scene* scene, const ModelComponent& model);
        void restoreRetargets(Scene* scene);
        void parkEntities(SceneProject* sceneProject);
        void unparkEntities(SceneProject* sceneProject);

        bool tryLoad();
        // Animation Entities: Auto for a first load, once the file (an FBX's import) can be read
        void applyAutoAnimationEntities(ModelComponent& model);
        void finalizeLoad();
        // the next try: on the next frame, or once the FBX's import lands (S98 REQ-33)
        void schedulePoll();
        void restoreTransform(Scene* scene);

        // Loads still running on a worker, by scene and Model entity
        static std::map<std::pair<uint32_t, Entity>, ModelLoadCmd*>& getPendingLoads();
        void setAsyncPending(bool pending);
        void finishPendingLoad();

    public:
        ModelLoadCmd(Project* project, uint32_t sceneId, Entity entity, const std::string& modelPath);
        ModelLoadCmd(Project* project, uint32_t sceneId, Entity entity, const std::string& modelPath, bool mergeStaticMeshes);
        ModelLoadCmd(Project* project, uint32_t sceneId, const std::string& entityName, const Vector3& position, const std::string& modelPath);
        // a Scene view drop: once loaded, the model's bottom rests on the surface at its position
        // (normal), its up axis turned onto the normal when align (S26 R16)
        void setDropSurface(const Vector3& normal, bool align);
        // A new model keeps these Transform values of its GameObject: the file's scene root (a
        // collapsed root's own values, spec S94 F51) fills only the others
        void keepTransform(bool position, bool rotation, bool scale);
        // A reimport of the loaded file (Project::reloadModelFile), `nodes` the new import's: the
        // model's GameObjects are kept by node name (KeptPart), and the scene stays saved when
        // nothing it stores changed
        void keepParts(std::shared_ptr<const ModelImportNodes> nodes);
        // Terrain object placement: created quiet, under `parent`, with a local transform
        ModelLoadCmd(Project* project, uint32_t sceneId, const std::string& entityName, Entity parent, const Vector3& position, const Quaternion& rotation, const Vector3& scale, const std::string& modelPath);
        ~ModelLoadCmd() override;

        bool execute() override;
        void undo() override;

        // "Load Model robot.glb (Robot)"; a GameObject made for it: "Create Model robot.glb"
        std::string describe() const override;
        const char* typeName() const override { return "ModelLoadCmd"; }
        size_t memoryBytes() const override;


        // Whether a load into this Model is still running on a worker
        static bool isLoadPending(uint32_t sceneId, Entity entity);
        // Waits for a load into this Model still running on a worker and finishes it now
        static void completePendingLoad(uint32_t sceneId, Entity entity);

        // A Model value its load reads (animationEntities, preserveHierarchy: spec S94 F47) set to
        // `value`, with the reload that applies it in the same undo step when the model has a
        // file. Null when `property` is not one of them.
        static bool isLoadOption(const std::string& property);
        static Command* setLoadOption(Project* project, uint32_t sceneId, Entity entity, const std::string& property, bool value);
        // Removed Parts (#1061): the Model's removedParts set to `parts`, with the reload that applies
        // it in the same undo step (the other parts keep their GameObjects and what the scene set on
        // them; a part taken off the list comes back with the file's values). Null with `error` (the
        // reason and what to do) when the list cannot apply: a prefab instance, a merged or baked
        // model, a kept skin's bone, the last mesh, a part the model's own clips animate
        static Command* setRemovedParts(Project* project, uint32_t sceneId, Entity entity, const std::vector<std::string>& parts,
                                        std::string& error);
        // The Model whose file node GameObject `part` stands for (its nearest Model above it), with
        // the node's path in the list's terms; NULL_ENTITY for a GameObject that is no node of a loaded model
        static Entity findModelPart(Scene* scene, Entity part, std::string* path = nullptr, int* node = nullptr);
        // Keep Only This Part: the model's list gains every node but `part`, the nodes holding it and
        // the nodes under it (setRemovedParts: one undo step, the same refusals)
        static Command* keepOnlyPart(Project* project, uint32_t sceneId, Entity part, std::string& error);
    };

}
