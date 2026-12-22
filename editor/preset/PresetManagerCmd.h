// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "command/Command.h"
#include "preset/DefaultPreset.h"

#include <string>
#include <vector>

namespace jasperengine::editor{

    class Project;

    // A change of Project Settings > Preset Manager's rows, one undo step
    // (docs/specs/scene-check-presets-build-content.md R25). It keeps both row lists whole, GUIDs
    // included, so undo and redo put them back even after a preset file they name was deleted
    // or moved: only the first execute checks the preset files.
    class PresetManagerCmd: public Command{
    private:
        Project* project;
        std::vector<DefaultPreset> before;
        std::vector<DefaultPreset> after;
        std::string name;

        void set(const std::vector<DefaultPreset>& rows);

    public:
        // after: rows checked by the caller (presets::managerFromJson or rows built from picked assets)
        PresetManagerCmd(Project* project, std::vector<DefaultPreset> after, std::string name);

        bool execute() override;
        void undo() override;
        bool affectsStructure() const override { return false; }
        std::string describe() const override { return name; }
        const char* typeName() const override { return "PresetManagerCmd"; }
    };

}
