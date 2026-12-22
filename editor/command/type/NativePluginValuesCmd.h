// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "command/Command.h"
#include "Project.h"

#include <map>
#include <string>

namespace jasperengine::editor{

    // Project Settings > Native Plugins > <plugin>: the per-project values of the drop-in plugins
    // (project.yaml nativePlugins, S103 R21) before and after one edit (a field, Remove, MCP
    // set_project_settings native_plugins.<Name>.<VALUE>), in the project history; executing or
    // undoing it applies them (the next build substitutes them) and saves project.yaml
    class NativePluginValuesCmd: public Command{

    public:
        using Values = std::map<std::string, std::map<std::string, std::string>>;

    private:
        Project* project;
        Values before;
        Values after;

        bool apply(const Values& values);

    public:
        NativePluginValuesCmd(Project* project, const Values& after);

        bool execute() override;
        void undo() override;
        // the keys of one set_project_settings call, or the keystrokes of one field, are one step
        bool mergeWith(Command* otherCommand) override;
        bool isNoOp() const override { return before == after; }

        std::vector<Touched> touchedPaths(bool undo) const override;
        bool affectsStructure() const override { return false; }

        std::string describe() const override { return "Change Native Plugin Values"; }
        const char* typeName() const override { return "NativePluginValuesCmd"; }
    };

}
