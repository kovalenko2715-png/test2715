// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "LightEffectChecks.h"

#include "lighting/LightEffects.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;

namespace {

    // 4 samples a step at the fastest stepped rate (120 Hz), 9 a cycle of a fluorescent tube's 50 Hz
    constexpr double LIGHT_EFFECT_SAMPLES_PER_SECOND = 480.0;
    // smaller moves of the multiplier are not a change of direction
    constexpr float LIGHT_EFFECT_EPSILON = 1e-4f;

    size_t lightEffectSampleCount(double seconds){
        return (size_t)std::ceil(seconds * LIGHT_EFFECT_SAMPLES_PER_SECOND) + 1;
    }

}

editor::LightEffectSample editor::sampleLightEffect(const LightComponent& light, Entity entity, double seconds){
    LightEffectSample sample;
    if (light.effect == LightEffect::NONE || !(seconds > 0.0))
        return sample;
    seconds = std::min(seconds, MAX_LIGHT_EFFECT_SAMPLE_SECONDS);
    const LightEffectParams params = LightEffects::paramsOf(light);
    const uint32_t seed = LightEffects::resolveSeed(light.effectSeed, entity);
    const size_t count = lightEffectSampleCount(seconds);

    double sum = 0.0;
    float previous = 0.0f;
    int direction = 0;
    int turns = 0;
    for (size_t i = 0; i < count; i++){
        const double time = std::min(seconds, (double)i / LIGHT_EFFECT_SAMPLES_PER_SECOND);
        const float value = LightEffects::evaluate(light.effect, params, seed, time);
        sum += value;
        if (i == 0){
            sample.min = sample.max = previous = value;
            continue;
        }
        sample.min = std::min(sample.min, value);
        sample.max = std::max(sample.max, value);
        // compared with the last value that moved, so a slow drift still counts once it adds up
        const float delta = value - previous;
        if (std::fabs(delta) > LIGHT_EFFECT_EPSILON){
            const int now = delta > 0.0f ? 1 : -1;
            if (direction != 0 && now != direction)
                turns++;
            direction = now;
            previous = value;
        }
    }
    sample.mean = (float)(sum / (double)count);
    sample.changesPerSecond = (float)(turns / seconds);
    return sample;
}
