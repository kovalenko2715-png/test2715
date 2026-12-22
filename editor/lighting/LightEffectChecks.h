// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// A light effect checked in numbers without Play (docs/specs/S105-baked-dynamic-lighting.md R75's
// sample_effect): effects are closed-form (LightEffects::evaluate), so the editor samples the
// multiplier Play would give over any span from time 0. (R52's effect_flash_rate is one of
// LightBakeFindings' codes.)

#include "component/LightComponent.h"
#include "ecs/Entity.h"

namespace jasperengine::editor {

    // the longest span sampleLightEffect takes, in seconds
    inline constexpr double MAX_LIGHT_EFFECT_SAMPLE_SECONDS = 60.0;

    struct LightEffectSample {
        float min = 1.0f;
        float max = 1.0f;
        float mean = 1.0f;
        // the times a second the multiplier turns from rising to falling or back (a held level is
        // one value, however long it holds)
        float changesPerSecond = 0.0f;
    };

    // The light's effect multiplier over [0, seconds] (clamped to 0..MAX_LIGHT_EFFECT_SAMPLE_SECONDS),
    // sampled finer than the fastest step any effect takes. Without an effect: 1 throughout.
    LightEffectSample sampleLightEffect(const LightComponent& light, Entity entity, double seconds);

}
