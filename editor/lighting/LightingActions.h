// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// What the buttons of baked lighting's human UI do (docs/specs/S105-baked-dynamic-lighting.md R65-R67,
// R72), apart from their windows so a test runs them without one: the Light Inspector's status line,
// the Lighting window's settings, Fix and bake buttons, and the Mesh Inspector's Generate Lightmap
// UVs. Every edit is one undo step through the command the Inspector and MCP use: a scene setting
// through ScenePropertyCmd, a component field through PropertyCmd (the scene's history), a model's
// import settings through writeModelSections (the project's history). Main thread only.

#include "lighting/LightBakeEditor.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor {

    class Project;

    namespace lightingui {

        // R65: the Light Inspector's line under Mode for a Mixed light: "Baked", "Not baked", "Needs a
        // bake: moved 0.4 m since the bake", "No free shadow mask channel". Null: the check has not
        // seen the light yet (not baked)
        std::string lightStatusText(const LightBakeLightStatus* status);
        // R30's reasons in words, joined ("moved 0.4 m since the bake, its Range changed")
        std::string staleReasonText(uint32_t reasons, float movedBy);

        // R66's settings, in the Lighting window's order (the scene property names)
        struct BakeSettingRow {
            const char* property;   // "bake_texels_per_meter"
            const char* label;      // "Texels Per Meter"
            const char* help;
            bool isFloat;
            // docs/specs/baked-probes-and-indirect.md R47: a drag's range, a checkbox, the names of a
            // setting stored as an index ("Off\0Groups\0Auto\0"), and the section the row opens
            float minimum = 0.0f;
            float maximum = 0.0f;
            bool isBool = false;
            const char* names = nullptr;
            const char* section = nullptr;
        };
        const std::vector<BakeSettingRow>& bakeSettingRows();
        // The values bakedlighting::settingProblem allows for a setting that takes a list of them,
        // ascending; empty for one that takes a range (Texels Per Meter, Bounce Samples)
        std::vector<int> allowedSettingValues(const std::string& property);
        // The setting's value in the scene now
        double bakeSetting(const Project* project, uint32_t sceneId, const std::string& property);
        // One undo step of the scene setting; false with why when the value is not allowed (nothing
        // changes), or when the scene is gone. An unchanged value is no step and returns true
        bool setBakeSetting(Project* project, uint32_t sceneId, const std::string& property, double value, std::string* error = nullptr);

        // R66: the one-step fix of a finding, in words ("Turn off Contribute Baked Lighting"); "" when
        // it has none (a bake is Generate Lighting, not a fix; a fix touching more than one value is
        // the person's to make)
        std::string fixLabel(const Project* project, uint32_t sceneId, const LightBakeFinding& finding);
        // Runs it as one undo step; false with why
        bool applyFix(Project* project, uint32_t sceneId, const LightBakeFinding& finding, std::string* error = nullptr);

        // R67: the model (assets-relative) a mesh's lightmap UV set comes from, "" for a mesh type
        // that cannot have one (a primitive, a sprite, a terrain...)
        std::string lightmapUvModel(const Project* project, uint32_t sceneId, Entity mesh);
        // Turns on Generate Lightmap UVs of the model, one step of the project's history (its cook
        // follows from the write)
        bool generateLightmapUvs(Project* project, const std::string& model, std::string* error = nullptr);

        // Generate Lighting (a dirty final bake), Bake Preview, Bake Everything, Clear Baked Data, and
        // the Light Inspector's Bake. False when refused: the bake job logs why and keeps it as the
        // scene's last result
        bool startBake(Project* project, uint32_t sceneId, LightBakeRunMode mode, LightBakeQuality quality = LightBakeQuality::FINAL);
        // docs/specs/baked-probes-and-indirect.md R31, R50: Bake Reflection Probes, the probes alone
        // (a whole bake when the scene has none yet)
        bool startReflectionBake(Project* project, uint32_t sceneId);
        // "Direct light", "Bounce light"... of a bake's phase
        const char* bakePhaseLabel(LightBakePhase phase);

    }

}
