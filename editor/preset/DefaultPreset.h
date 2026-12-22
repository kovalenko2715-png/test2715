// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// A row of Project Settings > Preset Manager (docs/specs/scene-check-presets-build-content.md R10):
// the default preset of a component type, for the GameObjects whose name matches the filter.
// editor/preset/Preset.h applies them.

#include <string>

namespace jasperengine::editor {

    struct DefaultPreset {
        std::string component;   // the component key ("light")
        std::string guid;        // the preset's GUID
        std::string path;        // project-relative hint
        std::string filter;      // a glob (* ?) over the GameObject's name, case-insensitive; "" all

        bool operator==(const DefaultPreset& other) const {
            return component == other.component && guid == other.guid && path == other.path && filter == other.filter;
        }
    };

}
