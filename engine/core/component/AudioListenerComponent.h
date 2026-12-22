// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef AUDIO_LISTENER_COMPONENT_H
#define AUDIO_LISTENER_COMPONENT_H

#include "Export.h"

namespace jasperengine{

    // Unity's Audio Listener (docs/specs/S104-audio-listener-occlusion-reverb.md R1): every 3D voice
    // is heard from its GameObject (its Transform's world position, facing -Z with +Y up) instead of
    // the main camera. The main scene's first enabled one on an active GameObject hears, else the
    // persistent scene's; without one the camera does.
    struct JASPERENGINE_API AudioListenerComponent{
        bool enabled = true;
    };

}

#endif //AUDIO_LISTENER_COMPONENT_H
