// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef AMBIENCE_ZONE_COMPONENT_H
#define AMBIENCE_ZONE_COMPONENT_H

#include "Export.h"
#include "asset/AssetRef.h"
#include "math/Vector3.h"

#include <string>
#include <vector>

namespace jasperengine{

    enum class AmbienceZoneShape{
        SPHERE,
        BOX
    };

    // A place with a background of its own (docs/specs/ambience-zones.md R7): while the listener is in
    // it and no zone of a higher priority (or, on a tie, a nearer one) holds it, its Sound Events play
    // (looping beds, scattered events) and the mixer moves to its snapshot, crossfaded over fadeTime.
    // The shape is centred on the GameObject: a sphere of radius x the largest world scale, or a box
    // of size x the world scale, turned with it. A 2D scene (an orthographic listener) tests in XY.
    struct JASPERENGINE_API AmbienceZoneComponent{
        bool enabled = true;
        AmbienceZoneShape shape = AmbienceZoneShape::SPHERE;
        float radius = 10.0f;
        Vector3 size = Vector3(20.0f, 10.0f, 20.0f);
        // the zone that holds the listener with the highest priority wins
        int priority = 0;
        // it counts only while a ray from the listener to its centre is clear
        bool requireLineOfSight = false;
        // Sound Events (.soundevent, assets-relative, found by GUID first)
        std::vector<AssetRef> events;
        // a mixer snapshot reached while it is active; "" none
        std::string snapshot;
        // seconds of game time of the crossfade into it, and out of it into no zone
        float fadeTime = 2.0f;
    };

}

#endif //AMBIENCE_ZONE_COMPONENT_H
