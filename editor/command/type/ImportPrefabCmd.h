// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "command/Command.h"
#include "command/CommandNames.h"
#include "command/PlayChangeReview.h"
#include "Project.h"
#include "math/Vector3.h"
#include "math/Quaternion.h"
#include <cstdint>
#include <filesystem>
#include <vector>

namespace fs = std::filesystem;

namespace jasperengine::editor{

    class ImportPrefabCmd: public Command{

    private:
        Project* project;
        uint32_t sceneId;
        fs::path filepath;
        std::string guid;   // the prefab's asset GUID, taken on the first execute
        Entity parent;
        bool needSaveScene;

        std::vector<Entity> importedEntities;
        Entity rootEntity;
        std::vector<Entity> lastSelected;
        bool wasModified;
        bool addedToParentPrefab;
        bool addToParentPrefab = false;

        bool quiet = false;
        bool hasPlacement = false;
        Vector3 placementPosition;
        Quaternion placementRotation;
        Vector3 placementScale = Vector3::UNIT_SCALE;
        bool hasDropPosition = false;
        bool dropKeepsZ = false;
        Vector3 dropPosition;
        // a 3D drop rests on the surface it hit (S26 R16)
        bool hasDropSurface = false;
        Vector3 dropNormal = Vector3(0, 1, 0);
        bool dropAlign = false;
        Quaternion importedRootRotation;
        bool hasDropRotation = false;
        Quaternion dropRotation;
        bool hasDropScale = false;
        Vector3 dropScale = Vector3::UNIT_SCALE;
        std::string rootName;   // empty: the prefab root's

    public:
        ImportPrefabCmd(Project* project, uint32_t sceneId, const fs::path& filepath, Entity parent = NULL_ENTITY, bool needSaveScene = true);

        bool execute() override;
        void undo() override;


        std::vector<Entity> getImportedEntities() const;

        // Terrain object placement: the root is transformed on every execute, so redo lands
        // in the same spot
        void setPlacement(const Vector3& position, const Quaternion& rotation, const Vector3& scale);
        void setQuiet(bool quiet);
        // Nest the instance in the parent's prefab, as Prefab Mode does (MCP instantiate_prefab)
        void setAddToParentPrefab(bool add);
        // Scene view drop: the root goes to this world position, keeping the prefab root's
        // rotation and scale (keepZ: its z too, a 2D drop), on every execute
        void setDropPosition(const Vector3& position, bool keepZ = false);
        // ...and rests the instance's bottom on the surface there (normal), its up axis turned
        // onto the normal when align (Align to Surface)
        void setDropSurface(const Vector3& normal, bool align);
        // MCP instantiate_prefab: the root's local rotation, and its name instead of the prefab
        // root's (numbered as that one is, when a sibling where it lands has it), on every execute
        void setDropRotation(const Quaternion& rotation) { hasDropRotation = true; dropRotation = rotation; }
        // ...and its local scale (a generator places scaled pieces in one step, #1067)
        void setDropScale(const Vector3& scale) { hasDropScale = true; dropScale = scale; }
        void setRootName(const std::string& name) { rootName = name; }
        Entity getRootEntity() const;
        // the root's rotation as the prefab gives it (before a surface alignment)
        Quaternion getRootRotation() const { return importedRootRotation; }

        // "Instantiate Prefab Door.prefab"
        std::string describe() const override { return "Instantiate Prefab " + CommandNames::file(filepath); }
        const char* typeName() const override { return "ImportPrefabCmd"; }
        void collectKeepCommands(KeepContext& context) const override { context.addCreated(rootEntity); }
        size_t memoryBytes() const override {
            return sizeof(*this) + rootName.capacity() + (importedEntities.capacity() + lastSelected.capacity()) * sizeof(Entity);
        }
        uint32_t getSceneId() const { return sceneId; }
    };

}
