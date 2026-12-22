// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "command/Command.h"
#include "util/PrefabPlacement.h"

#include <filesystem>
#include <optional>
#include <string>

namespace jasperengine::editor {

    class Project;

    // A prefab asset's placement block set, changed or removed (S106 R49, R112), one step of the
    // project history: the asset's in-memory block, then its file written as a Prefab Mode save
    // writes it (Project::savePrefabToDisk). Undo puts the block it had back and writes again.
    class PrefabPlacementCmd : public Command {
    public:
        // `prefab`: project-relative; `after` none removes the block
        PrefabPlacementCmd(Project* project, std::filesystem::path prefab, std::optional<PrefabPlacement> after, std::string stepName);

        bool execute() override;
        void undo() override;
        bool affectsStructure() const override { return false; }
        bool isNoOp() const override { return before == after; }
        std::string describe() const override { return stepName; }
        const char* typeName() const override { return "PrefabPlacementCmd"; }
        std::vector<Touched> touchedPaths(bool undo) const override;
        // why the last execute or undo failed ("" when it did not)
        std::string failure() const override { return lastFailure; }

    private:
        Project* project;
        std::filesystem::path prefab;
        std::optional<PrefabPlacement> before;
        std::optional<PrefabPlacement> after;
        std::string stepName;
        bool captured = false;
        std::string lastFailure;

        bool write(const std::optional<PrefabPlacement>& placement);
    };

}
