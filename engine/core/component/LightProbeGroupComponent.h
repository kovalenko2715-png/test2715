// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef LIGHT_PROBE_GROUP_COMPONENT_H
#define LIGHT_PROBE_GROUP_COMPONENT_H

#include "Export.h"
#include "math/Vector3.h"

namespace jasperengine{

    // Unity's Light Probe Group, as a box (docs/specs/baked-probes-and-indirect.md R11): where the
    // scene's bake places light probes `spacing` metres apart, beside its automatic grid, so a room
    // or a corridor gets more of them. Centred on its GameObject, scaled by its world scale,
    // axis-aligned in world space. Bake data: nothing reads it at run time.
    struct JASPERENGINE_API LightProbeGroupComponent{
        Vector3 size = Vector3(10.0f, 4.0f, 10.0f);
        float spacing = 1.0f;   // 0.25..16
    };

}

#endif //LIGHT_PROBE_GROUP_COMPONENT_H
