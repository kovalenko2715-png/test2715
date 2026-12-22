// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef AUDIO_REVERB_ZONE_COMPONENT_H
#define AUDIO_REVERB_ZONE_COMPONENT_H

#include "Export.h"

#include <string>

namespace jasperengine{

    // Unity's Audio Reverb Zone (docs/specs/S104-audio-listener-occlusion-reverb.md R3): a sphere
    // round its GameObject that sets the Reverb effect of a mixer group by where the listener is,
    // fully within minDistance, not at all past maxDistance. The strongest zone wins.
    struct JASPERENGINE_API AudioReverbZoneComponent{
        bool enabled = true;
        // world units from the GameObject's position
        float minDistance = 10.0f;
        float maxDistance = 15.0f;
        // the mixer group by name ("" = Master) whose first Reverb effect the zone drives
        std::string outputGroup;
        // the Reverb's values at full weight (wet scales with the weight)
        float wet = 0.5f;
        float roomSize = 0.7f;
        float damp = 0.5f;
        float width = 1.0f;
    };

}

#endif //AUDIO_REVERB_ZONE_COMPONENT_H
