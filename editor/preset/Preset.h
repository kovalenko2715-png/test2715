// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Presets (docs/specs/scene-check-presets-build-content.md R6-R11, D4-D6), Unity's Presets: a
// `.preset` asset holds one component type's values (the component's full encode, as Copy
// Component takes it) and the properties it leaves alone when applied. Asset references keep their
// GUID and path; references to scene GameObjects are dropped when it is saved, and applying keeps
// each target's own. Applying is one undo step (ComponentValuesCmd). The Preset Manager (Project
// Settings, project.yaml `presetManager`) names a default preset per component type, with an
// optional name filter: the Inspector's Add Component and add_component apply the first matching
// one in the step that adds the component (AddComponentCmd).
//
//   preset:
//     component: light
//     excluded: [intensity]
//     values: { ... }
//
// Main thread (the ECS and the project).

#include "Catalog.h"
#include "preset/DefaultPreset.h"
#include "ecs/Entity.h"

#include "mcp/McpJson.h"
#include "util/YamlValue.h"
#include "yaml-cpp/yaml.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine {
    class Scene;
}

namespace jasperengine::editor {

    class Command;
    class Project;

    struct Preset {
        ComponentType type = ComponentType::Transform;
        std::vector<std::string> excluded;   // property names (reflection field names)
        YamlValue values;                    // the component's encode
        YamlValue unknown;                   // keys this version does not know, kept on save
    };

    namespace presets {

        constexpr const char* EXTENSION = ".preset";

        // the component's key ("light"), and back (also its C++ and display names); false for none
        std::string componentKey(ComponentType type);
        bool componentFromName(const std::string& name, ComponentType& out);
        // "Light"
        std::string componentLabel(ComponentType type);

        // the property names a preset may exclude: the component's fields, in Inspector order
        std::vector<std::string> propertyNames(ComponentType type);
        // false with `error` naming the unknown name and listing the properties
        bool checkProperties(ComponentType type, const std::vector<std::string>& names, std::string& error);

        bool parse(const std::string& text, Preset& out, std::string& error);
        std::string encode(const Preset& preset);
        // a project-relative or assets-relative path ("Presets/Sun.preset"); false with `error`
        bool read(Project* project, const std::string& path, Preset& out, std::string& error, std::string* projectRelative = nullptr);
        // `path` as the project names it: project-relative when it exists that way or under the
        // assets folder; "" when it does not end with .preset
        std::string projectRelativePath(Project* project, const std::string& path);

        // R6, R7: the component's values, GameObject references dropped; false with `error` (no
        // such component, a component presets cannot hold)
        bool fromComponent(Project* project, uint32_t sceneId, Entity entity, ComponentType type, const std::vector<std::string>& excluded,
                           Preset& out, std::string& error);

        // R8: writes the file as one undo step of the project history; false with `error`
        bool save(Project* project, const std::string& path, const Preset& preset, std::string& error, std::string* projectRelative = nullptr,
                  const std::string& stepName = std::string());

        // R9: the command applying `preset` to the GameObjects (one undo step), null with `error`:
        // a GameObject without that component names the preset's type
        Command* buildApply(Project* project, uint32_t sceneId, const std::vector<Entity>& entities, const Preset& preset,
                            const std::string& presetName, const std::vector<std::string>& extraExcluded, std::string& error);

        // ---- references to scene GameObjects, found through the reflection tables (an Entity or
        // EntityReference field, an array of them, inside structs and arrays of structs) and the
        // script properties of type EntityReference or a list of them (R7)

        // every GameObject a component of `entity` references now
        void forEachEntityReference(Scene* scene, Entity entity, ComponentType type, const std::function<void(Entity)>& visit);
        // a component encode without its GameObject references (a preset's values)
        void stripEntityReferences(ComponentType type, YAML::Node value);
        // `value` with `own`'s GameObject references where `own` has them (an apply keeps the target's)
        void keepEntityReferences(ComponentType type, YAML::Node value, const YAML::Node& own);

        // the properties of a component away from its defaults (what a creation set itself: a
        // default preset leaves them, as the type's own settings win)
        std::vector<std::string> changedFromDefault(Scene* scene, Entity entity, ComponentType type);

        // the presets of a component type in the project (project-relative, sorted)
        std::vector<std::string> list(Project* project, ComponentType type);
        // every preset of the project that reads, with its component type, sorted by path
        std::vector<std::pair<std::string, ComponentType>> listAll(Project* project);
        // Preset Manager rows as editor.preset_manager takes them
        mcp::Json rowsJson(Project* project, const std::vector<DefaultPreset>& rows);

        // ---- the Preset Manager (R10, R11)

        // case-insensitive glob over a name (* any run, ? one character)
        bool filterMatches(const std::string& filter, const std::string& name);
        // the first row of `type` whose filter matches the GameObject (`row` gets it); null when
        // none (a row whose preset is missing or of another type warns once in the Console and is
        // skipped)
        std::shared_ptr<const Preset> defaultFor(Project* project, Scene* scene, Entity entity, ComponentType type,
                                                 const DefaultPreset** row = nullptr);
        // R21: the rows as editor.preset_manager has them ([{component, preset, filter}]) and back;
        // false with `error` naming the bad row
        mcp::Json managerJson(Project* project);
        bool managerFromJson(Project* project, const mcp::Json& value, std::vector<DefaultPreset>& out, std::string& error);

        // project.yaml `presetManager`
        YAML::Node encodeManager(const std::vector<DefaultPreset>& rows);
        std::vector<DefaultPreset> decodeManager(const YAML::Node& node);
    }

}
