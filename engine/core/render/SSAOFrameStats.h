// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef SSAO_FRAME_STATS_H
#define SSAO_FRAME_STATS_H

#include "ecs/Entity.h"

#include <cstdint>

namespace jasperengine {

    // One view's last main camera pass. Counts describe submitted full-screen draws
    // and Lit receivers. Names are static strings, so a snapshot survives a view swap.
    struct SSAOFrameStats {
        bool valid = false;
        bool enabled = false;
        bool active = false;
        bool bypassed = false;
        bool bentNormals = false;
        bool temporal = false;
        bool historyValid = false;
        bool halfResolution = false;
        bool depthPyramid = false;
        bool cavityValleys = false;
        uint64_t frame = 0;
        Entity camera = NULL_ENTITY;
        uint32_t width = 0, height = 0;
        uint32_t outputWidth = 0, outputHeight = 0;
        uint32_t samples = 0, draws = 0, receivers = 0;
        const char* requested = "classic";
        const char* effective = "off";
        const char* quality = "";
        const char* requestedQuality = "";
        const char* normalSource = "";
        const char* rawPass = "";
        const char* finalPass = "";
        const char* reason = "unavailable";
    };

}

#endif // SSAO_FRAME_STATS_H
