// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The preset set, their effect, pattern and colour values follow Dynamic Lighting by Henry de
// Jongh (https://github.com/Henry00IS/DynamicLighting, commit e2a51ad, MIT, Copyright (c)
// 2022-2024 Henry de Jongh; LICENSE.dynamiclighting.txt beside this file, NOTICE.md): its
// AlpacaIT.DynamicLighting.Editor/Editor/Interface/SpecialLights/*.cs.

#ifndef LIGHTPRESETS_H
#define LIGHTPRESETS_H

// Light presets (docs/specs/S105-baked-dynamic-lighting.md R7-R9): built-in looks that set a few
// Light fields in one step. Applied to a light, a preset sets only the fields it lists; a light a
// preset creates also gets its type, name, range and intensity (and, for two, its rotation and
// cone). The editor wraps both in one undo step (its command, menu and MCP tool).

#include "Export.h"
#include "ecs/ComponentFwd.h"
#include "lighting/LightingTypes.h"
#include "math/Vector3.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine {

    // The fields a preset can set, as bits of LightPreset::fields
    enum class LightPresetField : uint32_t {
        EFFECT = 1u << 0,
        EFFECT_SPEED = 1u << 1,
        EFFECT_MINIMUM = 1u << 2,
        COLOR = 1u << 3,
        PATTERN = 1u << 4,
        PATTERN_SPEED = 1u << 5,
        PATTERN_FREQUENCY = 1u << 6,
        ROTOR_CENTER = 1u << 7
    };

    // How the editor orients a light a preset creates
    enum class LightPresetOrientation {
        NONE,            // the creator's usual rotation
        UPRIGHT,         // no rotation: the light's up axis is the world's (discoball's beams hang around it)
        SURFACE_NORMAL   // the light's up axis along the normal of the surface it is placed on (a rotary warning light)
    };

    struct LightPreset {
        const char* id;           // "candle"
        const char* name;         // "Candle Light": also the name of a light it creates
        const char* description;
        int milestone;            // the spec milestone its fields need (1: effects, 3: patterns)
        uint32_t fields;          // LightPresetField bits

        // the values of the listed fields (others are not read)
        LightEffect effect;
        float effectSpeed;
        float effectMinimum;
        Vector3 color;            // sRGB, as the Inspector and Light.color show it
        LightPattern pattern;
        float patternSpeed;
        float patternFrequency;
        float rotorCenter;

        // only when it creates the light (R8, R9): a Point light with these
        float range;
        float intensity;          // LightUnit::ENGINE
        LightPresetOrientation orientation;
        float innerConeAngle;     // full angles in degrees, 0: the cone is not set
        float outerConeAngle;

        bool sets(LightPresetField field) const { return (fields & (uint32_t)field) != 0; }
    };

    namespace LightPresets {

        // every built-in preset, in menu order
        JASPERENGINE_API const std::vector<LightPreset>& list();
        // nullptr for an unknown id
        JASPERENGINE_API const LightPreset* find(const std::string& id);
        // "Unknown light preset \"x\": the presets are candle, fire, ..."
        JASPERENGINE_API std::string unknownIdError(const std::string& id);
        // the reflected keys of the fields the preset sets ("effect", "effectMinimum", "color")
        JASPERENGINE_API std::vector<std::string> fieldNames(const LightPreset& preset);

        // Sets the listed fields of an existing light and nothing else. False, with the reason in
        // error, when the preset cannot apply: an unknown id, or Discoball on a Spot light (R44)
        JASPERENGINE_API bool apply(const LightPreset& preset, LightComponent& light, std::string* error = nullptr);
        JASPERENGINE_API bool apply(const std::string& id, LightComponent& light, std::string* error = nullptr);

        // A light the preset creates (R9): a Point light with the preset's range, intensity and
        // cone, then apply(). The entity's name is preset.name; the editor sets the rotation
        // preset.orientation asks for.
        JASPERENGINE_API void initializeCreated(const LightPreset& preset, LightComponent& light);

    }

}

#endif
