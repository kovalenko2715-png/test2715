// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Light's reflected baked lighting rows (docs/specs/S105-baked-dynamic-lighting.md R65, AC26):
// the Effect group shows the rows R2's table says each effect reads, the Pattern group those of
// R42's table, the Bounce group only a Mixed light's, and the Mode row is disabled on Directional and
// Area lights. The expected rows are the spec's tables, written out here, not the rules header's.

#include "reflect/Reflect.h"

#include "component/LightComponent.h"

#include <gtest/gtest.h>

#include <set>
#include <string>
#include <vector>

namespace LightReflectTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

// (a named namespace, tests included: a unity build merges the test sources)
namespace light_reflect_test {

    const reflect::ComponentDesc& lightDesc() {
        const reflect::ComponentDesc* desc = reflect::find(ComponentType::LightComponent);
        EXPECT_NE(desc, nullptr);
        return *desc;
    }

    bool visible(const char* name, const LightComponent& light) {
        const reflect::FieldDesc* field = reflect::findField(lightDesc(), name);
        EXPECT_NE(field, nullptr) << name;
        return field && (!field->visibleIf || field->visibleIf(&light));
    }

    // the rows of `candidates` the light shows
    std::set<std::string> shownRows(const std::vector<const char*>& candidates, const LightComponent& light) {
        std::set<std::string> shown;
        for (const char* name : candidates) {
            if (visible(name, light)) shown.insert(name);
        }
        return shown;
    }

    struct EffectCase {
        LightEffect effect;
        std::set<std::string> reads;
    };

    struct PatternCase {
        LightPattern pattern;
        std::set<std::string> reads;
    };

TEST(LightReflectTest, EffectRowsFollowTheEffect) {
    // R2: Speed, Minimum, Phase, Rate, Seed
    const std::vector<EffectCase> cases = {
        {LightEffect::NONE, {}},
        {LightEffect::PULSE, {"effectSpeed", "effectMinimum", "effectPhase"}},
        {LightEffect::FLICKER, {"effectRate", "effectMinimum", "effectSeed"}},
        {LightEffect::RANDOM, {"effectRate", "effectMinimum", "effectSeed"}},
        {LightEffect::STROBE, {"effectRate", "effectMinimum", "effectPhase"}},
        {LightEffect::CANDLE, {"effectSpeed", "effectMinimum", "effectPhase", "effectSeed"}},
        {LightEffect::FIRE, {"effectSpeed", "effectMinimum", "effectPhase", "effectSeed"}},
        {LightEffect::GENERATOR, {"effectSpeed", "effectMinimum", "effectPhase", "effectSeed"}},
        {LightEffect::LIGHTNING, {"effectSpeed", "effectMinimum", "effectSeed"}},
        {LightEffect::PULSAR, {"effectSpeed", "effectMinimum", "effectPhase"}},
        {LightEffect::FLUORESCENT_STARTER, {"effectSpeed", "effectMinimum", "effectPhase"}},
        {LightEffect::FLUORESCENT_CLICKER, {"effectSpeed", "effectMinimum", "effectPhase"}},
        {LightEffect::FLUORESCENT_RANDOM, {"effectSpeed", "effectMinimum", "effectSeed"}},
        {LightEffect::CLOUDY, {"effectSpeed", "effectMinimum", "effectPhase", "effectSeed"}},
        {LightEffect::OVERCAST, {"effectSpeed", "effectMinimum", "effectPhase", "effectSeed"}},
    };
    ASSERT_EQ(cases.size(), static_cast<size_t>(LIGHT_EFFECT_COUNT));
    const std::vector<const char*> rows = {"effectSpeed", "effectMinimum", "effectPhase", "effectRate", "effectSeed"};
    // every type takes an effect (R6)
    for (LightType type : {LightType::DIRECTIONAL, LightType::POINT, LightType::SPOT, LightType::AREA}) {
        for (const EffectCase& c : cases) {
            LightComponent light;
            light.type = type;
            light.effect = c.effect;
            SCOPED_TRACE(std::string("effect ") + std::to_string(static_cast<int>(c.effect)) + ", type " + std::to_string(static_cast<int>(type)));
            EXPECT_TRUE(visible("effect", light));
            EXPECT_EQ(shownRows(rows, light), c.reads);
        }
    }
    // a runtime value, never a property
    EXPECT_EQ(reflect::findField(lightDesc(), "effectValue"), nullptr);
}

TEST(LightReflectTest, PatternRowsFollowThePattern) {
    // R42: Speed, Frequency, Phase, rotorCenter, discoVerticalSpeed, the cone fields, the shimmer's two
    const std::set<std::string> moving = {"patternSpeed", "patternFrequency", "patternPhase"};
    auto with = [](std::set<std::string> rows, const char* row) {
        rows.insert(row);
        return rows;
    };
    const std::vector<PatternCase> cases = {
        {LightPattern::NONE, {}},
        {LightPattern::WAVE, moving},
        {LightPattern::INTERFERENCE, moving},
        {LightPattern::ROTOR, with(moving, "rotorCenter")},
        {LightPattern::SHOCK, moving},
        {LightPattern::DISCO, with(moving, "discoVerticalSpeed")},
        {LightPattern::DISCOBALL, {"innerConeCos", "outerConeCos"}},
        {LightPattern::WATER_SHIMMER, {"shimmerScale", "shimmerMinimum"}},
        {LightPattern::FIRE_SHIMMER, {"shimmerScale", "shimmerMinimum"}},
    };
    ASSERT_EQ(cases.size(), static_cast<size_t>(LIGHT_PATTERN_COUNT));
    const std::vector<const char*> rows = {"patternSpeed", "patternFrequency", "patternPhase", "rotorCenter", "discoVerticalSpeed",
                                           "innerConeCos", "outerConeCos", "shimmerScale", "shimmerMinimum"};
    // a Point light shows the cone only for Discoball
    for (const PatternCase& c : cases) {
        LightComponent light;
        light.type = LightType::POINT;
        light.pattern = c.pattern;
        SCOPED_TRACE("point light, pattern " + std::to_string(static_cast<int>(c.pattern)));
        EXPECT_TRUE(visible("pattern", light));
        EXPECT_EQ(shownRows(rows, light), c.reads);
    }
    // a Spot light always shows its cone (Discoball is refused on it, R44)
    for (const PatternCase& c : cases) {
        if (c.pattern == LightPattern::DISCOBALL) continue;
        LightComponent light;
        light.type = LightType::SPOT;
        light.pattern = c.pattern;
        SCOPED_TRACE("spot light, pattern " + std::to_string(static_cast<int>(c.pattern)));
        EXPECT_TRUE(visible("pattern", light));
        std::set<std::string> expected = c.reads;
        expected.insert("innerConeCos");
        expected.insert("outerConeCos");
        EXPECT_EQ(shownRows(rows, light), expected);
    }
    // patterns are for Point and Spot lights (R43): no Pattern group on the others
    for (LightType type : {LightType::DIRECTIONAL, LightType::AREA}) {
        LightComponent light;
        light.type = type;
        light.pattern = LightPattern::ROTOR;
        EXPECT_FALSE(visible("pattern", light));
        EXPECT_TRUE(shownRows(rows, light).empty());
    }
}

TEST(LightReflectTest, BounceGroupOnlyWhenMixed) {
    const std::vector<const char*> rows = {"bakeBounce", "indirectMultiplier", "bounceTint"};
    const std::set<std::string> all(rows.begin(), rows.end());
    for (LightType type : {LightType::DIRECTIONAL, LightType::POINT, LightType::SPOT, LightType::AREA}) {
        const bool takesMixed = type == LightType::POINT || type == LightType::SPOT;
        for (LightBakeMode mode : {LightBakeMode::REALTIME, LightBakeMode::MIXED}) {
            LightComponent light;
            light.type = type;
            light.bakeMode = mode;
            SCOPED_TRACE("type " + std::to_string(static_cast<int>(type)) + ", mode " + std::to_string(static_cast<int>(mode)));
            // a file's Mixed Directional or Area light draws as a Realtime one: no Bounce group
            EXPECT_EQ(shownRows(rows, light), mode == LightBakeMode::MIXED && takesMixed ? all : std::set<std::string>());
        }
    }
    for (const char* name : rows) {
        const reflect::FieldDesc* field = reflect::findField(lightDesc(), name);
        ASSERT_NE(field, nullptr);
        EXPECT_STREQ(field->group, "Bounce");
    }
}

TEST(LightReflectTest, ModeDisabledOnDirectionalAndArea) {
    const reflect::FieldDesc* mode = reflect::findField(lightDesc(), "bakeMode");
    ASSERT_NE(mode, nullptr);
    EXPECT_EQ(reflect::label(*mode), "Mode");
    ASSERT_NE(mode->enabledIf, nullptr);
    ASSERT_NE(mode->enumDesc, nullptr);
    EXPECT_STREQ(reflect::enumToken(*mode->enumDesc, static_cast<int>(LightBakeMode::MIXED)), "mixed");
    for (LightType type : {LightType::DIRECTIONAL, LightType::POINT, LightType::SPOT, LightType::AREA}) {
        LightComponent light;
        light.type = type;
        SCOPED_TRACE("type " + std::to_string(static_cast<int>(type)));
        // shown on every light, so a Directional light says why it cannot be Mixed
        EXPECT_TRUE(!mode->visibleIf || mode->visibleIf(&light));
        EXPECT_EQ(mode->enabledIf(&light), type == LightType::POINT || type == LightType::SPOT);
    }
}

}

}
