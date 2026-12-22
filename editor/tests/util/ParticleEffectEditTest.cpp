// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The merge patch the Inspector's multi-edit sends to the other selected effects
// (ParticleEffectEdit::diff): applied to the effect it came from it gives the edited effect, a
// value set back to its default becomes a null, and applied to another effect it changes only
// what was edited. read(), which every edit of an effect starts from, refuses an inline effect that
// did not read as its scene loaded (#1136).

#include "util/ParticleEffectEdit.h"

#include "Scene.h"
#include "component/ParticleSystemComponent.h"
#include "particles/ParticleEffectCodec.h"
#include "support/EditorTestSupport.h"

#include <gtest/gtest.h>

namespace ParticleEffectEditTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::particles;

namespace {

    nlohmann::ordered_json patchOf(const ParticleEffectDocument& before, const ParticleEffectDocument& after){
        return ParticleEffectEdit::diff(ParticleEffectCodec::toKeyedJson(before), ParticleEffectCodec::toKeyedJson(after));
    }

}

TEST(ParticleEffectEdit, DiffTurnsBeforeIntoAfter){
    ParticleEffectDocument before;
    before.duration = 3.0f;
    before.noise.present = true;
    ParticleEffectDocument after = before;
    after.emission.rateOverTime = MinMaxCurve::twoConstants(4.0f, 9.0f);
    after.noise.present = false;                 // a module removed: null
    after.duration = 5.0f;                       // back to the default: null
    after.trails.present = true;
    after.trails.lifetime = MinMaxCurve(0.25f);

    const nlohmann::ordered_json patch = patchOf(before, after);
    EXPECT_TRUE(patch["duration"].is_null()) << patch.dump();
    EXPECT_TRUE(patch["modules"]["noise"].is_null()) << patch.dump();

    ParticleEffectDocument patched = before;
    std::vector<Diagnostic> diagnostics;
    ASSERT_TRUE(ParticleEffectCodec::applyMergePatch(patched, patch, diagnostics)) << ParticleEffectCodec::format(diagnostics);
    EXPECT_EQ(ParticleEffectCodec::write(patched), ParticleEffectCodec::write(after));
}

TEST(ParticleEffectEdit, DiffChangesOnlyTheEditOfAnotherEffect){
    ParticleEffectDocument shown;
    ParticleEffectDocument edited = shown;
    edited.main.startSpeed = MinMaxCurve(12.0f);

    ParticleEffectDocument other;
    other.maxParticles = 77;
    other.colorOverLifetime.present = true;
    ParticleEffectDocument expected = other;
    expected.main.startSpeed = MinMaxCurve(12.0f);

    std::vector<Diagnostic> diagnostics;
    ASSERT_TRUE(ParticleEffectCodec::applyMergePatch(other, patchOf(shown, edited), diagnostics)) << ParticleEffectCodec::format(diagnostics);
    EXPECT_EQ(ParticleEffectCodec::write(other), ParticleEffectCodec::write(expected));
}

TEST(ParticleEffectEdit, NoEditNoPatch){
    ParticleEffectDocument effect;
    effect.renderer.blend = ParticleBlend::Additive;
    EXPECT_TRUE(patchOf(effect, effect).empty());
}

TEST(ParticleEffectEdit, ArraysAreReplacedWhole){
    ParticleEffectDocument before;
    Burst burst;
    burst.count = MinMaxCurve(5.0f);
    before.emission.bursts = {burst, burst};
    ParticleEffectDocument after = before;
    after.emission.bursts.pop_back();

    const nlohmann::ordered_json patch = patchOf(before, after);
    ASSERT_TRUE(patch["modules"]["emission"]["bursts"].is_array()) << patch.dump();
    EXPECT_EQ(patch["modules"]["emission"]["bursts"].size(), 1u);
}

// #1136: a scene's inline effect that did not read is kept by the file (#1102) while the component
// holds the default effect. read() refuses it, so no edit starts from that default and writes it
// over the effect, and says why: the kept effect first, then the value that failed. Replaced whole,
// the effect is the component's own again and reads.
TEST(ParticleEffectEdit, ReadRefusesAnInlineEffectThatDidNotRead){
    const std::string authored =
        R"({"version": 1, "modules": [{"type": "main", "startSize": -1}, {"type": "emission", "rateOverTime": 7}]})";
    const std::string text = "formatVersion: 1\nid: 80\nname: Fx\nscene:\n  backgroundColor: [0, 0, 0, 1]\nsceneType: scene_3d\nmainCamera: 0\n"
                             "entities:\n  - type: Entity\n    entity: 1001\n    name: Explosion\n    components:\n      transform:\n        position: [0, 0, 0]\n"
                             "      particlesystem:\n        inlineEffect: '" + authored + "'\n";
    jasperengine::editor::test::DecodedScene decoded = jasperengine::editor::test::decodeSceneText(text);
    ASSERT_TRUE(decoded.scene);
    Scene* scene = decoded.scene->scene;
    ParticleEffectDocument document;
    std::vector<Diagnostic> diagnostics;
    EXPECT_FALSE(ParticleEffectEdit::read(scene, 1001, document, &diagnostics));
    ASSERT_GE(diagnostics.size(), 2u) << ParticleEffectCodec::format(diagnostics);
    EXPECT_EQ(diagnostics[0].code, "inline_effect_kept");
    EXPECT_FALSE(diagnostics[0].fix.empty());
    EXPECT_EQ(diagnostics[1].path, "main.startSize");
    EXPECT_EQ(diagnostics[1].message.rfind("must be within 0 and ", 0), 0u) << diagnostics[1].message;

    // the effect replaced whole (set as one value): read again
    ParticleSystemComponent& particles = scene->getComponent<ParticleSystemComponent>(1001);
    particles.inlineEffect.emission.rateOverTime = MinMaxCurve(7.0f);
    diagnostics.clear();
    EXPECT_TRUE(ParticleEffectEdit::read(scene, 1001, document, &diagnostics)) << ParticleEffectCodec::format(diagnostics);
    EXPECT_EQ(document.emission.rateOverTime.constant, 7.0f);
}

}  // namespace ParticleEffectEditTest_cpp
