// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFXQASETTINGS_H
#define VFXQASETTINGS_H

#include <vector>

namespace jasperengine::editor::vfxedit {

    // Project Settings > Graphics > Visual Effect Checks: the thresholds of preview_vfx's checks, the
    // Visual Effect Designer's and the Inspector's Checks and check --vfx (docs/specs/VFX-visual-effects.md
    // R96). They are project settings, never tool parameters, so a check cannot be passed by asking for a
    // looser one; a result lists every threshold that differs from its default.
    struct VfxQaSettings {
        // peak overdraw layers that warn per platform; twice as many fail
        float overdrawMobile = 8.0f;
        float overdrawWeb = 12.0f;
        float overdrawDesktop = 20.0f;
        // draws one instance may add to a frame at its busiest that warn; twice as many fail
        int drawCallsMobile = 12;
        int drawCallsWeb = 16;
        int drawCallsDesktop = 32;
        // estimated CPU milliseconds a frame (evaluation and draw preparation) one instance may take
        float cpuMsMobile = 0.25f;
        float cpuMsWeb = 0.5f;
        float cpuMsDesktop = 1.0f;
        // % of the covered pixels at display white that warns
        float blownOutPercent = 25.0f;
        // a frame whose effect covers less than this % of the view counts as blank
        float invisiblePercent = 0.05f;
        // the change of covered % across a loop's wrap that warns
        float loopSeamPercent = 10.0f;
        // flashes (Screen flashes and Impact Frames) in any one second that warn
        float flashRate = 3.0f;
        // a Screen layer's shake amplitude (world units) that warns
        float shakeAmplitude = 0.5f;
        // a Baked sheet's cook size (MiB) that warns per platform; twice as much fails
        float bakeMibMobile = 8.0f;
        float bakeMibWeb = 8.0f;
        float bakeMibDesktop = 32.0f;
        int fixRounds = 2;

        bool operator==(const VfxQaSettings& other) const;
        bool operator!=(const VfxQaSettings& other) const { return !(*this == other); }
    };

    // One threshold: the settings registry, project.yaml, the Project Settings rows and a check's audit all
    // walk this table
    struct VfxQaField {
        const char* key;      // vfx.qa.<name>, the MCP key
        const char* yaml;     // its key under project.yaml's vfxQa
        const char* label;
        const char* help;
        float VfxQaSettings::*real;   // one of these two
        int VfxQaSettings::*whole;
        double minimum;
        double maximum;
    };

    const std::vector<VfxQaField>& vfxQaFields();

}

#endif //VFXQASETTINGS_H
