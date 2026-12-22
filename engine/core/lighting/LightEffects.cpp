// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The effect set and what each effect looks like are adapted from Dynamic Lighting by Henry de
// Jongh (https://github.com/Henry00IS/DynamicLighting, commit e2a51ad, MIT, Copyright (c)
// 2022-2024 Henry de Jongh; LICENSE.dynamiclighting.txt beside this file, NOTICE.md): its
// Scripts/Core/LightEffects/*.cs and DynamicLightManager.cs. Upstream moves a cached intensity
// towards a target each frame and draws from Unity's global random generator; here every effect
// is a closed-form function of the time and a seed, with engine/core/noise's hash for the random
// parts.

#include "lighting/LightEffects.h"

#include "Scene.h"
#include "component/LightComponent.h"
#include "noise/NoiseCompat.h"
#include "profiler/Profile.h"

#include <cmath>

using namespace jasperengine;

namespace {

    constexpr float lightEffectHalfPi = 1.57079632679490f;
    constexpr float lightEffectPi = 3.14159265358979f;
    constexpr float lightEffectTwoPi = 6.28318530717959f;

    // seconds of noise a phase of 1 moves a noise effect by
    constexpr double lightEffectPhaseSpan = 97.0;

    // the hash's second coordinate: one stream per random choice
    enum class LightEffectStream : int {
        FLICKER_DARK = 1,
        FLICKER_LEVEL,
        RANDOM_LEVEL,
        CANDLE_BASE,
        CANDLE_DETAIL,
        CANDLE_DIP,
        CANDLE_GUST,
        FIRE_BASE,
        FIRE_CHAOS,
        FIRE_BURST,
        GENERATOR_FAST,
        GENERATOR_SLOW,
        LIGHTNING_FLASH,
        LIGHTNING_START,
        LIGHTNING_PEAK,
        FLUORESCENT_STATE,
        CLOUDY,                 // + the octave
        OVERCAST = CLOUDY + 4   // + the octave
    };

    float lightEffectClamp01(float v){
        return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    }

    float lightEffectSmoothstep(float edge0, float edge1, float x){
        const float t = lightEffectClamp01((x - edge0) / (edge1 - edge0));
        return t * t * (3.0f - 2.0f * t);
    }

    // sin(2 pi turns) from +, -, *, / and floor, which IEEE 754 defines exactly: whole turns go in
    // double, so a large time keeps its fraction, then a Taylor polynomial on [-pi/2, pi/2]
    float lightEffectSinTurns(double turns){
        float x = (float)(turns - std::floor(turns + 0.5)) * lightEffectTwoPi;
        if (x > lightEffectHalfPi)
            x = lightEffectPi - x;
        else if (x < -lightEffectHalfPi)
            x = -lightEffectPi - x;
        const float x2 = x * x;
        float p = -1.0f / 39916800.0f;
        p = p * x2 + 1.0f / 362880.0f;
        p = p * x2 - 1.0f / 5040.0f;
        p = p * x2 + 1.0f / 120.0f;
        p = p * x2 - 1.0f / 6.0f;
        p = p * x2 + 1.0f;
        const float s = p * x;
        return s < -1.0f ? -1.0f : (s > 1.0f ? 1.0f : s);
    }

    // a step's or cell's index as the hash's integer (whole steps wrap after 2^32)
    int lightEffectCell(double index){
        return (int)(uint32_t)(int64_t)index;
    }

    // one value in [0, 1] for each integer step of a stream
    float lightEffectRandom(double index, int stream, uint32_t seed){
        return noise::compat::hash01(lightEffectCell(index), stream, seed);
    }

    // 1D value noise in [0, 1] with a quintic fade (smooth in value and slope)
    float lightEffectNoise(double x, int stream, uint32_t seed){
        const double cell = std::floor(x);
        const float f = (float)(x - cell);
        const float a = lightEffectRandom(cell, stream, seed);
        const float b = lightEffectRandom(cell + 1.0, stream, seed);
        const float t = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
        return a + (b - a) * t;
    }

    // x in [0, 1] mapped onto [minimum, 1]
    float lightEffectLevel(float minimum, float x){
        return minimum + (1.0f - minimum) * lightEffectClamp01(x);
    }

    // a value in [0, period)
    double lightEffectWrap(double t, double period){
        return t - period * std::floor(t / period);
    }

    // FLUORESCENT_STARTER and FLUORESCENT_RANDOM's ignition: a low flicker at 25 Hz on the
    // pre-heat ballast (upstream's sin(t * pi * 50))
    float lightEffectIgnition(float minimum, double seconds){
        return lightEffectLevel(minimum, 0.25f + 0.125f * lightEffectSinTurns(seconds * 25.0));
    }

    float lightEffectCandle(const LightEffectParams& p, uint32_t seed, double seconds){
        const double t = seconds * p.speed + p.phase * lightEffectPhaseSpan;
        // a slow baseline with faster detail, occasional sharp dips, and rare gusts that push it
        // down to the minimum
        const float base = 0.7f * lightEffectNoise(t * 0.5, (int)LightEffectStream::CANDLE_BASE, seed) +
                           0.3f * lightEffectNoise(t * 3.0, (int)LightEffectStream::CANDLE_DETAIL, seed);
        const float dip = lightEffectNoise(t * 2.0, (int)LightEffectStream::CANDLE_DIP, seed);
        float x = base - (dip > 0.8f ? (dip - 0.8f) * 2.0f : 0.0f);
        x *= 1.0f - lightEffectSmoothstep(0.8f, 0.9f, lightEffectNoise(t * 5.0, (int)LightEffectStream::CANDLE_GUST, seed));
        return lightEffectLevel(p.minimum, x);
    }

    float lightEffectFire(const LightEffectParams& p, uint32_t seed, double seconds){
        const double t = seconds * p.speed + p.phase * lightEffectPhaseSpan;
        // a baseline and a faster chaotic layer, with bursts of a leaping flame up to full
        float x = 0.6f * lightEffectNoise(t * 0.5, (int)LightEffectStream::FIRE_BASE, seed) + 0.4f * lightEffectNoise(t * 3.0, (int)LightEffectStream::FIRE_CHAOS, seed);
        const float burst = lightEffectSmoothstep(0.75f, 0.85f, lightEffectNoise(t * 5.0, (int)LightEffectStream::FIRE_BURST, seed));
        x += (1.0f - x) * burst;
        return lightEffectLevel(p.minimum, x);
    }

    float lightEffectGenerator(const LightEffectParams& p, uint32_t seed, double seconds){
        const double t = seconds * p.speed + p.phase * lightEffectPhaseSpan;
        // full, dipping smoothly when the noise falls under 0.4 (a faulty voltage regulator)
        const float n = 0.8f * lightEffectNoise(t, (int)LightEffectStream::GENERATOR_FAST, seed) + 0.2f * lightEffectNoise(t * 0.1, (int)LightEffectStream::GENERATOR_SLOW, seed);
        const float dip = std::fmin(std::fmax(-1.0f + n * 2.5f, -1.0f), 0.0f);
        return 1.0f + dip * (1.0f - p.minimum);
    }

    float lightEffectLightning(const LightEffectParams& p, uint32_t seed, double seconds){
        // windows of 1.5 s, about a third of which hold one flash: a sharp rise, a 20 Hz flicker
        // and a decay over 0.7 s
        constexpr double window = 1.5;
        constexpr double flash = 0.7;
        const double t = seconds * p.speed;
        const double index = std::floor(t / window);
        if (lightEffectRandom(index, (int)LightEffectStream::LIGHTNING_FLASH, seed) >= 0.35f)
            return p.minimum;
        const double start = index * window + lightEffectRandom(index, (int)LightEffectStream::LIGHTNING_START, seed) * (window - flash);
        const float u = (float)((t - start) / flash);
        if (u < 0.0f || u >= 1.0f)
            return p.minimum;
        const float decay = (1.0f - u) * (1.0f - u) * (1.0f - u);
        const float flicker = 0.4f + 0.3f * (1.0f + lightEffectSinTurns(t * 20.0));
        const float peak = 0.6f + 0.4f * lightEffectRandom(index, (int)LightEffectStream::LIGHTNING_PEAK, seed);
        return lightEffectLevel(p.minimum, peak * decay * flicker);
    }

    float lightEffectPulsar(const LightEffectParams& p, double seconds){
        // dim, with a sharp burst at the top of each cycle
        const float s = std::fmax(lightEffectSinTurns(seconds * p.speed + p.phase), 0.0f);
        const float s2 = s * s;
        return lightEffectLevel(p.minimum, s2 * s2 * s);
    }

    float lightEffectFluorescentStarter(const LightEffectParams& p, double seconds){
        // a 3.3 s cycle: ignition flicker, steady, a sudden fade at 3 s
        const double cycle = lightEffectWrap(seconds * p.speed + p.phase * 3.3, 3.3);
        if (cycle < 0.5)
            return lightEffectIgnition(p.minimum, cycle);
        if (cycle < 3.0)
            return 1.0f;
        return lightEffectLevel(p.minimum, 1.0f - (float)((cycle - 3.0) * 20.0));
    }

    float lightEffectFluorescentClicker(const LightEffectParams& p, double seconds){
        // a 6 s cycle: a faint flicker, the glow starter's flashes, steady, a sudden fade
        const double cycle = lightEffectWrap(seconds * p.speed + p.phase * 6.0, 6.0);
        if (cycle < 0.3)
            return lightEffectLevel(p.minimum, 0.1f + 0.05f * lightEffectSinTurns(cycle * 10.0));
        if (cycle < 1.5)
            return lightEffectWrap(cycle, 0.2) < 0.05 ? 1.0f : p.minimum;
        if (cycle < 4.5)
            return 1.0f;
        return lightEffectLevel(p.minimum, 1.0f - (float)((cycle - 4.5) / 0.0625));
    }

    // FLUORESCENT_RANDOM's state for a quarter second: 0 failing, 1 igniting, 2 steady; equal
    // neighbours join into longer runs
    int lightEffectTubeState(double cell, uint32_t seed){
        const int state = (int)(lightEffectRandom(cell, (int)LightEffectStream::FLUORESCENT_STATE, seed) * 3.0f);
        return state > 2 ? 2 : state;
    }

    float lightEffectFluorescentRandom(const LightEffectParams& p, uint32_t seed, double seconds){
        // Upstream eases into the failing and steady levels from the last frame's value. Both
        // eases end within a cell (at most (1 - minimum) / 10 s and 1 / 20 s), so a cell starts
        // from where the one before settled, and the ease is a closed form.
        constexpr double cellLength = 0.25;
        const double t = seconds * p.speed;
        const double cell = std::floor(t / cellLength);
        const float into = (float)(t - cell * cellLength);
        const int state = lightEffectTubeState(cell, seed);
        if (state == 1)
            return lightEffectIgnition(p.minimum, t);
        const int before = lightEffectTubeState(cell - 1.0, seed);
        const float from = before == 0 ? p.minimum : (before == 2 ? 1.0f : lightEffectIgnition(p.minimum, cell * cellLength));
        if (state == 0)
            return std::fmax(p.minimum, from - 10.0f * into);
        return std::fmin(1.0f, from + 20.0f * into);
    }

    float lightEffectCloudy(const LightEffectParams& p, uint32_t seed, double seconds){
        // two octaves of slow noise, only their high part kept: long sunny stretches, sparse dips
        const double t = seconds * p.speed + p.phase * lightEffectPhaseSpan;
        float sum = 0.0f;
        float amplitude = 1.0f;
        double frequency = 1.0;
        for (int octave = 0; octave < 2; octave++){
            const float n = lightEffectNoise(t * frequency * 0.05, (int)LightEffectStream::CLOUDY + octave, seed);
            sum += lightEffectClamp01((n - 0.65f) * 4.0f) * amplitude;
            frequency *= 2.0;
            amplitude *= 0.5f;
        }
        const float sunny = 1.0f - sum / 1.5f;
        return lightEffectLevel(p.minimum, sunny * sunny * (3.0f - 2.0f * sunny));
    }

    float lightEffectOvercast(const LightEffectParams& p, uint32_t seed, double seconds){
        // three octaves of slow noise (layers of cloud), stretched towards both ends
        const double t = seconds * p.speed + p.phase * lightEffectPhaseSpan;
        float sum = 0.0f;
        float amplitude = 1.0f;
        double frequency = 1.0;
        for (int octave = 0; octave < 3; octave++){
            sum += lightEffectNoise(t * frequency * 0.1, (int)LightEffectStream::OVERCAST + octave, seed) * amplitude;
            frequency *= 2.0;
            amplitude *= 0.5f;
        }
        const float raw = sum / 1.75f;
        return lightEffectLevel(p.minimum, raw * raw * (3.0f - 2.0f * raw));
    }

    LightEffectParams lightEffectSanitized(const LightEffectParams& params){
        LightEffectParams p = params;
        p.speed = (std::isfinite(p.speed) && p.speed > 0.0f) ? p.speed : 0.0f;
        p.minimum = (p.minimum >= 0.0f) ? (p.minimum > 1.0f ? 1.0f : p.minimum) : 0.0f;
        p.phase = std::isfinite(p.phase) ? p.phase : 0.0f;
        p.rate = std::isfinite(p.rate) ? std::fmin(std::fmax(p.rate, LightEffects::MIN_RATE), LightEffects::MAX_RATE) : 30.0f;
        return p;
    }

}

float LightEffects::evaluate(LightEffect effect, const LightEffectParams& params, uint32_t seed, double seconds){
    const LightEffectParams p = lightEffectSanitized(params);
    if (!std::isfinite(seconds))
        seconds = 0.0;

    float value = 1.0f;
    switch (effect){
        case LightEffect::NONE:
            return 1.0f;
        case LightEffect::PULSE:
            value = lightEffectLevel(p.minimum, 0.5f + 0.5f * lightEffectSinTurns(seconds * p.speed + p.phase));
            break;
        case LightEffect::FLICKER: {
            const double step = std::floor(seconds * p.rate);
            const bool dark = lightEffectRandom(step, (int)LightEffectStream::FLICKER_DARK, seed) < 0.5f;
            value = dark ? p.minimum : lightEffectLevel(p.minimum, lightEffectRandom(step, (int)LightEffectStream::FLICKER_LEVEL, seed));
            break;
        }
        case LightEffect::RANDOM:
            value = lightEffectLevel(p.minimum, lightEffectRandom(std::floor(seconds * p.rate), (int)LightEffectStream::RANDOM_LEVEL, seed));
            break;
        case LightEffect::STROBE: {
            // a cycle is two steps, on then off
            const double step = std::floor(seconds * p.rate + 2.0 * p.phase);
            value = lightEffectWrap(step, 2.0) < 0.5 ? 1.0f : p.minimum;
            break;
        }
        case LightEffect::CANDLE:
            value = lightEffectCandle(p, seed, seconds);
            break;
        case LightEffect::FIRE:
            value = lightEffectFire(p, seed, seconds);
            break;
        case LightEffect::GENERATOR:
            value = lightEffectGenerator(p, seed, seconds);
            break;
        case LightEffect::LIGHTNING:
            value = lightEffectLightning(p, seed, seconds);
            break;
        case LightEffect::PULSAR:
            value = lightEffectPulsar(p, seconds);
            break;
        case LightEffect::FLUORESCENT_STARTER:
            value = lightEffectFluorescentStarter(p, seconds);
            break;
        case LightEffect::FLUORESCENT_CLICKER:
            value = lightEffectFluorescentClicker(p, seconds);
            break;
        case LightEffect::FLUORESCENT_RANDOM:
            value = lightEffectFluorescentRandom(p, seed, seconds);
            break;
        case LightEffect::CLOUDY:
            value = lightEffectCloudy(p, seed, seconds);
            break;
        case LightEffect::OVERCAST:
            value = lightEffectOvercast(p, seed, seconds);
            break;
    }
    return value < p.minimum ? p.minimum : (value > 1.0f ? 1.0f : value);
}

uint32_t LightEffects::resolveSeed(uint32_t effectSeed, Entity entity){
    if (effectSeed != 0)
        return effectSeed;
    // a 32-bit mix of the entity number, so neighbouring entities get unrelated streams
    uint32_t h = (uint32_t)entity + 0x9E3779B9u;
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    h ^= h >> 16;
    return h;
}

LightEffectParams LightEffects::paramsOf(const LightComponent& light){
    LightEffectParams params;
    params.speed = light.effectSpeed;
    params.minimum = light.effectMinimum;
    params.phase = light.effectPhase;
    params.rate = light.effectRate;
    return params;
}

int LightEffects::update(Scene& scene){
    // R61's budget is per frame for 256 lights (tools/performance/baked_lighting_bench.py)
    JE_PROFILE_SCOPE("Lighting.Effects");
    auto* lights = scene.getComponentArray<LightComponent>();
    if (!lights)
        return 0;
    int evaluated = 0;
    double seconds = 0.0;
    for (size_t i = 0; i < lights->size(); i++){
        LightComponent& light = lights->getComponentFromIndex(i);
        if (light.effect == LightEffect::NONE){
            // an effect turned off leaves the light as authored
            if (light.effectValue != 1.0f)
                light.effectValue = 1.0f;
            continue;
        }
        if (evaluated == 0)
            seconds = scene.getLightEffectsTime();
        light.effectValue = evaluate(light.effect, paramsOf(light), resolveSeed(light.effectSeed, lights->getEntity(i)), seconds);
        evaluated++;
    }
    return evaluated;
}
