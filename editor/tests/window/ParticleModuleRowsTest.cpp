// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The module rows' document operations (docs/specs/S91-effect-authoring.md R22): the marks of
// values that are not their defaults, Reset of a field and of a module, Copy Module, Paste Module
// and Paste Values, and the help links.

#include "window/ParticleModuleRows.h"

#include "particles/ParticleEffectCodec.h"
#include "particles/ParticleModules.h"

#include <gtest/gtest.h>

namespace ParticleModuleRowsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::particles;

// docs/specs/particle-limits-paths-skinned-shape.md R21, R23 (AC17): the instance limit's rows are
// the Main section's (the effect's own fields), Fallback Effect an asset field shown with Use
// Fallback; the Shape module's Follow Bone rows show with the Skinned Mesh Renderer shape
TEST(ParticleModuleRows, LimitAndSkinnedRowsAreInTheTables) {
    const StructDesc& effect = ParticleModules::documentFields();
    const FieldDesc* max = effect.find("maxInstances");
    const FieldDesc* when = effect.find("whenLimited");
    const FieldDesc* fallback = effect.find("fallbackEffect");
    ASSERT_TRUE(max && when && fallback);
    EXPECT_STREQ(max->label, "Max Instances");
    EXPECT_STREQ(when->label, "When Limited");
    EXPECT_STREQ(fallback->label, "Fallback Effect");
    EXPECT_TRUE(fallback->flags & FieldFlag_AssetPath);
    ParticleEffectDocument d;
    EXPECT_FALSE(fallback->visible(&d)) << "hidden until Use Fallback";
    d.maxInstances = 3;
    d.whenLimited = WhenLimited::UseFallback;
    EXPECT_TRUE(when->visible(&d));
    EXPECT_TRUE(fallback->visible(&d));
    EXPECT_EQ(particlerows::nonDefaultFields(d), (std::set<std::string>{"effect.maxInstances", "effect.whenLimited"}));

    const ModuleDesc& shape = ParticleModules::get(ModuleId::Shape);
    const FieldDesc* follow = shape.fields.find("followBone");
    const FieldDesc* strength = shape.fields.find("followBoneStrength");
    ASSERT_TRUE(follow && strength);
    EXPECT_STREQ(follow->label, "Follow Bone");
    EXPECT_FALSE(follow->visible(&d.shape));
    d.shape.shape = ShapeType::SkinnedMeshRenderer;
    EXPECT_TRUE(follow->visible(&d.shape));
    EXPECT_FALSE(strength->visible(&d.shape)) << "Strength with Follow Bone on";
    d.shape.followBone = true;
    EXPECT_TRUE(strength->visible(&d.shape));
    EXPECT_FALSE(shape.fields.find("position")->visible(&d.shape)) << "the skinned surface takes no shape transform";
}

TEST(ParticleModuleRows, OnlyValuesOffTheirDefaultsAreMarked) {
    ParticleEffectDocument d;
    EXPECT_TRUE(particlerows::nonDefaultFields(d).empty());
    d.duration = 2.0f;
    d.main.startSpeed = MinMaxCurve(12.0f);
    d.noise.present = true;          // a module added at its defaults marks nothing
    d.emission.enabled = false;      // a module's checkbox is not a field
    const std::set<std::string> marked = particlerows::nonDefaultFields(d);
    EXPECT_EQ(marked, (std::set<std::string>{"effect.duration", "main.startSpeed"}));
}

TEST(ParticleModuleRows, ResetPutsAFieldBack) {
    ParticleEffectDocument d;
    d.duration = 2.0f;
    d.main.startSpeed = MinMaxCurve(12.0f);
    d.main.gravityModifier = MinMaxCurve(1.0f);
    EXPECT_TRUE(particlerows::resetField(d, "main.startSpeed"));
    EXPECT_EQ(d.main.startSpeed, MinMaxCurve(5.0f));
    EXPECT_EQ(d.main.gravityModifier, MinMaxCurve(1.0f));
    EXPECT_TRUE(particlerows::resetField(d, "effect.duration"));
    EXPECT_FLOAT_EQ(d.duration, 5.0f);
    // already at its default, no such field, an absent module: nothing to do
    EXPECT_FALSE(particlerows::resetField(d, "effect.duration"));
    EXPECT_FALSE(particlerows::resetField(d, "main.startSpeeed"));
    EXPECT_FALSE(particlerows::resetField(d, "noise.strength"));
    EXPECT_FALSE(particlerows::resetField(d, "nonsense"));
}

TEST(ParticleModuleRows, ResetModuleKeepsItAndItsCheckbox) {
    ParticleEffectDocument d;
    d.noise.present = true;
    d.noise.enabled = false;
    d.noise.strength = MinMaxCurve(4.0f);
    d.noise.frequency = 2.0f;
    d.duration = 3.0f;
    ASSERT_TRUE(particlerows::resetModule(d, ModuleId::Noise));
    const ParticleEffectDocument defaults;
    EXPECT_TRUE(d.noise.present);
    EXPECT_FALSE(d.noise.enabled);
    EXPECT_EQ(d.noise.strength, defaults.noise.strength);
    EXPECT_FLOAT_EQ(d.noise.frequency, defaults.noise.frequency);
    // the rest of the effect untouched
    EXPECT_FLOAT_EQ(d.duration, 3.0f);
    EXPECT_FALSE(particlerows::resetModule(d, ModuleId::Noise));
    EXPECT_FALSE(particlerows::resetModule(d, ModuleId::Orbit));
}

TEST(ParticleModuleRows, CopyAndPasteAModule) {
    ParticleEffectDocument source;
    source.noise.present = true;
    source.noise.enabled = false;
    source.noise.strength = MinMaxCurve(4.0f);
    const std::string clip = particlerows::copyModule(source, ModuleId::Noise);
    const ModuleDesc* module = particlerows::clipboardModule(clip);
    ASSERT_NE(module, nullptr);
    EXPECT_EQ(module->id, ModuleId::Noise);
    EXPECT_EQ(particlerows::clipboardModule("plain text"), nullptr);
    EXPECT_EQ(particlerows::clipboardModule("{\"particleModule\": \"noize\", \"values\": {}}"), nullptr);

    // Paste Module adds the absent module as it was copied (its checkbox too)
    ParticleEffectDocument target;
    target.noise.frequency = 3.0f;   // not present: the module comes in as copied
    std::string error;
    ASSERT_TRUE(particlerows::pasteModule(target, clip, false, &error)) << error;
    EXPECT_TRUE(target.noise.present);
    EXPECT_FALSE(target.noise.enabled);
    EXPECT_EQ(target.noise.strength, MinMaxCurve(4.0f));
    EXPECT_FLOAT_EQ(target.noise.frequency, source.noise.frequency);

    // Paste Values keeps the target's checkbox, and needs the module there
    ParticleEffectDocument enabled;
    enabled.noise.present = true;
    enabled.noise.enabled = true;
    enabled.noise.scrollSpeed = MinMaxCurve(2.0f);
    ASSERT_TRUE(particlerows::pasteModule(enabled, clip, true, &error)) << error;
    EXPECT_TRUE(enabled.noise.enabled);
    EXPECT_EQ(enabled.noise.strength, MinMaxCurve(4.0f));
    EXPECT_EQ(enabled.noise.scrollSpeed, source.noise.scrollSpeed);
    ParticleEffectDocument without;
    EXPECT_FALSE(particlerows::pasteModule(without, clip, true, &error));
    EXPECT_NE(error.find("Noise"), std::string::npos) << error;
    EXPECT_FALSE(without.noise.present);
}

TEST(ParticleModuleRows, EveryModuleHasAHelpLink) {
    for (const ModuleDesc& module : ParticleModules::all()) {
        const std::string url = particlerows::moduleHelpUrl(module);
        EXPECT_EQ(url.rfind("https://github.com/Arakuma-Studio/JasperEngine/blob/main/docs/editor/particle-effect.md#", 0), 0u) << url;
    }
    EXPECT_EQ(particlerows::moduleHelpUrl(ParticleModules::get(ModuleId::LimitVelocity)),
              "https://github.com/Arakuma-Studio/JasperEngine/blob/main/docs/editor/particle-effect.md#limit-velocity-over-lifetime");
}

// review fix round 1 (M8, M9)
TEST(ParticleModuleRows, SubEmittersCopyTheirListAndMainResetsTheEffectsOwnFields) {
    ParticleEffectDocument source;
    source.subEmittersModule.present = true;
    SubEmitterEntry entry;
    entry.effect = "fx/child.particles";
    entry.emitCount = 4;
    source.subEmitters.push_back(entry);
    const std::string clip = particlerows::copyModule(source, ModuleId::SubEmitters);
    ParticleEffectDocument target;
    std::string error;
    ASSERT_TRUE(particlerows::pasteModule(target, clip, false, &error)) << error;
    ASSERT_EQ(target.subEmitters.size(), 1u);
    EXPECT_EQ(target.subEmitters[0].effect, "fx/child.particles");
    EXPECT_EQ(target.subEmitters[0].emitCount, 4);

    ParticleEffectDocument d;
    d.duration = 2.0f;
    d.looping = false;
    d.main.startSpeed = MinMaxCurve(9.0f);
    d.subEmitters.push_back(entry);
    ASSERT_TRUE(particlerows::resetModule(d, ModuleId::Main));
    EXPECT_FLOAT_EQ(d.duration, 5.0f);
    EXPECT_TRUE(d.looping);
    EXPECT_EQ(d.main.startSpeed, MinMaxCurve(5.0f));
    // the lists are not Main's
    EXPECT_EQ(d.subEmitters.size(), 1u);
}

TEST(ParticleModuleRows, OnlyEmitterTimeCurvesTakeThePlayhead) {
    EXPECT_TRUE(particlerows::curveOverEmitterTime("emission.rateOverTime", CurveDriver::NormalizedAge));
    EXPECT_TRUE(particlerows::curveOverEmitterTime("noise.scrollSpeed", CurveDriver::NormalizedAge));
    EXPECT_TRUE(particlerows::curveOverEmitterTime("emission.bursts[0].count", CurveDriver::NormalizedAge));
    EXPECT_FALSE(particlerows::curveOverEmitterTime("sizeOverLifetime.size", CurveDriver::NormalizedAge));
    EXPECT_FALSE(particlerows::curveOverEmitterTime("colorBySpeed.color", CurveDriver::Speed));
    EXPECT_TRUE(particlerows::curveOverEmitterTime("sizeOverLifetime.size", CurveDriver::EmitterTime));
}

}  // namespace ParticleModuleRowsTest_cpp
