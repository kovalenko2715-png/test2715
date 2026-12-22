// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT
//
// The preset set, their effect, pattern and colour values follow Dynamic Lighting by Henry de
// Jongh (https://github.com/Henry00IS/DynamicLighting, commit e2a51ad, MIT, Copyright (c)
// 2022-2024 Henry de Jongh; LICENSE.dynamiclighting.txt beside this file, NOTICE.md): its
// AlpacaIT.DynamicLighting.Editor/Editor/Interface/SpecialLights/*.cs and the discoball's cone of
// EditorMenus.cs. Range and intensity are ours (see lightPresetBase).

#include "lighting/LightPresets.h"

#include "component/LightComponent.h"
#include "util/Color.h"

#include <cmath>
#include <utility>

using namespace jasperengine;

namespace {

    // Upstream's lights fall off over their radius at an intensity near 2; ours fall off by the
    // inverse square inside a smooth window at the range (glTF's KHR_lights_punctual), in the
    // engine's unitless intensity. So a created light gets a range about 2.5 times upstream's
    // radius, and an intensity giving about the brightness upstream has half way to its radius:
    // the editor's Point Light (range 10, intensity 30) for upstream's default radius of 4.
    LightPreset lightPresetBase(const char* id, const char* name, const char* description, int milestone){
        LightPreset preset;
        preset.id = id;
        preset.name = name;
        preset.description = description;
        preset.milestone = milestone;
        preset.fields = 0;
        preset.effect = LightEffect::NONE;
        preset.effectSpeed = 1.0f;
        preset.effectMinimum = 0.25f;
        preset.color = Vector3(1.0f, 1.0f, 1.0f);
        preset.pattern = LightPattern::NONE;
        preset.patternSpeed = 1.0f;
        preset.patternFrequency = 1.0f;
        preset.rotorCenter = 0.1f;
        preset.range = 10.0f;
        preset.intensity = 30.0f;
        preset.orientation = LightPresetOrientation::NONE;
        preset.innerConeAngle = 0.0f;
        preset.outerConeAngle = 0.0f;
        return preset;
    }

    LightPreset lightEffectPreset(const char* id, const char* name, const char* description, LightEffect effect){
        LightPreset preset = lightPresetBase(id, name, description, 1);
        preset.fields = (uint32_t)LightPresetField::EFFECT;
        preset.effect = effect;
        return preset;
    }

    LightPreset lightPatternPreset(const char* id, const char* name, const char* description, LightPattern pattern){
        LightPreset preset = lightPresetBase(id, name, description, 3);
        preset.fields = (uint32_t)LightPresetField::PATTERN;
        preset.pattern = pattern;
        return preset;
    }

    void lightPresetSets(LightPreset& preset, LightPresetField field){
        preset.fields |= (uint32_t)field;
    }

    std::vector<LightPreset> makeLightPresets(){
        std::vector<LightPreset> presets;

        LightPreset candle = lightEffectPreset("candle", "Candle Light",
            "The warm, gently flickering light of a candle flame, with rare deep dips as if from a gust of air.", LightEffect::CANDLE);
        lightPresetSets(candle, LightPresetField::COLOR);
        candle.color = Vector3(0.8509804f, 0.6f, 0.3568628f);
        candle.range = 3.0f;
        candle.intensity = 1.5f;
        presets.push_back(candle);

        LightPreset fire = lightEffectPreset("fire", "Fire Light",
            "The lively orange light of a bonfire or torch, with bursts of a leaping flame.", LightEffect::FIRE);
        lightPresetSets(fire, LightPresetField::EFFECT_MINIMUM);
        lightPresetSets(fire, LightPresetField::COLOR);
        fire.effectMinimum = 0.0f;
        fire.color = Vector3(1.0f, 0.5405405f, 0.0f);
        fire.range = 6.0f;
        fire.intensity = 8.0f;
        presets.push_back(fire);

        presets.push_back(lightEffectPreset("flicker", "Flickering Light",
            "A light that goes dark or to a random level many times a second, like a broken bulb or sparking wires.", LightEffect::FLICKER));
        presets.push_back(lightEffectPreset("random", "Random Light",
            "A light that takes a random level many times a second.", LightEffect::RANDOM));
        presets.push_back(lightEffectPreset("strobe", "Strobe Light",
            "A light that switches between full and its minimum every step: a strobe.", LightEffect::STROBE));
        presets.push_back(lightEffectPreset("pulse", "Pulsating Light",
            "A light that pulses smoothly between full and its minimum.", LightEffect::PULSE));

        LightPreset pulsar = lightEffectPreset("pulsar", "Pulsar Light",
            "A dim light with sharp, rhythmic bursts of brightness, like a pulsar.", LightEffect::PULSAR);
        lightPresetSets(pulsar, LightPresetField::EFFECT_SPEED);
        lightPresetSets(pulsar, LightPresetField::EFFECT_MINIMUM);
        pulsar.effectSpeed = 0.5f;
        pulsar.effectMinimum = 0.0f;
        presets.push_back(pulsar);

        presets.push_back(lightEffectPreset("generator", "Generator Light",
            "A steady light with smooth, unpredictable dips, like lamps on a failing generator in a mine shaft.", LightEffect::GENERATOR));

        LightPreset lightning = lightEffectPreset("lightning", "Lightning Light",
            "Darkness broken by sudden bright flashes that flicker and fade, like lightning.", LightEffect::LIGHTNING);
        lightPresetSets(lightning, LightPresetField::EFFECT_MINIMUM);
        lightPresetSets(lightning, LightPresetField::COLOR);
        lightning.effectMinimum = 0.0f;
        lightning.color = Vector3(0.886f, 0.424f, 1.0f);
        lightning.intensity = 60.0f;
        presets.push_back(lightning);

        presets.push_back(lightEffectPreset("fluorescent_starter", "Fluorescent Starter Light",
            "A failing fluorescent tube on a pre-heat ballast: a humming flicker as it ignites, steady light, then a sudden fade.",
            LightEffect::FLUORESCENT_STARTER));
        presets.push_back(lightEffectPreset("fluorescent_clicker", "Fluorescent Clicker Light",
            "A failing fluorescent tube on a glow starter: faint flicker, bright clicking flashes, steady light, then a sudden fade.",
            LightEffect::FLUORESCENT_CLICKER));

        LightPreset fluorescentRandom = lightEffectPreset("fluorescent_random", "Fluorescent Random Light",
            "A broken fluorescent tube that dims, flickers as it tries to ignite and shines steadily, at random.",
            LightEffect::FLUORESCENT_RANDOM);
        lightPresetSets(fluorescentRandom, LightPresetField::EFFECT_MINIMUM);
        fluorescentRandom.effectMinimum = 0.0f;
        presets.push_back(fluorescentRandom);

        presets.push_back(lightEffectPreset("cloudy", "Cloudy Light",
            "Mostly full sunlight, with rare slow dips as sparse clouds pass.", LightEffect::CLOUDY));

        LightPreset overcast = lightEffectPreset("overcast", "Overcast Light",
            "The subdued, slowly changing light under layers of moving cloud.", LightEffect::OVERCAST);
        lightPresetSets(overcast, LightPresetField::EFFECT_MINIMUM);
        overcast.effectMinimum = 0.1f;
        presets.push_back(overcast);

        presets.push_back(lightPatternPreset("wave", "Wave Light", "Rings of light moving out from the light.", LightPattern::WAVE));
        presets.push_back(lightPatternPreset("interference", "Interference Light",
            "Bands of light moving along the light's up axis.", LightPattern::INTERFERENCE));

        LightPreset rotor = lightPatternPreset("rotor", "Rotor Light", "Fan blades of light sweeping around the light's up axis.", LightPattern::ROTOR);
        lightPresetSets(rotor, LightPresetField::PATTERN_FREQUENCY);
        rotor.patternFrequency = 5.0f;
        presets.push_back(rotor);

        presets.push_back(lightPatternPreset("shock", "Shock Light", "A pulsing shell of light moving out from the light.", LightPattern::SHOCK));

        LightPreset disco = lightPatternPreset("disco", "Disco Light", "Spots of light circling the light's up axis and rising.", LightPattern::DISCO);
        lightPresetSets(disco, LightPresetField::PATTERN_FREQUENCY);
        disco.patternFrequency = 10.0f;
        presets.push_back(disco);

        // upstream's cutoffs are half angles: 12.5 and 14 degrees
        LightPreset discoball = lightPatternPreset("discoball", "Discoball Light",
            "Beams of light every 45 degrees, each the size of the light's cone, like a mirror ball.", LightPattern::DISCOBALL);
        discoball.orientation = LightPresetOrientation::UPRIGHT;
        discoball.innerConeAngle = 25.0f;
        discoball.outerConeAngle = 28.0f;
        presets.push_back(discoball);

        LightPreset rotary = lightPatternPreset("rotary_warning_light", "Rotary Warning Light",
            "An orange beacon whose beam sweeps around, standing on the surface it is placed on.", LightPattern::ROTOR);
        lightPresetSets(rotary, LightPresetField::PATTERN_FREQUENCY);
        lightPresetSets(rotary, LightPresetField::PATTERN_SPEED);
        lightPresetSets(rotary, LightPresetField::ROTOR_CENTER);
        lightPresetSets(rotary, LightPresetField::COLOR);
        rotary.patternFrequency = 2.0f;
        rotary.patternSpeed = 2.0f;
        rotary.rotorCenter = -0.02f;
        rotary.color = Vector3(1.0f, 0.5f, 0.0f);
        rotary.range = 3.0f;
        rotary.intensity = 4.0f;
        rotary.orientation = LightPresetOrientation::SURFACE_NORMAL;
        presets.push_back(rotary);

        presets.push_back(lightPatternPreset("water_shimmer", "Water Shimmer Light",
            "Light broken into smoothly changing blocks, like caustics under water.", LightPattern::WATER_SHIMMER));
        presets.push_back(lightPatternPreset("fire_shimmer", "Fire Shimmer Light",
            "Light broken into blocks that change 30 times a second, like the shimmer of heat over a fire.", LightPattern::FIRE_SHIMMER));

        return presets;
    }

}

const std::vector<LightPreset>& LightPresets::list(){
    static const std::vector<LightPreset> presets = makeLightPresets();
    return presets;
}

const LightPreset* LightPresets::find(const std::string& id){
    for (const LightPreset& preset : list()){
        if (id == preset.id)
            return &preset;
    }
    return nullptr;
}

std::string LightPresets::unknownIdError(const std::string& id){
    std::string message = "Unknown light preset \"" + id + "\": the presets are ";
    const std::vector<LightPreset>& presets = list();
    for (size_t i = 0; i < presets.size(); i++){
        if (i > 0)
            message += ", ";
        message += presets[i].id;
    }
    return message;
}

std::vector<std::string> LightPresets::fieldNames(const LightPreset& preset){
    static const std::pair<LightPresetField, const char*> names[] = {
        {LightPresetField::EFFECT, "effect"},
        {LightPresetField::EFFECT_SPEED, "effectSpeed"},
        {LightPresetField::EFFECT_MINIMUM, "effectMinimum"},
        {LightPresetField::COLOR, "color"},
        {LightPresetField::PATTERN, "pattern"},
        {LightPresetField::PATTERN_SPEED, "patternSpeed"},
        {LightPresetField::PATTERN_FREQUENCY, "patternFrequency"},
        {LightPresetField::ROTOR_CENTER, "rotorCenter"},
    };
    std::vector<std::string> fields;
    for (const auto& entry : names){
        if (preset.sets(entry.first))
            fields.push_back(entry.second);
    }
    return fields;
}

bool LightPresets::apply(const LightPreset& preset, LightComponent& light, std::string* error){
    if (preset.sets(LightPresetField::PATTERN) && preset.pattern == LightPattern::DISCOBALL && light.type == LightType::SPOT){
        if (error)
            *error = std::string("The \"") + preset.id + "\" preset's Discoball pattern needs a Point light, not a Spot light: use a Point light";
        return false;
    }
    if (preset.sets(LightPresetField::EFFECT))
        light.effect = preset.effect;
    if (preset.sets(LightPresetField::EFFECT_SPEED))
        light.effectSpeed = preset.effectSpeed;
    if (preset.sets(LightPresetField::EFFECT_MINIMUM))
        light.effectMinimum = preset.effectMinimum;
    if (preset.sets(LightPresetField::COLOR))
        light.color = Color::sRGBToLinear(preset.color);
    if (preset.sets(LightPresetField::PATTERN))
        light.pattern = preset.pattern;
    if (preset.sets(LightPresetField::PATTERN_SPEED))
        light.patternSpeed = preset.patternSpeed;
    if (preset.sets(LightPresetField::PATTERN_FREQUENCY))
        light.patternFrequency = preset.patternFrequency;
    if (preset.sets(LightPresetField::ROTOR_CENTER))
        light.rotorCenter = preset.rotorCenter;
    return true;
}

bool LightPresets::apply(const std::string& id, LightComponent& light, std::string* error){
    const LightPreset* preset = find(id);
    if (!preset){
        if (error)
            *error = unknownIdError(id);
        return false;
    }
    return apply(*preset, light, error);
}

void LightPresets::initializeCreated(const LightPreset& preset, LightComponent& light){
    light.type = LightType::POINT;
    light.range = preset.range;
    light.intensity = preset.intensity;
    light.intensityUnit = LightUnit::ENGINE;
    if (preset.innerConeAngle > 0.0f && preset.outerConeAngle > 0.0f){
        constexpr float halfDegreeToRadians = 3.14159265358979f / 360.0f;
        light.innerConeCos = std::cos(preset.innerConeAngle * halfDegreeToRadians);
        light.outerConeCos = std::cos(preset.outerConeAngle * halfDegreeToRadians);
    }
    apply(preset, light);
}
