// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The names of script properties in prefab overrides (editor/project/PREFABS.md, section 7,
// "Script properties"; S106 R47): "scripts[<script>].<field>", where <script> is the index of
// the script in the Script component (the Inspector's and MCP's names, and what overrides
// written before S106 hold), or the script's class name ("Enemy", "Enemy#1" for the second
// script of that class on the GameObject). A new override names the script by class, so
// reordering the prefab's scripts or adding one does not move it to another script.

#include "Catalog.h"   // ComponentType
#include "registry/EntityRegistry.h"

#include <set>
#include <string>
#include <vector>

namespace jasperengine {
    struct ScriptEntry;
}

namespace jasperengine::editor::ScriptOverrideNames {

    // "scripts[<script>].<field>" split; false for any other name
    bool split(const std::string& name, std::string& script, std::string& field);
    // The index of the script <script> names (an index, or a class name with its "#k"), or
    // scripts.size() when no script matches
    size_t findScript(const std::vector<ScriptEntry>& scripts, const std::string& script);
    // The class name form of scripts[index] ("Enemy", "Enemy#1"); the index when its class name
    // cannot be one (empty, or a character the form uses)
    std::string scriptName(const std::vector<ScriptEntry>& scripts, size_t index);

    // A Script property's override name for a new edit: an index form becomes the class form;
    // any other name (another component's, "scripts", "*") stays
    std::string stableName(EntityRegistry* registry, Entity entity, ComponentType type, const std::string& name);
    // The index form of a Script property's name on this GameObject (what the Catalog lists);
    // a name it cannot resolve, and any other name, stays
    std::string indexName(EntityRegistry* registry, Entity entity, ComponentType type, const std::string& name);
    std::vector<std::string> indexNames(EntityRegistry* registry, Entity entity, ComponentType type, const std::vector<std::string>& names);
    // Whether `names` holds `name` in either form (the same script property on this GameObject)
    bool sameProperty(EntityRegistry* registry, Entity entity, ComponentType type, const std::string& a, const std::string& b);
    // The name of `names` that is `name` in either form, empty when none is
    std::string findIn(EntityRegistry* registry, Entity entity, ComponentType type, const std::set<std::string>& names, const std::string& name);

}
