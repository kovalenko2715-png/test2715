// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "command/Command.h"
#include "Project.h"

#include <cstdint>
#include <vector>

namespace jasperengine::editor {

    // Scene Settings > String Tables (docs/specs/content-bundles.md R48): the scene's list of
    // .stringtable assets replaced, undone to the list before. The scene is found by id at execute
    // and undo (Project::scenes moves when a scene opens).
    class SceneStringTablesCmd : public Command {
    private:
        Project* project;
        uint32_t sceneId;
        std::vector<AssetRef> oldTables;
        std::vector<AssetRef> newTables;
        bool wasModified = false;

    public:
        SceneStringTablesCmd(Project* project, uint32_t sceneId, std::vector<AssetRef> tables);

        // A String Table named by its project-relative path or GUID, as the list stores it; false
        // with the fix when it is no .stringtable of the project
        static bool tableRef(Project& project, const std::string& pathOrGuid, AssetRef& out, std::string& error);

        bool execute() override;
        void undo() override;
        bool affectsStructure() const override { return false; }
        bool isNoOp() const override { return oldTables == newTables; }

        std::string describe() const override { return "Set String Tables"; }
        const char* typeName() const override { return "SceneStringTablesCmd"; }
    };

}
