// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The effect set and what each effect looks like are adapted from Dynamic Lighting by Henry de
// Jongh (https://github.com/Henry00IS/DynamicLighting, commit e2a51ad, MIT, Copyright (c)
// 2022-2024 Henry de Jongh; LICENSE.dynamiclighting.txt beside this file, NOTICE.md): its
// Scripts/Core/LightEffects/*.cs and DynamicLightManager.cs, rewritten as closed-form functions.

#ifndef LIGHTEFFECTS_H
#define LIGHTEFFECTS_H

// Light effects (docs/specs/S105-baked-dynamic-lighting.md R1-R6): an animated multiplier on a
// light's intensity. An effect is a pure function of the time and a seed, so it keeps no frame
// history, any time can be evaluated in any order, and every platform gives the same value to
// within 1e-4 (no libm sin, cos or pow: only +, -, *, / and floor).

#include "Export.h"
#include "ecs/Entity.h"
#include "ecs/ComponentFwd.h"
#include "lighting/LightingTypes.h"

#include <cstdint>

namespace jasperengine {

    class Scene;

    struct LightEffectParams {
        float speed = 1.0f;     // a multiplier on the effect's own rate; negative counts as 0
        float minimum = 0.25f;  // 0..1: the lowest multiplier
        float phase = 0.0f;     // an offset into the effect's cycle or noise (0..1 a cycle)
        float rate = 30.0f;     // 1..120 Hz: the steps a second of FLICKER, RANDOM and STROBE
    };

    namespace LightEffects {

        inline constexpr float MIN_RATE = 1.0f;
        inline constexpr float MAX_RATE = 120.0f;

        // The multiplier in [params.minimum, 1] at `seconds` (R3). Out-of-range parameters are
        // clamped: a negative or non-finite speed is 0, the minimum 0..1, the rate 1..120.
        JASPERENGINE_API float evaluate(LightEffect effect, const LightEffectParams& params, uint32_t seed, double seconds);

        // effectSeed, or one derived from the entity number when it is 0 (R1), so two copies of a
        // light do not move in step
        JASPERENGINE_API uint32_t resolveSeed(uint32_t effectSeed, Entity entity);

        // the light's effectSpeed, effectMinimum, effectPhase and effectRate
        JASPERENGINE_API LightEffectParams paramsOf(const LightComponent& light);

        // The effect step (R4, R5): sets LightComponent::effectValue of every light of the scene
        // at Scene::getLightEffectsTime(), and 1 on a light without an effect. It writes nothing
        // else: not the intensity, no shadow or change flag. Returns the lights it evaluated (0
        // when no light has an effect: then it reads no clock and evaluates nothing).
        JASPERENGINE_API int update(Scene& scene);

    }

}

#endif
