// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef LIGHTPATTERNS_H
#define LIGHTPATTERNS_H

// S105's light patterns on the CPU (docs/specs/S105-baked-dynamic-lighting.md R41-R44): the values a
// patterned light hands the shaders in its second per-light vector, and the reference of what
// includes/light_patterns.glsl draws with them (a factor in [0,1] on the light's radiance at a
// point). The two must stay in step: LightPatternsTest checks this side.

#include "Export.h"
#include "lighting/LightingTypes.h"
#include "math/Vector3.h"
#include "math/Vector4.h"

#include <cstdint>

namespace jasperengine {

    struct LightComponent;

    namespace LightPatterns {

        // the pattern's xyz of the light's second per-light vector at the light effects' time (w left
        // 0: the depth tiles' baked range)
        JASPERENGINE_API Vector4 shaderParams(const LightComponent& light, double seconds);

        // where the light is: its world position, forward (the direction it points) and up, its range
        struct Frame {
            Vector3 position;
            Vector3 forward = Vector3(0.0f, 0.0f, -1.0f);
            Vector3 up = Vector3(0.0f, 1.0f, 0.0f);
            float range = 10.0f;
        };

        // the factor in [0,1] at a world point (1 for NONE)
        JASPERENGINE_API float evaluate(LightPattern pattern, const Vector4& params, const Frame& frame, const Vector3& world);

        // the integer hash of a cell and a salt, in [0,1] (patternHash)
        JASPERENGINE_API float hash(int x, int y, int z, int salt);
    }

}

#endif
