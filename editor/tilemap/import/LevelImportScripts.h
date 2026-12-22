// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The files a map import generates for its objects and enums (docs/specs/S106-level-design.md R74,
// R77, R78): an entity's Lua script whose `properties` declare its fields (types, ranges,
// defaults, enum, gizmo hints), the `---@enum` module of an LDtk enum, and the placement block a
// generated prefab carries. Pure text: the same plan gives the same bytes (R129, R139).

#ifndef TILEMAP_LEVEL_IMPORT_SCRIPTS_H
#define TILEMAP_LEVEL_IMPORT_SCRIPTS_H

#include "tilemap/import/ImportPlan.h"
#include "util/PrefabPlacement.h"

#include <string>
#include <vector>

namespace jasperengine::editor::tilemapimport {

    // A name usable as a Lua module, a class and a file name: letters, digits and '_' (anything
    // else '_'), not starting with a digit; `fallback` when nothing is left
    std::string luaIdentifier(const std::string& text, const std::string& fallback = "Entity");

    // a name every script has (enabled, isActiveAndEnabled, gameObject): no property may take it,
    // so a field of that name is left out of a generated script (and reported)
    bool reservedPropertyName(const std::string& name);

    // the script property type a field becomes ("int", "float", "bool", "string", "color4",
    // "enum", "vec2", "entity"); of a list's elements for an array
    const char* fieldPropertyType(ImportFieldType type);

    // The gizmo hint a field's declaration can carry (R45): the plan's, when it fits the property's
    // type (points, path and loop on lists of vec2; radius on numbers; label on scalars; link on
    // references; tint on colours); "" otherwise
    std::string fittingGizmo(const ImportFieldDef& field);

    // A generated script `className` declaring `fields` but the reserved ones (R74, R78). `origin`
    // says what it came from ("an LDtk entity", "the levels of an LDtk project") in its first comment
    std::string fieldsScriptText(const std::string& className, const std::vector<ImportFieldDef>& fields, const std::string& origin);

    // R77: an LDtk enum as a `---@enum` module: its names, each with its colour
    std::string enumModuleText(const ImportEnum& values);

    // R74: the placement block of an entity's generated prefab: its colour and count limit, and
    // the chain of its first auto-chained reference. `notes` receives what LDtk's limit means that
    // the block cannot (a limit per world or per layer is counted per Level)
    PrefabPlacement entityPlacement(const ImportEntityDef& entity, std::vector<std::string>* notes = nullptr);

    // "#rrggbb" as sRGB 0-1 with alpha 1; false when it is no colour
    bool hexColor(const std::string& text, Vector4& out);

}

#endif // TILEMAP_LEVEL_IMPORT_SCRIPTS_H
