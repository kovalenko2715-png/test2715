// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Light presets (docs/specs/S105-baked-dynamic-lighting.md AC3, engine part): the 23 ids of R7,
// each setting only the fields it lists on an existing light (R8), what a created light gets (R9),
// and an unknown id's error listing the ids. The editor's one undo step is LightPresetsTest.OneUndoStep
// in the editor suite.

#include "component/LightComponent.h"
#include "lighting/LightPresets.h"
#include "util/Color.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <vector>

namespace LightPresetsTest_cpp {

using namespace jasperengine;

namespace {

    // a point light with every field a preset can set away from its default and from every
    // preset's value
    LightComponent unusualLight(){
        LightComponent light;
        light.type = LightType::POINT;
        light.range = 7.5f;
        light.intensity = 42.0f;
        light.intensityUnit = LightUnit::LUMEN;
        light.innerConeCos = 0.9f;
        light.outerConeCos = 0.8f;
        light.effect = LightEffect::OVERCAST;
        light.effectSpeed = 3.5f;
        light.effectMinimum = 0.66f;
        light.effectPhase = 0.4f;
        light.effectRate = 77.0f;
        light.effectSeed = 31u;
        light.color = Vector3(0.11f, 0.22f, 0.33f);
        light.pattern = LightPattern::INTERFERENCE;
        light.patternSpeed = -4.0f;
        light.patternFrequency = 9.0f;
        light.patternPhase = 0.7f;
        light.rotorCenter = 0.55f;
        light.discoVerticalSpeed = 2.5f;
        light.shimmerScale = 3.0f;
        light.shimmerMinimum = 0.2f;
        light.bakeMode = LightBakeMode::MIXED;
        light.bakeBounce = true;
        light.indirectMultiplier = 2.0f;
        light.bounceTint = Vector3(0.5f, 0.6f, 0.7f);
        return light;
    }

}

TEST(LightPresetsTest, EveryPresetSetsOnlyListedFields){
    const std::vector<std::string> m1 = {"candle", "fire", "flicker", "random", "strobe", "pulse", "pulsar", "generator", "lightning",
                                         "fluorescent_starter", "fluorescent_clicker", "fluorescent_random", "cloudy", "overcast"};
    const std::vector<std::string> m3 = {"wave", "interference", "rotor", "shock", "disco", "discoball", "rotary_warning_light",
                                         "water_shimmer", "fire_shimmer"};
    std::set<std::string> expectedIds(m1.begin(), m1.end());
    expectedIds.insert(m3.begin(), m3.end());
    std::set<std::string> ids;
    for (const LightPreset& preset : LightPresets::list()){
        ids.insert(preset.id);
        const bool isM1 = std::find(m1.begin(), m1.end(), preset.id) != m1.end();
        EXPECT_EQ(preset.milestone, isM1 ? 1 : 3) << preset.id;
        EXPECT_TRUE(std::string(preset.name).size() > 6 && std::string(preset.name).find("Light") != std::string::npos) << preset.id;
        EXPECT_FALSE(std::string(preset.description).empty()) << preset.id;
        EXPECT_NE(preset.fields, 0u) << preset.id << " sets nothing";
        EXPECT_EQ(LightPresets::find(preset.id), &preset);
    }
    EXPECT_EQ(LightPresets::list().size(), 23u);
    EXPECT_EQ(ids, expectedIds);

    for (const LightPreset& preset : LightPresets::list()){
        const LightComponent before = unusualLight();
        LightComponent light = unusualLight();
        std::string error;
        ASSERT_TRUE(LightPresets::apply(preset, light, &error)) << preset.id << ": " << error;
        const std::vector<std::string> names = LightPresets::fieldNames(preset);
        auto listed = [&](const char* key){ return std::find(names.begin(), names.end(), key) != names.end(); };

        EXPECT_EQ(light.effect, listed("effect") ? preset.effect : before.effect) << preset.id;
        EXPECT_EQ(light.effectSpeed, listed("effectSpeed") ? preset.effectSpeed : before.effectSpeed) << preset.id;
        EXPECT_EQ(light.effectMinimum, listed("effectMinimum") ? preset.effectMinimum : before.effectMinimum) << preset.id;
        EXPECT_EQ(light.color, listed("color") ? Color::sRGBToLinear(preset.color) : before.color) << preset.id;
        EXPECT_EQ(light.pattern, listed("pattern") ? preset.pattern : before.pattern) << preset.id;
        EXPECT_EQ(light.patternSpeed, listed("patternSpeed") ? preset.patternSpeed : before.patternSpeed) << preset.id;
        EXPECT_EQ(light.patternFrequency, listed("patternFrequency") ? preset.patternFrequency : before.patternFrequency) << preset.id;
        EXPECT_EQ(light.rotorCenter, listed("rotorCenter") ? preset.rotorCenter : before.rotorCenter) << preset.id;
        // never listed: what an existing light keeps whatever the preset (range and intensity
        // are set only on a light the preset creates)
        EXPECT_EQ(light.type, before.type) << preset.id;
        EXPECT_EQ(light.range, before.range) << preset.id;
        EXPECT_EQ(light.intensity, before.intensity) << preset.id;
        EXPECT_EQ(light.intensityUnit, before.intensityUnit) << preset.id;
        EXPECT_EQ(light.innerConeCos, before.innerConeCos) << preset.id;
        EXPECT_EQ(light.outerConeCos, before.outerConeCos) << preset.id;
        EXPECT_EQ(light.effectPhase, before.effectPhase) << preset.id;
        EXPECT_EQ(light.effectRate, before.effectRate) << preset.id;
        EXPECT_EQ(light.effectSeed, before.effectSeed) << preset.id;
        EXPECT_EQ(light.patternPhase, before.patternPhase) << preset.id;
        EXPECT_EQ(light.discoVerticalSpeed, before.discoVerticalSpeed) << preset.id;
        EXPECT_EQ(light.shimmerScale, before.shimmerScale) << preset.id;
        EXPECT_EQ(light.shimmerMinimum, before.shimmerMinimum) << preset.id;
        EXPECT_EQ(light.bakeMode, before.bakeMode) << preset.id;
        EXPECT_EQ(light.bakeBounce, before.bakeBounce) << preset.id;
        EXPECT_EQ(light.indirectMultiplier, before.indirectMultiplier) << preset.id;
        EXPECT_EQ(light.bounceTint, before.bounceTint) << preset.id;
        // every listed field is one of these (fieldNames names nothing else)
        for (const std::string& name : names){
            EXPECT_TRUE(name == "effect" || name == "effectSpeed" || name == "effectMinimum" || name == "color" || name == "pattern" ||
                        name == "patternSpeed" || name == "patternFrequency" || name == "rotorCenter") << preset.id << ": " << name;
        }

        // a created light: a Point light with the preset's range, intensity (engine units) and cone
        LightComponent created;
        LightPresets::initializeCreated(preset, created);
        EXPECT_EQ(created.type, LightType::POINT) << preset.id;
        EXPECT_EQ(created.range, preset.range) << preset.id;
        EXPECT_EQ(created.intensity, preset.intensity) << preset.id;
        EXPECT_EQ(created.intensityUnit, LightUnit::ENGINE) << preset.id;
        EXPECT_GT(created.range, 0.0f) << preset.id;
        EXPECT_GT(created.intensity, 0.0f) << preset.id;
        if (listed("effect")){
            EXPECT_EQ(created.effect, preset.effect) << preset.id;
        }
    }

    // upstream's values (spec R8)
    const LightPreset* candle = LightPresets::find("candle");
    ASSERT_NE(candle, nullptr);
    EXPECT_EQ(LightPresets::fieldNames(*candle), (std::vector<std::string>{"effect", "color"}));
    EXPECT_NEAR(candle->color.x, 0.851f, 1e-3f);
    EXPECT_NEAR(candle->color.y, 0.6f, 1e-3f);
    EXPECT_NEAR(candle->color.z, 0.357f, 1e-3f);
    EXPECT_STREQ(candle->name, "Candle Light");
    const LightPreset* lightning = LightPresets::find("lightning");
    ASSERT_NE(lightning, nullptr);
    EXPECT_EQ(lightning->effect, LightEffect::LIGHTNING);
    EXPECT_EQ(lightning->effectMinimum, 0.0f);
    EXPECT_EQ(lightning->color, Vector3(0.886f, 0.424f, 1.0f));
    const LightPreset* rotary = LightPresets::find("rotary_warning_light");
    ASSERT_NE(rotary, nullptr);
    EXPECT_EQ(rotary->pattern, LightPattern::ROTOR);
    EXPECT_EQ(rotary->patternFrequency, 2.0f);
    EXPECT_EQ(rotary->patternSpeed, 2.0f);
    EXPECT_EQ(rotary->rotorCenter, -0.02f);
    EXPECT_EQ(rotary->color, Vector3(1.0f, 0.5f, 0.0f));
    EXPECT_EQ(rotary->orientation, LightPresetOrientation::SURFACE_NORMAL);
    // the discoball sets its cone (upstream's half angles 12.5 and 14) and stands upright
    const LightPreset* discoball = LightPresets::find("discoball");
    ASSERT_NE(discoball, nullptr);
    EXPECT_EQ(discoball->orientation, LightPresetOrientation::UPRIGHT);
    LightComponent ball;
    LightPresets::initializeCreated(*discoball, ball);
    EXPECT_NEAR(ball.innerConeCos, std::cos(12.5f * 3.14159265f / 180.0f), 1e-5f);
    EXPECT_NEAR(ball.outerConeCos, std::cos(14.0f * 3.14159265f / 180.0f), 1e-5f);
    // and is refused on a Spot light (R44), which keeps every field
    LightComponent spot = unusualLight();
    spot.type = LightType::SPOT;
    std::string error;
    EXPECT_FALSE(LightPresets::apply("discoball", spot, &error));
    EXPECT_NE(error.find("Point light"), std::string::npos) << error;
    EXPECT_EQ(spot.pattern, LightPattern::INTERFERENCE);
}

TEST(LightPresetsTest, UnknownIdListsIds){
    EXPECT_EQ(LightPresets::find("torch"), nullptr);
    LightComponent light = unusualLight();
    std::string error;
    EXPECT_FALSE(LightPresets::apply("torch", light, &error));
    EXPECT_NE(error.find("\"torch\""), std::string::npos) << error;
    for (const LightPreset& preset : LightPresets::list())
        EXPECT_NE(error.find(preset.id), std::string::npos) << preset.id << " missing from: " << error;
    EXPECT_EQ(error, LightPresets::unknownIdError("torch"));
    EXPECT_EQ(light.effect, LightEffect::OVERCAST) << "an unknown preset changed the light";
    EXPECT_EQ(light.color, Vector3(0.11f, 0.22f, 0.33f));
}

}  // namespace LightPresetsTest_cpp
