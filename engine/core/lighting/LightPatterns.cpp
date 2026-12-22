// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The pattern math is ported from Dynamic Lighting by Henry de Jongh
// (https://github.com/Henry00IS/DynamicLighting, commit e2a51ad, MIT, Copyright (c) 2022-2024 Henry
// de Jongh; LICENSE.dynamiclighting.txt beside this file, NOTICE.md): Shaders/DynamicLighting.cginc's
// wave, interference, rotor, shock, disco, discoball and shimmer functions and the values
// DynamicLightManager.cs hands them. The block hash, the shimmer's blend and the beams' snapping are
// written here from the math. The shader side is engine/shaderlib/includes/light_patterns.glsl.

#include "lighting/LightPatterns.h"

#include "component/LightComponent.h"

#include <algorithm>
#include <cmath>

using namespace jasperengine;

namespace {

    constexpr float PATTERN_PI = 3.14159265358979f;

    float patternClamp01(float v){
        return std::min(std::max(v, 0.0f), 1.0f);
    }

    float patternAtan(float y, float x){
        return (std::fabs(x) + std::fabs(y) < 1e-8f) ? 0.0f : std::atan2(y, x);
    }

    Vector3 patternFrame(const LightPatterns::Frame& frame, const Vector3& v){
        const Vector3 forward = frame.forward.normalized();
        const Vector3 right = forward.crossProduct(frame.up);
        return Vector3(v.dotProduct(right), v.dotProduct(frame.up), v.dotProduct(forward));
    }

    float patternWaterBlock(int x, int y, int z, float time, float depth){
        return 1.0f - std::fabs(std::sin(LightPatterns::hash(x, y, z, 0) * 3.0f * time + time / 20.0f)) * depth;
    }

    float patternFract(float v){
        return v - std::floor(v);
    }

    float patternMix(float a, float b, float t){
        return a + (b - a) * t;
    }

}

float LightPatterns::hash(int x, int y, int z, int salt){
    uint32_t h = static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(y) * 19349663u ^
                 static_cast<uint32_t>(z) * 83492791u ^ static_cast<uint32_t>(salt) * 2654435761u;
    h ^= h >> 16;
    h *= 2246822519u;
    h ^= h >> 13;
    h *= 3266489917u;
    h ^= h >> 16;
    return static_cast<float>(h & 16777215u) * (1.0f / 16777215.0f);
}

Vector4 LightPatterns::shaderParams(const LightComponent& light, double seconds){
    const float t = static_cast<float>(seconds);
    const float wave = light.patternPhase + t * light.patternSpeed;
    const float tau = 2.0f * PATTERN_PI;
    switch (light.pattern){
        case LightPattern::WAVE:          return Vector4(wave, light.patternFrequency * tau, 0.0f, 0.0f);
        case LightPattern::INTERFERENCE:  return Vector4(wave * tau, light.patternFrequency * PATTERN_PI, 0.0f, 0.0f);
        case LightPattern::ROTOR:         return Vector4(wave * tau, std::round(light.patternFrequency), light.rotorCenter, 0.0f);
        case LightPattern::SHOCK:         return Vector4(wave, light.patternFrequency, 0.0f, 0.0f);
        case LightPattern::DISCO:
            return Vector4(wave * tau, std::round(light.patternFrequency), (light.patternPhase + t * light.discoVerticalSpeed) * tau, 0.0f);
        case LightPattern::DISCOBALL:     return Vector4(0.0f, light.outerConeCos, light.innerConeCos, 0.0f);
        case LightPattern::WATER_SHIMMER:
        case LightPattern::FIRE_SHIMMER:  return Vector4(wave, light.shimmerScale, light.shimmerMinimum, 0.0f);
        case LightPattern::NONE:          break;
    }
    return Vector4(0.0f, 0.0f, 0.0f, 0.0f);
}

float LightPatterns::evaluate(LightPattern pattern, const Vector4& p, const Frame& frame, const Vector3& world){
    const Vector3 lightMinusWorld = frame.position - world;
    float factor = 1.0f;
    switch (pattern){
        case LightPattern::NONE:
            break;
        case LightPattern::WAVE:
            factor = 0.7f + 0.3f * std::sin((lightMinusWorld.length() - p.x) * p.y);
            break;
        case LightPattern::INTERFERENCE: {
            const Vector3 w = patternFrame(frame, lightMinusWorld);
            const float angle = patternAtan(std::sqrt(w.x * w.x + w.z * w.z), w.y) * p.y;
            factor = 0.5f + 0.5f * std::cos(angle - p.x);
            break;
        }
        case LightPattern::ROTOR: {
            const Vector3 w = patternFrame(frame, lightMinusWorld);
            float scale = 0.5f + 0.5f * std::cos(p.y * patternAtan(w.x, w.z) + p.x);
            const float center = std::max(frame.range * frame.range, 1e-4f) * std::fabs(p.z);
            const float distanceSquared = w.x * w.x + w.z * w.z;
            if (center > 0.0f){
                if (p.z < 0.0f){
                    if (distanceSquared < center)
                        scale *= std::pow(distanceSquared / center, PATTERN_PI);
                }else{
                    const float t = distanceSquared / center;
                    if (t < 1.0f)
                        scale = 1.0f - t + scale * t;
                }
            }
            factor = std::pow(std::max(scale, 0.0f), PATTERN_PI * 0.5f);
            break;
        }
        case LightPattern::SHOCK: {
            const float d = p.y * lightMinusWorld.length();
            factor = (0.9f + 0.1f * std::sin((d * 2.0f - p.x) * PATTERN_PI * 2.0f)) *
                     (0.9f + 0.1f * std::cos((d + p.x) * PATTERN_PI * 2.0f)) *
                     (0.9f + 0.1f * std::sin((d * 0.5f - p.x) * PATTERN_PI * 2.0f));
            break;
        }
        case LightPattern::DISCO: {
            const Vector3 w = patternFrame(frame, lightMinusWorld);
            const float horizontal = p.y * patternAtan(w.x, w.z);
            const float vertical = p.y * patternAtan(std::sqrt(w.x * w.x + w.z * w.z), w.y);
            const float a = 0.5f + 0.5f * std::cos(horizontal + p.x);
            const float b = 0.5f + 0.5f * std::cos(vertical - p.z);
            float scale = a + b - a * b;
            const float d = 0.5f * (w.x * w.x + w.z * w.z);
            if (d < 1.0f)
                scale *= d;
            factor = 1.0f - scale;
            break;
        }
        case LightPattern::DISCOBALL: {
            const Vector3 w = patternFrame(frame, world - frame.position);
            const float length = std::max(w.length(), 1e-6f);
            const Vector3 direction = w / length;
            const float largest = std::max(std::fabs(direction.x), std::max(std::fabs(direction.y), std::fabs(direction.z)));
            const Vector3 scaled = direction / std::max(largest, 1e-6f);
            auto snap = [](float v){ return std::fabs(v) < 0.41421356f ? 0.0f : (v > 0.0f ? 1.0f : -1.0f); };
            const Vector3 beam = Vector3(snap(scaled.x), snap(scaled.y), snap(scaled.z)).normalized();
            const float theta = beam.dotProduct(direction);
            factor = patternClamp01((theta - p.y) / std::max(p.z - p.y, 1e-4f));
            break;
        }
        case LightPattern::WATER_SHIMMER: {
            const float scale = std::max(p.y, 1e-4f);
            const float qx = world.x * scale - 0.5f, qy = world.y * scale - 0.5f, qz = world.z * scale - 0.5f;
            const int cx = (int)std::floor(qx), cy = (int)std::floor(qy), cz = (int)std::floor(qz);
            auto smooth = [](float f){ return f * f * (3.0f - 2.0f * f); };
            const float fx = smooth(patternFract(qx)), fy = smooth(patternFract(qy)), fz = smooth(patternFract(qz));
            const float depth = 1.0f - p.z;
            auto block = [&](int dx, int dy, int dz){ return patternWaterBlock(cx + dx, cy + dy, cz + dz, p.x, depth); };
            const float x00 = patternMix(block(0, 0, 0), block(1, 0, 0), fx);
            const float x10 = patternMix(block(0, 1, 0), block(1, 1, 0), fx);
            const float x01 = patternMix(block(0, 0, 1), block(1, 0, 1), fx);
            const float x11 = patternMix(block(0, 1, 1), block(1, 1, 1), fx);
            factor = patternMix(patternMix(x00, x10, fy), patternMix(x01, x11, fy), fz);
            break;
        }
        case LightPattern::FIRE_SHIMMER: {
            const float scale = std::max(p.y, 1e-4f);
            factor = p.z + (1.0f - p.z) * hash((int)std::floor(world.x * scale), (int)std::floor(world.y * scale),
                                                (int)std::floor(world.z * scale), (int)std::floor(p.x * 30.0f));
            break;
        }
    }
    return patternClamp01(factor);
}
