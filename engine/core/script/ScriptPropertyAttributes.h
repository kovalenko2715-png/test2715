// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "Export.h"
#include "ScriptProperty.h"

#include <functional>
#include <string>
#include <vector>

typedef struct lua_State lua_State;

namespace jasperengine {

    // Script property attributes, the enum type and gizmo hints (docs/specs/S106-level-design.md R43 to
    // R46): the keys of a `properties` entry beyond name, type and default, read the same way by the
    // editor's parser and by the runtime's Data Asset reader; the one check of a value against them
    // (the Inspector's marks, MCP, the Scene view's gizmos and check_level call it); the clamp of an edit.

    // the annotation on the first line of an enum module: a Lua file that returns its list
    constexpr const char* SCRIPT_ENUM_ANNOTATION = "---@enum";

    JASPERENGINE_API const char* scriptPropertyGizmoName(ScriptPropertyGizmo gizmo);   // "radius", ...; "" for None
    JASPERENGINE_API bool scriptPropertyGizmoFromName(const std::string& name, ScriptPropertyGizmo& gizmo);

    // What `enum = "<written>"` names, as require() takes it ("enums.EnemyKind"); false and why
    using ScriptEnumResolver = std::function<bool(const std::string& written, std::string& moduleName, std::string& error)>;

    // The attribute keys of the `properties` entry (a table) at `entry`, for a property of `type`
    // (`elementType`: a list's). False with the message for an authoring mistake: a key of the wrong
    // kind, a key on a type it does not apply to, an unknown gizmo or unit, min above max, a step not
    // above 0, an enum with no list or two of them. An enum module that does not resolve or load is
    // no mistake of the entry: its reason goes to out.enumError and every value is then flagged.
    // The module runs through require() in L: the editor's sandbox, or the game's state.
    JASPERENGINE_API bool readScriptPropertyAttributes(lua_State* L, int entry, ScriptPropertyType type, ScriptPropertyType elementType,
                                                       const ScriptEnumResolver& resolveEnum, ScriptPropertyAttributes& out,
                                                       std::string& error);
    // An enum list at `index`: an array of names, or of {name = "Key", color = "#FFCC00"} tables
    // ({"Key", "#FFCC00"} too; a colour is "#RRGGBB", "#RRGGBBAA" or {r, g, b[, a]} from 0 to 1).
    // Names are unique and not empty. False with the reason
    JASPERENGINE_API bool readScriptEnumOptions(lua_State* L, int index, std::vector<ScriptEnumOption>& out, std::string& error);

    // The three error states of R45, which no setting hides
    enum class ScriptPropertyIssueKind {
        RequiredUnset,  // a `required` reference, prefab or asset left at None (or a required list empty)
        InvalidEnum,    // an enum name the list lacks (kept as stored), or a module that gave no list
        OutOfRange      // a number outside min/max (kept as stored: only edits clamp)
    };
    JASPERENGINE_API const char* scriptPropertyIssueKindName(ScriptPropertyIssueKind kind);  // "required_unset", "invalid_enum", "out_of_range"

    struct ScriptPropertyIssue {
        ScriptPropertyIssueKind kind = ScriptPropertyIssueKind::RequiredUnset;
        std::string property;
        int element = -1;       // a list's element, -1 for the property itself
        std::string message;    // "speed is 12, outside 0 to 10"
        std::string fix;        // "set speed between 0 and 10"
    };

    // The errors of `value` against what the property declares, in element order; none when it is fine.
    // Scene-free: a reference to a GameObject that no longer exists is check_level's (it needs the scene)
    JASPERENGINE_API std::vector<ScriptPropertyIssue> scriptPropertyIssues(const std::string& name, ScriptPropertyType type,
                                                                           ScriptPropertyType elementType,
                                                                           const ScriptPropertyAttributes& attributes,
                                                                           const ScriptPropertyValue& value);
    // property.value against property.attributes
    JASPERENGINE_API std::vector<ScriptPropertyIssue> scriptPropertyIssues(const ScriptProperty& property);

    // An edited value clamped to min/max (ints to the whole numbers inside); a list element by element.
    // Anything but a number is returned as it is
    JASPERENGINE_API ScriptPropertyValue scriptPropertyClamped(const ScriptPropertyAttributes& attributes, const ScriptPropertyValue& value);
    JASPERENGINE_API ScriptPropertyElement scriptPropertyElementClamped(const ScriptPropertyAttributes& attributes, const ScriptPropertyElement& element);

}
