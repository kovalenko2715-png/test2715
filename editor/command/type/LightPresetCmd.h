// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "command/Command.h"
#include "ecs/Entity.h"
#include "lighting/LightPresets.h"
#include "math/Vector3.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor {

    class Project;
    class CreateEntityCmd;
    struct SceneProject;

    // Where a light a preset creates goes (docs/specs/S105-baked-dynamic-lighting.md R71), in world space
    struct LightPresetPlacement {
        Vector3 position = Vector3::ZERO;
        // the normal of the surface it stands off (facing the view), else the world's up
        Vector3 normal = Vector3::UNIT_Y;
        bool onSurface = false;
    };

    // Light presets as undoable edits (S105 R9, R71, R76): applied to a light, one step of property
    // edits of the fields the preset lists; creating, one Create step whose redo brings the light
    // back with them. GameObject > Light > Presets and MCP apply_light_preset use it.
    class LightPresetCmd {
    public:
        // The last spec milestone whose fields draw (R9: a preset whose milestone has not landed is
        // not listed): 3, the effects and the patterns
        static constexpr int LANDED_MILESTONE = 3;

        // The presets the menus and the tool offer, in menu order
        static std::vector<const LightPreset*> listed();
        // nullptr when the id is unknown or its preset is not listed
        static const LightPreset* findListed(const std::string& id);
        // "Unknown light preset "x": the presets are candle, fire, ..." over listed()
        static std::string unknownIdError(const std::string& id);

        // R71: 0.25 m off the surface under the Scene view's centre, else 10 m ahead of its camera
        // (the world's origin when the scene has no Scene view camera)
        static LightPresetPlacement placeAtSceneView(SceneProject* scene);

        // The preset's light at `placement` under `parent` (NULL_ENTITY: the scene root), named after
        // the preset, a Point light with the preset's range, intensity and cone; not executed
        static CreateEntityCmd* create(Project* project, uint32_t sceneId, const LightPreset& preset, Entity parent,
                                       const LightPresetPlacement& placement, bool addToPrefab = false);

        // The preset's fields on the GameObject's Light as one step, "Apply Light Preset (Lamp)"; not
        // executed. Null with `error` when it has no Light or the preset cannot apply to it (Discoball
        // on a Spot light), null with `error` empty when every listed field already holds its value.
        static Command* apply(Project* project, uint32_t sceneId, Entity entity, const LightPreset& preset, std::string& error);
    };

}
