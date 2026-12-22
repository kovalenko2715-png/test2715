// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "command/Command.h"
#include "Project.h"

#include <cstdint>

namespace jasperengine::editor{

    // Project Settings > Graphics > Decals > Max Decals before and after one edit (the window's
    // Apply, MCP set_project_settings decals.max_decals), in the project history; executing or
    // undoing it applies the pool size to the engine and saves project.yaml
    // (docs/specs/scene-rendering-controls.md R46)
    class MaxDecalsSettingsCmd: public Command{

    private:
        Project* project;
        uint32_t before;
        uint32_t after;

        bool apply(uint32_t maxDecals);

    public:
        MaxDecalsSettingsCmd(Project* project, uint32_t before, uint32_t after);

        bool execute() override;
        void undo() override;

        std::vector<Touched> touchedPaths(bool undo) const override;
        bool affectsStructure() const override { return false; }

        std::string describe() const override { return "Change Max Decals"; }
        const char* typeName() const override { return "MaxDecalsSettingsCmd"; }
    };

}
