// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The rules every editor writer of a Light's baked lighting fields follows
// (docs/specs/S105-baked-dynamic-lighting.md R2, R10, R42, R44): which types take Mixed and which
// patterns, what a type change resets in the same undo step, the rows each effect and pattern reads
// (the reflection table's visibility and the Inspector's), and the errors a refused write gives.
// MCP's set_properties (McpValues) and the Inspector's Type, Mode and Pattern rows apply them; a
// scene file is read as it is (a Mixed Directional light draws as a Realtime one).

#include "component/LightComponent.h"

#include <cstdint>
#include <string>

namespace jasperengine::editor::lightmode {

    // Mixed is for Point and Spot lights (R10): the sun keeps its cascades, an Area light its own
    inline bool takesMixed(LightType type) {
        return type == LightType::POINT || type == LightType::SPOT;
    }

    // A pattern shapes a Point or Spot light (R43); Discoball's beams need a Point light (R44)
    inline bool takesPatterns(LightType type) {
        return type == LightType::POINT || type == LightType::SPOT;
    }
    inline bool takesPattern(LightType type, LightPattern pattern) {
        return !(pattern == LightPattern::DISCOBALL && type == LightType::SPOT);
    }

    // The light is Mixed and can be: its Bounce rows apply (R45, R65)
    inline bool isMixed(const LightComponent& light) {
        return light.bakeMode == LightBakeMode::MIXED && takesMixed(light.type);
    }

    // The rows an effect reads (R2's table)
    enum EffectInput : uint32_t {
        EFFECT_SPEED = 1u << 0,
        EFFECT_MINIMUM = 1u << 1,
        EFFECT_PHASE = 1u << 2,
        EFFECT_RATE = 1u << 3,
        EFFECT_SEED = 1u << 4
    };

    inline uint32_t effectInputs(LightEffect effect) {
        switch (effect) {
            case LightEffect::NONE: return 0;
            case LightEffect::PULSE: return EFFECT_SPEED | EFFECT_MINIMUM | EFFECT_PHASE;
            case LightEffect::FLICKER: return EFFECT_RATE | EFFECT_MINIMUM | EFFECT_SEED;
            case LightEffect::RANDOM: return EFFECT_RATE | EFFECT_MINIMUM | EFFECT_SEED;
            case LightEffect::STROBE: return EFFECT_RATE | EFFECT_MINIMUM | EFFECT_PHASE;
            case LightEffect::CANDLE: return EFFECT_SPEED | EFFECT_MINIMUM | EFFECT_PHASE | EFFECT_SEED;
            case LightEffect::FIRE: return EFFECT_SPEED | EFFECT_MINIMUM | EFFECT_PHASE | EFFECT_SEED;
            case LightEffect::GENERATOR: return EFFECT_SPEED | EFFECT_MINIMUM | EFFECT_PHASE | EFFECT_SEED;
            case LightEffect::LIGHTNING: return EFFECT_SPEED | EFFECT_MINIMUM | EFFECT_SEED;
            case LightEffect::PULSAR: return EFFECT_SPEED | EFFECT_MINIMUM | EFFECT_PHASE;
            case LightEffect::FLUORESCENT_STARTER: return EFFECT_SPEED | EFFECT_MINIMUM | EFFECT_PHASE;
            case LightEffect::FLUORESCENT_CLICKER: return EFFECT_SPEED | EFFECT_MINIMUM | EFFECT_PHASE;
            case LightEffect::FLUORESCENT_RANDOM: return EFFECT_SPEED | EFFECT_MINIMUM | EFFECT_SEED;
            case LightEffect::CLOUDY: return EFFECT_SPEED | EFFECT_MINIMUM | EFFECT_PHASE | EFFECT_SEED;
            case LightEffect::OVERCAST: return EFFECT_SPEED | EFFECT_MINIMUM | EFFECT_PHASE | EFFECT_SEED;
        }
        return 0;
    }

    // The rows a pattern reads (R42's table); PATTERN_CONE is the light's inner and outer cone
    enum PatternInput : uint32_t {
        PATTERN_SPEED = 1u << 0,
        PATTERN_FREQUENCY = 1u << 1,
        PATTERN_PHASE = 1u << 2,
        PATTERN_ROTOR_CENTER = 1u << 3,
        PATTERN_DISCO_VERTICAL_SPEED = 1u << 4,
        PATTERN_CONE = 1u << 5,
        PATTERN_SHIMMER_SCALE = 1u << 6,
        PATTERN_SHIMMER_MINIMUM = 1u << 7
    };

    inline uint32_t patternInputs(LightPattern pattern) {
        constexpr uint32_t moving = PATTERN_SPEED | PATTERN_FREQUENCY | PATTERN_PHASE;
        switch (pattern) {
            case LightPattern::NONE: return 0;
            case LightPattern::WAVE: return moving;
            case LightPattern::INTERFERENCE: return moving;
            case LightPattern::ROTOR: return moving | PATTERN_ROTOR_CENTER;
            case LightPattern::SHOCK: return moving;
            case LightPattern::DISCO: return moving | PATTERN_DISCO_VERTICAL_SPEED;
            case LightPattern::DISCOBALL: return PATTERN_CONE;
            case LightPattern::WATER_SHIMMER: return PATTERN_SHIMMER_SCALE | PATTERN_SHIMMER_MINIMUM;
            case LightPattern::FIRE_SHIMMER: return PATTERN_SHIMMER_SCALE | PATTERN_SHIMMER_MINIMUM;
        }
        return 0;
    }

    // What a change of a light's type to `type` resets in the same undo step: a Mixed mode the new
    // type cannot take goes back to Realtime (R10), a Discoball pattern on a light becoming a Spot
    // light goes back to none (R44)
    struct TypeResets {
        bool bakeMode = false;
        bool pattern = false;
        bool any() const { return bakeMode || pattern; }
    };

    inline TypeResets typeResets(LightBakeMode bakeMode, LightPattern pattern, LightType type) {
        TypeResets resets;
        resets.bakeMode = bakeMode == LightBakeMode::MIXED && !takesMixed(type);
        resets.pattern = !takesPattern(type, pattern);
        return resets;
    }

    // "Directional": the Inspector's name of a type
    inline const char* typeLabel(LightType type) {
        switch (type) {
            case LightType::DIRECTIONAL: return "Directional";
            case LightType::POINT: return "Point";
            case LightType::SPOT: return "Spot";
            case LightType::AREA: return "Area";
        }
        return "Unknown";
    }

    // The error of a write of Mixed on a light of `type` (R10): names the two types that take it
    inline std::string mixedRefused(LightType type) {
        return std::string("light.bakeMode \"mixed\" is refused on a ") + typeLabel(type) +
               " light: only Point and Spot lights can be Mixed. Set light.type to \"point\" or \"spot\" first, or keep "
               "bakeMode \"realtime\".";
    }

    // The error of a write of Discoball on a Spot light (R44)
    inline std::string discoballRefused() {
        return "light.pattern \"discoball\" is refused on a Spot light: its beams need a Point light. Use a Point light "
               "(light.type \"point\"), or another pattern.";
    }

}
