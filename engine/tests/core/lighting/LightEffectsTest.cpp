// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Light effects (docs/specs/S105-baked-dynamic-lighting.md AC1, AC2): LightEffects::evaluate is a
// pure function in [minimum, 1] whatever the order of the times, the stepped effects hold a step,
// seed 0 comes from the entity and a negative speed never gets through; the effect step sets
// effectValue on the scene's clock (the time scale, pauses, edit mode) and writes nothing else.
// What reaches the GPU is LightEffectsGpu's.

#include "Engine.h"
#include "Scene.h"
#include "component/LightComponent.h"
#include "lighting/LightEffects.h"
#include "object/Light.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <ios>
#include <set>
#include <vector>

namespace LightEffectsTest_cpp {

using namespace jasperengine;

namespace {

    std::vector<LightEffect> everyEffect(){
        std::vector<LightEffect> effects;
        for (int i = 0; i < LIGHT_EFFECT_COUNT; i++)
            effects.push_back((LightEffect)i);
        return effects;
    }

    // a fixed sequence in [0, 1)
    struct EffectSequence {
        uint32_t state = 12345u;
        float next(){
            state = state * 1664525u + 1013904223u;
            return (float)(state >> 8) / 16777216.0f;
        }
    };

    // the scene clock as Engine::runFrame advances it, and the effect step of the frame
    void effectFrame(Scene& scene, double scaledDelta){
        scene.advanceSceneTime(scaledDelta);
        LightEffects::update(scene);
    }

    float effectValueOf(Scene& scene, const Light& light){
        return scene.getComponent<LightComponent>(light.getEntity()).effectValue;
    }

    class LightEffectsCore : public ::testing::Test {
    protected:
        void SetUp() override{
            Engine::setPinnedShaderTime(-1.0);
        }
    };

}

TEST(LightEffectsTest, RangeWithinMinimumAndOne){
    EffectSequence random;
    for (LightEffect effect : everyEffect()){
        float lowest = 1.0f;
        for (int i = 0; i < 10000; i++){
            LightEffectParams params;
            params.speed = random.next() * 4.0f;
            params.minimum = (i % 4 == 0) ? 0.0f : random.next();
            params.phase = random.next();
            params.rate = 1.0f + random.next() * 119.0f;
            const uint32_t seed = (uint32_t)(random.next() * 4294967040.0f);
            // up to a day of game time, and some before 0
            const double seconds = (i % 10 == 0) ? -50.0 * random.next() : 86400.0 * random.next() * random.next();
            const float value = LightEffects::evaluate(effect, params, seed, seconds);
            ASSERT_TRUE(std::isfinite(value)) << "effect " << (int)effect << " at " << seconds;
            ASSERT_GE(value, params.minimum) << "effect " << (int)effect << " at " << seconds;
            ASSERT_LE(value, 1.0f) << "effect " << (int)effect << " at " << seconds;
            lowest = std::min(lowest, value);
        }
        if (effect != LightEffect::NONE){
            EXPECT_LT(lowest, 0.99f) << "effect " << (int)effect << " never dims";
        }
    }
    // a minimum of 1 holds every effect at 1
    LightEffectParams full;
    full.minimum = 1.0f;
    for (LightEffect effect : everyEffect())
        EXPECT_FLOAT_EQ(LightEffects::evaluate(effect, full, 7u, 12.34), 1.0f);
}

TEST(LightEffectsTest, SameInputsSameValue){
    LightEffectParams params;
    params.speed = 1.3f;
    params.minimum = 0.2f;
    params.phase = 0.35f;
    params.rate = 24.0f;
    for (LightEffect effect : everyEffect()){
        for (double seconds : {0.0, 0.37, 2.5, 61.25, 3600.125, 1.0e6 + 0.3}){
            const float a = LightEffects::evaluate(effect, params, 99u, seconds);
            const float b = LightEffects::evaluate(effect, params, 99u, seconds);
            EXPECT_EQ(a, b) << "effect " << (int)effect << " at " << seconds;
        }
    }
    // the values every platform gives (to within 1e-4): only +, -, *, / and floor reach them
    struct Reference { LightEffect effect; double seconds; float value; };
    const Reference references[] = {
        {LightEffect::PULSE, 0.37, 0.250694960f},
        {LightEffect::FLICKER, 2.5, 0.636934519f},
        {LightEffect::RANDOM, 61.25, 0.306286544f},
        {LightEffect::STROBE, 0.37, 0.2f},
        {LightEffect::CANDLE, 2.5, 0.495450139f},
        {LightEffect::FIRE, 61.25, 0.273704916f},
        {LightEffect::GENERATOR, 3600.125, 1.0f},
        {LightEffect::LIGHTNING, 61.25, 0.2f},
        {LightEffect::PULSAR, 0.37, 0.2f},
        {LightEffect::FLUORESCENT_STARTER, 3.1, 1.0f},
        {LightEffect::FLUORESCENT_CLICKER, 0.37, 1.0f},
        {LightEffect::FLUORESCENT_RANDOM, 61.25, 1.0f},
        {LightEffect::CLOUDY, 3600.125, 1.0f},
        {LightEffect::OVERCAST, 1.0e6 + 0.3, 0.608392119f},
    };
    for (const Reference& reference : references){
        const float value = LightEffects::evaluate(reference.effect, params, 99u, reference.seconds);
        EXPECT_NEAR(value, reference.value, 1e-4) << "effect " << (int)reference.effect << " at " << reference.seconds
                                                  << ": " << std::hexfloat << value << std::defaultfloat << " (" << value << ")";
    }
}

TEST(LightEffectsTest, OrderOfEvaluationDoesNotMatter){
    LightEffectParams params;
    params.minimum = 0.1f;
    std::vector<double> times;
    for (int i = 0; i < 400; i++)
        times.push_back(i * 0.0137);
    for (LightEffect effect : everyEffect()){
        std::vector<float> forward;
        for (double t : times)
            forward.push_back(LightEffects::evaluate(effect, params, 5u, t));
        // backwards, and with other effects and lights evaluated in between
        for (size_t k = times.size(); k-- > 0;){
            LightEffects::evaluate(LightEffect::CANDLE, params, 6u, times[k] * 3.0);
            ASSERT_EQ(LightEffects::evaluate(effect, params, 5u, times[k]), forward[k]) << "effect " << (int)effect << " at " << times[k];
        }
        // skipping ahead (a frame rate of 2) gives the same values as small steps
        for (size_t k = 0; k < times.size(); k += 37)
            ASSERT_EQ(LightEffects::evaluate(effect, params, 5u, times[k]), forward[k]);
    }
}

TEST(LightEffectsTest, SteppedEffectsHoldForOneStep){
    for (LightEffect effect : {LightEffect::FLICKER, LightEffect::RANDOM, LightEffect::STROBE}){
        for (float rate : {1.0f, 7.5f, 30.0f, 120.0f}){
            LightEffectParams params;
            params.rate = rate;
            params.minimum = 0.2f;
            std::set<float> values;
            float previous = -1.0f;
            for (int step = 0; step < 64; step++){
                const float start = LightEffects::evaluate(effect, params, 11u, (step + 0.01) / rate);
                for (double into : {0.25, 0.5, 0.75, 0.99}){
                    ASSERT_EQ(LightEffects::evaluate(effect, params, 11u, (step + into) / rate), start)
                        << "effect " << (int)effect << " at " << rate << " Hz changed inside step " << step;
                }
                if (effect == LightEffect::STROBE && step > 0){
                    EXPECT_NE(start, previous) << "Strobe did not alternate at step " << step;
                }
                previous = start;
                values.insert(start);
            }
            EXPECT_GT(values.size(), 1u) << "effect " << (int)effect << " never changed at " << rate << " Hz";
        }
    }
    // Strobe starts on, and Phase 0.5 is one step in (off)
    LightEffectParams strobe;
    strobe.rate = 2.0f;
    strobe.minimum = 0.3f;
    EXPECT_FLOAT_EQ(LightEffects::evaluate(LightEffect::STROBE, strobe, 0u, 0.1), 1.0f);
    EXPECT_FLOAT_EQ(LightEffects::evaluate(LightEffect::STROBE, strobe, 0u, 0.6), 0.3f);
    strobe.phase = 0.5f;
    EXPECT_FLOAT_EQ(LightEffects::evaluate(LightEffect::STROBE, strobe, 0u, 0.1), 0.3f);
}

TEST(LightEffectsTest, SeedZeroDerivesFromEntityId){
    EXPECT_EQ(LightEffects::resolveSeed(1234u, 7), 1234u) << "an explicit seed is kept";
    EXPECT_NE(LightEffects::resolveSeed(0u, 7), LightEffects::resolveSeed(0u, 8));
    EXPECT_EQ(LightEffects::resolveSeed(0u, 7), LightEffects::resolveSeed(0u, 7));

    // two copies of a candle with seed 0 do not move in step; one with an explicit seed follows it
    Scene scene;
    Light first(&scene);
    Light second(&scene);
    Light seeded(&scene);
    for (Light* light : {&first, &second, &seeded}){
        light->setType(LightType::POINT);
        light->setEffect(LightEffect::CANDLE);
    }
    seeded.setEffectSeed(LightEffects::resolveSeed(0u, first.getEntity()));
    const LightEffectParams params = LightEffects::paramsOf(scene.getComponent<LightComponent>(first.getEntity()));
    int differing = 0;
    for (int frame = 0; frame < 50; frame++){
        effectFrame(scene, 0.1);
        const double t = scene.getSceneTime();
        EXPECT_EQ(effectValueOf(scene, first), LightEffects::evaluate(LightEffect::CANDLE, params, LightEffects::resolveSeed(0u, first.getEntity()), t));
        EXPECT_EQ(effectValueOf(scene, seeded), effectValueOf(scene, first));
        differing += effectValueOf(scene, first) != effectValueOf(scene, second) ? 1 : 0;
    }
    EXPECT_GT(differing, 40) << "two seed-0 lights moved in step";
}

TEST(LightEffectsTest, NegativeSpeedRefused){
    LightEffectParams negative;
    negative.speed = -2.0f;
    LightEffectParams stopped;
    stopped.speed = 0.0f;
    LightEffectParams notANumber;
    notANumber.speed = NAN;
    for (LightEffect effect : everyEffect()){
        for (double seconds : {0.0, 1.7, 40.2}){
            const float atZero = LightEffects::evaluate(effect, stopped, 3u, seconds);
            EXPECT_EQ(LightEffects::evaluate(effect, negative, 3u, seconds), atZero) << "effect " << (int)effect;
            EXPECT_EQ(LightEffects::evaluate(effect, notANumber, 3u, seconds), atZero) << "effect " << (int)effect;
        }
    }
    // the Light API stores 0 for a negative speed, and clamps the other fields to their ranges
    Scene scene;
    Light light(&scene);
    light.setEffectSpeed(-3.0f);
    EXPECT_EQ(light.getEffectSpeed(), 0.0f);
    light.setEffectSpeed(NAN);
    EXPECT_EQ(light.getEffectSpeed(), 0.0f);
    light.setEffectSpeed(2.5f);
    EXPECT_EQ(light.getEffectSpeed(), 2.5f);
    light.setEffectMinimum(1.5f);
    EXPECT_EQ(light.getEffectMinimum(), 1.0f);
    light.setEffectRate(500.0f);
    EXPECT_EQ(light.getEffectRate(), LightEffects::MAX_RATE);
    light.setEffectRate(0.0f);
    EXPECT_EQ(light.getEffectRate(), LightEffects::MIN_RATE);
}

TEST_F(LightEffectsCore, NeverWritesIntensity){
    Scene scene;
    Light light(&scene);
    light.setType(LightType::POINT);
    light.setIntensity(12.0f);
    light.setIntensityUnit(LightUnit::LUMEN);
    light.setColor(0.5f, 0.6f, 0.7f);
    light.setEffect(LightEffect::STROBE);
    light.setEffectMinimum(0.25f);
    const LightComponent before = scene.getComponent<LightComponent>(light.getEntity());
    std::set<float> seen;
    for (int frame = 0; frame < 20; frame++){
        effectFrame(scene, 0.05);
        const LightComponent& now = scene.getComponent<LightComponent>(light.getEntity());
        EXPECT_EQ(now.intensity, 12.0f);
        EXPECT_EQ(now.intensityUnit, LightUnit::LUMEN);
        EXPECT_EQ(now.color, before.color);
        EXPECT_EQ(now.resolvedIntensity, before.resolvedIntensity);
        EXPECT_EQ(now.effectMinimum, 0.25f);
        seen.insert(now.effectValue);
    }
    EXPECT_EQ(seen, (std::set<float>{0.25f, 1.0f})) << "the strobe did not reach effectValue";
}

TEST_F(LightEffectsCore, DoesNotRedrawStaticShadowCache){
    // the shadow cache redraws on needUpdateShadowMap, needUpdateShadowCamera and shadowRevision
    // (RenderSystemShadows.cpp); a strobing light leaves all three as they were
    Scene scene;
    Light light(&scene);
    light.setType(LightType::POINT);
    light.setShadows(true);
    LightComponent& component = scene.getComponent<LightComponent>(light.getEntity());
    component.needUpdateShadowMap = false;
    component.needUpdateShadowCamera = false;
    const uint64_t revision = component.shadowRevision;
    const uint64_t settingsHash = component.shadowSettingsHash;
    light.setEffect(LightEffect::STROBE);
    std::set<float> seen;
    for (int frame = 0; frame < 20; frame++){
        effectFrame(scene, 0.05);
        EXPECT_FALSE(component.needUpdateShadowMap);
        EXPECT_FALSE(component.needUpdateShadowCamera);
        EXPECT_EQ(component.shadowRevision, revision);
        EXPECT_EQ(component.shadowSettingsHash, settingsHash);
        seen.insert(component.effectValue);
    }
    EXPECT_EQ(seen.size(), 2u) << "the strobe did not run";
}

TEST_F(LightEffectsCore, NoEffectNoSystemRun){
    Scene scene;
    Light first(&scene);
    Light second(&scene);
    effectFrame(scene, 0.5);
    EXPECT_EQ(LightEffects::update(scene), 0) << "lights without an effect were evaluated";
    EXPECT_EQ(effectValueOf(scene, first), 1.0f);

    // an effect turned off leaves the light as authored
    second.setEffect(LightEffect::STROBE);
    second.setEffectRate(1.0f);
    second.setEffectMinimum(0.4f);
    scene.setSceneTime(1.5);
    EXPECT_EQ(LightEffects::update(scene), 1);
    EXPECT_EQ(effectValueOf(scene, second), 0.4f);
    scene.getComponent<LightComponent>(second.getEntity()).effect = LightEffect::NONE;
    EXPECT_EQ(LightEffects::update(scene), 0);
    EXPECT_EQ(effectValueOf(scene, second), 1.0f);
}

TEST_F(LightEffectsCore, FollowsTimeScaleAndPause){
    Scene scene;
    Light light(&scene);
    light.setType(LightType::POINT);
    light.setEffect(LightEffect::CANDLE);
    const LightComponent& component = scene.getComponent<LightComponent>(light.getEntity());
    const uint32_t seed = LightEffects::resolveSeed(0u, light.getEntity());
    auto expected = [&](double t){
        return LightEffects::evaluate(LightEffect::CANDLE, LightEffects::paramsOf(component), seed, t);
    };

    // frames of 0.1 s at time scale 0.5: the scene clock (and the effect) moves 0.05 a frame
    for (int frame = 0; frame < 10; frame++)
        effectFrame(scene, 0.1 * 0.5);
    EXPECT_NEAR(scene.getLightEffectsTime(), 0.5, 1e-9);
    EXPECT_EQ(component.effectValue, expected(scene.getSceneTime()));

    // paused (or time scale 0): the clock holds, so does the effect
    scene.setSceneTimePaused(true);
    const float held = component.effectValue;
    for (int frame = 0; frame < 10; frame++)
        effectFrame(scene, 0.1);
    EXPECT_NEAR(scene.getLightEffectsTime(), 0.5, 1e-9);
    EXPECT_EQ(component.effectValue, held);
    effectFrame(scene, 0.0);
    EXPECT_EQ(component.effectValue, held);

    scene.setSceneTimePaused(false);
    effectFrame(scene, 1.0);
    EXPECT_NEAR(scene.getLightEffectsTime(), 1.5, 1e-9);
    EXPECT_EQ(component.effectValue, expected(1.5));

    // a pinned shader time (golden tests) replaces the clock
    Engine::setPinnedShaderTime(4.0);
    LightEffects::update(scene);
    EXPECT_EQ(component.effectValue, expected(4.0));
    Engine::setPinnedShaderTime(-1.0);
}

TEST_F(LightEffectsCore, EditModeTimeIsZeroWithoutPreview){
    Scene scene;
    Light light(&scene);
    light.setType(LightType::POINT);
    light.setEffect(LightEffect::PULSE);
    light.setEffectMinimum(0.0f);
    const LightComponent& component = scene.getComponent<LightComponent>(light.getEntity());
    auto expected = [&](double t){
        return LightEffects::evaluate(LightEffect::PULSE, LightEffects::paramsOf(component), 0u, t);
    };

    // the editor's stopped scene: its clock moves with Always Refresh, the effects stay at 0
    scene.setLightEffectsEditMode(true);
    scene.setSceneTimePaused(true);
    scene.advanceSceneTime(0.3, true);
    LightEffects::update(scene);
    EXPECT_EQ(scene.getLightEffectsTime(), 0.0);
    EXPECT_EQ(component.effectValue, expected(0.0));
    // a preview clock that is not on does not move
    scene.advanceLightEffectsPreview(1.0);
    EXPECT_EQ(scene.getLightEffectsTime(), 0.0);

    // Preview Effects: the clock the editor advances
    scene.setLightEffectsPreview(true);
    scene.advanceLightEffectsPreview(0.25);
    LightEffects::update(scene);
    EXPECT_DOUBLE_EQ(scene.getLightEffectsTime(), 0.25);
    EXPECT_EQ(component.effectValue, expected(0.25));
    EXPECT_NE(component.effectValue, expected(0.0));

    scene.setLightEffectsPreview(false);
    LightEffects::update(scene);
    EXPECT_EQ(component.effectValue, expected(0.0));

    // Play: the scene clock
    scene.setLightEffectsEditMode(false);
    LightEffects::update(scene);
    EXPECT_DOUBLE_EQ(scene.getLightEffectsTime(), 0.3);
    EXPECT_EQ(component.effectValue, expected(0.3));
}

}  // namespace LightEffectsTest_cpp
