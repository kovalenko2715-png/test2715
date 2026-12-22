// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "component/ScriptComponent.h"
#include "script/ScriptPropertyAttributes.h"

#include <filesystem>
#include <string>
#include <vector>

namespace jasperengine::editor {

    class Project;

    // What Lua scripts declare about their properties beyond type and default (docs/specs/S106-level-design.md
    // R43 to R45: min, max, step, tooltip, header, multiline, required, the enum's names, the gizmo hint):
    // kept from the last read of each script file, the saved file or the code editor's buffer. Scenes never
    // store it (R137), so a GameObject decoded from a file, a paste or a prefab sees its script's current
    // attributes here, not in its stored records. The Inspector, MCP, the Scene view's field gizmos and
    // check_level read them through this class. Any thread.
    class ScriptFieldInfo {
    public:
        // The attributes the entry's script declares for `property`; the defaults (nothing declared) for a
        // C++ script, a property the file does not declare, or a file that does not read. A file not read
        // yet in this session is read now, once
        static ScriptPropertyAttributes attributes(Project* project, const ScriptEntry& entry, const std::string& property);
        // `property` with its declared attributes filled in
        static ScriptProperty withAttributes(Project* project, const ScriptEntry& entry, const ScriptProperty& property);
        // The R45 errors of the property's value (unset required, invalid enum name, out of range)
        static std::vector<ScriptPropertyIssue> issues(Project* project, const ScriptEntry& entry, const ScriptProperty& property);

        // What a successful read of `file` declared (ProjectUtils's Lua parser records each one)
        static void record(const std::filesystem::path& file, const std::vector<ScriptProperty>& properties);
    };

}
