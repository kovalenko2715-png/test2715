// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The instance limit of an effect asset (docs/specs/particle-limits-paths-skinned-shape.md R1-R5,
// AC1-AC3): Max Instances counted per asset in a scene, Skip, Steal Oldest, Use Fallback down a
// chain, the chain's diagnostics, inline effects never counted.

#include "ParticleTestUtil.h"

#include "Engine.h"
#include "Scene.h"
#include "particles/ParticleModules.h"
#include "object/ParticleSystem.h"
#include "particles/ParticleEffectLibrary.h"
#include "subsystem/ParticleSubsystem.h"

#include <memory>
#include <string>
#include <vector>

namespace ParticleInstanceLimitTest_cpp {

using namespace particletest;

namespace {

    // a looping emitter that keeps particles alive: a live instance from its first tick
    ParticleEffectDocument looping(int maxInstances, WhenLimited whenLimited, const std::string& fallback = std::string()){
        ParticleEffectDocument d;
        d.tickRate = 30;
        d.looping = true;
        d.maxParticles = 64;
        d.main.startLifetime = MinMaxCurve(10.0f);
        d.main.startSpeed = MinMaxCurve(0.0f);
        d.emission.rateOverTime = MinMaxCurve(10.0f);
        d.shape.enabled = false;
        d.maxInstances = maxInstances;
        d.whenLimited = whenLimited;
        d.fallbackEffect = fallback;
        return d;
    }

    class ParticleInstanceLimitTest : public ::testing::Test {
    protected:
        Scene scene;
        std::shared_ptr<ParticleSubsystem> particles;
        std::vector<std::unique_ptr<ParticleSystem>> systems;

        void SetUp() override {
            ParticleEffectLibrary::clear();
            // the counts are the process's (every running scene's): each test starts from none
            ParticleSubsystem::resetInstanceCounters();
            particles = scene.getSystem<ParticleSubsystem>();
        }
        void TearDown() override {
            systems.clear();
            ParticleEffectLibrary::clear();
        }
        ParticleSystem& add(const std::string& effect, bool playOnAwake = false){
            systems.push_back(std::make_unique<ParticleSystem>(&scene));
            ParticleSystem& ps = *systems.back();
            ps.setPlayOnAwake(playOnAwake);
            ps.setSeed(1);
            if (!effect.empty()) ps.setEffect(effect);
            return ps;
        }
        void frames(int n){ for (int i = 0; i < n; i++) particles->update(1.0 / 30.0); }
        const ParticleInstanceStats* stats(const std::string& path){
            static std::vector<ParticleInstanceStats> all;
            all = particles->getInstanceStats();
            for (const ParticleInstanceStats& s : all){
                if (s.path == path) return &s;
            }
            return nullptr;
        }
    };

}

TEST(ParticleEffectCodecTest, InstanceLimitFields){
    ParticleEffectDocument d = looping(3, WhenLimited::UseFallback, "fx/lite.particles");
    const std::string text = ParticleEffectCodec::write(d);
    EXPECT_NE(text.find("\"maxInstances\": 3"), std::string::npos) << text;
    EXPECT_NE(text.find("\"whenLimited\": \"useFallback\""), std::string::npos) << text;
    EXPECT_NE(text.find("\"fallbackEffect\": \"fx/lite.particles\""), std::string::npos) << text;
    ParticleEffectDocument back;
    std::vector<Diagnostic> diagnostics;
    ASSERT_TRUE(ParticleEffectCodec::read(text, back, diagnostics)) << ParticleEffectCodec::format(diagnostics);
    EXPECT_EQ(back.maxInstances, 3);
    EXPECT_EQ(back.whenLimited, WhenLimited::UseFallback);
    EXPECT_EQ(back.fallbackEffect, "fx/lite.particles");

    // the defaults are left out: an old file reads as it was written
    const std::string plain = ParticleEffectCodec::write(ParticleEffectDocument());
    EXPECT_EQ(plain.find("maxInstances"), std::string::npos);
    EXPECT_EQ(plain.find("whenLimited"), std::string::npos);
    EXPECT_EQ(plain.find("fallbackEffect"), std::string::npos);

    // Use Fallback without a fallback (the Inspector's order: When Limited, then Fallback Effect):
    // the file it writes reads back, with fallback_missing at the field as a warning
    diagnostics.clear();
    ParticleEffectDocument missing = looping(2, WhenLimited::UseFallback);
    EXPECT_TRUE(ParticleEffectCodec::validate(missing, diagnostics)) << ParticleEffectCodec::format(diagnostics);
    bool found = false;
    for (const Diagnostic& diagnostic : diagnostics)
        found = found || (diagnostic.code == "fallback_missing" && diagnostic.path == "fallbackEffect" && !diagnostic.fix.empty() &&
                          diagnostic.severity == Diagnostic::Severity::Warning);
    EXPECT_TRUE(found) << ParticleEffectCodec::format(diagnostics);
    ParticleEffectDocument reread;
    diagnostics.clear();
    ASSERT_TRUE(ParticleEffectCodec::read(ParticleEffectCodec::write(missing), reread, diagnostics)) << ParticleEffectCodec::format(diagnostics);
    EXPECT_EQ(reread.whenLimited, WhenLimited::UseFallback);
    EXPECT_EQ(reread.maxInstances, 2);

    // a fallback set with another When Limited: fallback_unused
    diagnostics.clear();
    EXPECT_TRUE(ParticleEffectCodec::validate(looping(2, WhenLimited::Skip, "fx/lite.particles"), diagnostics));
    found = false;
    for (const Diagnostic& diagnostic : diagnostics) found = found || diagnostic.code == "fallback_unused";
    EXPECT_TRUE(found) << ParticleEffectCodec::format(diagnostics);

    // the fallback is an effect reference: renames and export follow it (R29)
    bool visited = false;
    ParticleEffectDocument withFallback = looping(2, WhenLimited::UseFallback, "fx/lite.particles");
    ParticleModules::visitAssets(withFallback, [&](std::string& path, std::string&, ParticleModules::AssetKind kind, const std::string& field){
        if (field == "fallbackEffect"){
            visited = path == "fx/lite.particles" && kind == ParticleModules::AssetKind::Effect;
            path = "fx/renamed.particles";
        }
    });
    EXPECT_TRUE(visited);
    EXPECT_EQ(withFallback.fallbackEffect, "fx/renamed.particles");

    // out of range names the field
    diagnostics.clear();
    ParticleEffectDocument many = looping(256, WhenLimited::Skip);
    EXPECT_FALSE(ParticleEffectCodec::validate(many, diagnostics));
    found = false;
    for (const Diagnostic& diagnostic : diagnostics) found = found || diagnostic.path == "maxInstances";
    EXPECT_TRUE(found) << ParticleEffectCodec::format(diagnostics);
}

TEST_F(ParticleInstanceLimitTest, SkipLeavesTheStartStopped){
    ParticleEffectLibrary::set("fx/boom.particles", looping(2, WhenLimited::Skip));
    ParticleSystem& a = add("fx/boom.particles");
    ParticleSystem& b = add("fx/boom.particles");
    ParticleSystem& c = add("fx/boom.particles");
    a.play();
    b.play();
    c.play();
    frames(3);
    EXPECT_TRUE(a.isPlaying());
    EXPECT_TRUE(b.isPlaying());
    EXPECT_FALSE(c.isPlaying()) << "a third start past Max Instances 2 is skipped";
    EXPECT_EQ(c.getParticleCount(), 0u);
    EXPECT_EQ(particles->getInstanceCount("fx/boom.particles"), 2u);
    EXPECT_EQ(c.getInstanceCount(), 2u);
    const ParticleInstanceStats* s = stats("fx/boom.particles");
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(s->live, 2u);
    EXPECT_EQ(s->maxInstances, 2);
    EXPECT_EQ(s->skipped, 1u);

    // one ends (stopped and cleared): the next start has room
    a.stop(true);
    frames(1);
    c.play();
    frames(1);
    EXPECT_TRUE(c.isPlaying());
    EXPECT_EQ(particles->getInstanceCount("fx/boom.particles"), 2u);
}

TEST_F(ParticleInstanceLimitTest, PlayOnAwakeIsAStart){
    ParticleEffectLibrary::set("fx/boom.particles", looping(2, WhenLimited::Skip));
    ParticleSystem& a = add("fx/boom.particles", true);
    ParticleSystem& b = add("fx/boom.particles", true);
    ParticleSystem& c = add("fx/boom.particles", true);
    frames(3);
    // in the component array's order (R30)
    EXPECT_TRUE(a.isPlaying());
    EXPECT_TRUE(b.isPlaying());
    EXPECT_FALSE(c.isPlaying());
    frames(10);
    EXPECT_FALSE(c.isPlaying()) << "a skipped Play On Awake does not try again every frame";
}

TEST_F(ParticleInstanceLimitTest, StealOldestStopsTheFirstAdmitted){
    ParticleEffectLibrary::set("fx/boom.particles", looping(2, WhenLimited::StealOldest));
    ParticleSystem& a = add("fx/boom.particles");
    ParticleSystem& b = add("fx/boom.particles");
    ParticleSystem& c = add("fx/boom.particles");
    a.play();
    frames(2);
    b.play();
    frames(2);
    ASSERT_GT(a.getParticleCount(), 0u);
    c.play();
    frames(1);
    EXPECT_FALSE(a.isPlaying()) << "the oldest instance gives way";
    EXPECT_EQ(a.getParticleCount(), 0u) << "stolen: stopped and cleared";
    EXPECT_TRUE(b.isPlaying());
    EXPECT_TRUE(c.isPlaying());
    EXPECT_EQ(particles->getInstanceCount("fx/boom.particles"), 2u);
    const ParticleInstanceStats* s = stats("fx/boom.particles");
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(s->stolen, 1u);

    // the next steal takes b, admitted before c
    a.play();
    frames(1);
    EXPECT_FALSE(b.isPlaying());
    EXPECT_TRUE(c.isPlaying());
    EXPECT_TRUE(a.isPlaying());
}

TEST_F(ParticleInstanceLimitTest, UseFallbackFollowsTheChain){
    ParticleEffectLibrary::set("fx/boom.particles", looping(2, WhenLimited::UseFallback, "fx/lite.particles"));
    ParticleEffectLibrary::set("fx/lite.particles", looping(1, WhenLimited::Skip));
    ParticleSystem& a = add("fx/boom.particles");
    ParticleSystem& b = add("fx/boom.particles");
    ParticleSystem& c = add("fx/boom.particles");
    ParticleSystem& d = add("fx/boom.particles");
    a.play();
    b.play();
    c.play();
    d.play();
    frames(2);
    EXPECT_TRUE(c.isPlaying()) << "the third plays the fallback";
    EXPECT_FALSE(d.isPlaying()) << "the fallback is full too and skips";
    ParticleSystemStats cs = particles->getStats(c.getEntity());
    EXPECT_EQ(cs.effectPlaying, "fx/lite.particles");
    EXPECT_TRUE(cs.fallback);
    EXPECT_EQ(particles->getInstanceCount("fx/boom.particles"), 2u);
    EXPECT_EQ(particles->getInstanceCount("fx/lite.particles"), 1u);
    EXPECT_EQ(c.getInstanceCount(), 1u) << "counted as an instance of what it plays";
    const ParticleInstanceStats* boom = stats("fx/boom.particles");
    ASSERT_NE(boom, nullptr);
    EXPECT_EQ(boom->fellBack, 2u);
    const ParticleInstanceStats* lite = stats("fx/lite.particles");
    ASSERT_NE(lite, nullptr);
    EXPECT_EQ(lite->skipped, 1u);

    // a later start with room plays the system's own effect again (R4)
    a.stop(true);
    c.stop(true);
    frames(1);
    c.play();
    frames(1);
    cs = particles->getStats(c.getEntity());
    EXPECT_EQ(cs.effectPlaying, "fx/boom.particles");
    EXPECT_FALSE(cs.fallback);
}

TEST_F(ParticleInstanceLimitTest, ACycleSkipsAndIsDiagnosed){
    ParticleEffectLibrary::set("fx/a.particles", looping(1, WhenLimited::UseFallback, "fx/b.particles"));
    ParticleEffectLibrary::set("fx/b.particles", looping(1, WhenLimited::UseFallback, "fx/a.particles"));
    ParticleSystem& first = add("fx/a.particles");
    ParticleSystem& second = add("fx/a.particles");
    ParticleSystem& third = add("fx/a.particles");
    first.play();
    second.play();
    third.play();
    frames(2);
    EXPECT_TRUE(first.isPlaying());
    EXPECT_TRUE(second.isPlaying()) << "a full: its fallback b has room";
    EXPECT_FALSE(third.isPlaying()) << "a and b full, b leads back to a: skipped, never a loop";

    const std::vector<Diagnostic> diagnostics =
        ParticleEffectLibrary::fallbackDiagnostics("fx/a.particles", *ParticleEffectLibrary::get("fx/a.particles").document);
    ASSERT_EQ(diagnostics.size(), 1u);
    EXPECT_EQ(diagnostics[0].code, "fallback_cycle");
    EXPECT_EQ(diagnostics[0].path, "fallbackEffect");
    EXPECT_EQ(diagnostics[0].severity, Diagnostic::Severity::Error);
    EXPECT_NE(diagnostics[0].fix.find("fallbackEffect"), std::string::npos);
}

TEST_F(ParticleInstanceLimitTest, FallbackDiagnostics){
    // a fallback file that cannot be read
    const ParticleEffectDocument d = looping(1, WhenLimited::UseFallback, "fx/none.particles");
    std::vector<Diagnostic> diagnostics = ParticleEffectLibrary::fallbackDiagnostics("fx/boom.particles", d);
    ASSERT_EQ(diagnostics.size(), 1u);
    EXPECT_EQ(diagnostics[0].code, "fallback_missing");
    EXPECT_EQ(diagnostics[0].severity, Diagnostic::Severity::Warning);
    EXPECT_EQ(diagnostics[0].path, "fallbackEffect");

    // a good chain says nothing; a limit without a fallback neither
    ParticleEffectLibrary::set("fx/lite.particles", looping(1, WhenLimited::Skip));
    EXPECT_TRUE(ParticleEffectLibrary::fallbackDiagnostics("fx/boom.particles", looping(1, WhenLimited::UseFallback, "fx/lite.particles")).empty());
    EXPECT_TRUE(ParticleEffectLibrary::fallbackDiagnostics("fx/boom.particles", looping(1, WhenLimited::Skip)).empty());

    // a missing fallback skips at run time
    ParticleEffectLibrary::set("fx/boom.particles", d);
    ParticleSystem& a = add("fx/boom.particles");
    ParticleSystem& b = add("fx/boom.particles");
    a.play();
    b.play();
    frames(1);
    EXPECT_TRUE(a.isPlaying());
    EXPECT_FALSE(b.isPlaying());
}

TEST_F(ParticleInstanceLimitTest, UseFallbackWithoutAFallbackSkips){
    ParticleEffectLibrary::set("fx/boom.particles", looping(1, WhenLimited::UseFallback));
    ParticleSystem& a = add("fx/boom.particles");
    ParticleSystem& b = add("fx/boom.particles");
    a.play();
    b.play();
    frames(1);
    EXPECT_TRUE(a.isPlaying());
    EXPECT_FALSE(b.isPlaying());
}

TEST_F(ParticleInstanceLimitTest, AFallbackThatDoesNotCompileSkips){
    // the fallback reads but does not compile (Analytic refuses the skinned shape): the start is
    // skipped, never played as the effect it stands in for past that one's cap (R3)
    ParticleEffectDocument broken = looping(0, WhenLimited::Skip);
    broken.simulationMode = SimulationMode::Analytic;
    broken.shape.enabled = true;
    broken.shape.shape = ShapeType::SkinnedMeshRenderer;
    ParticleEffectLibrary::set("fx/boom.particles", looping(2, WhenLimited::UseFallback, "fx/broken.particles"));
    ParticleEffectLibrary::set("fx/broken.particles", broken);
    ParticleSystem& a = add("fx/boom.particles");
    ParticleSystem& b = add("fx/boom.particles");
    ParticleSystem& c = add("fx/boom.particles");
    a.play();
    b.play();
    c.play();
    frames(2);
    EXPECT_FALSE(c.isPlaying());
    EXPECT_EQ(particles->getInstanceCount("fx/boom.particles"), 2u);
    EXPECT_EQ(particles->getInstanceCount("fx/broken.particles"), 0u);
    EXPECT_EQ(particles->getStats(c.getEntity()).effectPlaying, "fx/boom.particles") << "it stays on its own effect, stopped";
    bool said = false;
    for (const Diagnostic& d : ParticleEffectLibrary::fallbackDiagnostics("fx/boom.particles", *ParticleEffectLibrary::get("fx/boom.particles").document))
        said = said || (d.code == "fallback_missing" && d.message.find("does not compile") != std::string::npos);
    EXPECT_TRUE(said);
}

TEST_F(ParticleInstanceLimitTest, StealRunsTheStopAction){
    ParticleEffectDocument d = looping(1, WhenLimited::StealOldest);
    d.stopAction = StopAction::Disable;
    ParticleEffectLibrary::set("fx/boom.particles", d);
    ParticleSystem& a = add("fx/boom.particles");
    ParticleSystem& b = add("fx/boom.particles");
    a.play();
    frames(2);
    b.play();
    frames(2);
    EXPECT_FALSE(scene.isEntityActive(a.getEntity())) << "the stolen instance ended: its Stop Action (Disable) ran";
    EXPECT_TRUE(b.isPlaying());
}

TEST_F(ParticleInstanceLimitTest, CountersResetAtPlay){
    ParticleEffectLibrary::set("fx/boom.particles", looping(1, WhenLimited::Skip));
    ParticleSystem& a = add("fx/boom.particles");
    ParticleSystem& b = add("fx/boom.particles");
    a.play();
    b.play();
    frames(1);
    ASSERT_NE(stats("fx/boom.particles"), nullptr);
    EXPECT_EQ(stats("fx/boom.particles")->skipped, 1u);
    particles->resetForPlay();
    const ParticleInstanceStats* after = stats("fx/boom.particles");
    EXPECT_TRUE(after == nullptr || after->skipped == 0u) << "a Play starts with nothing counted";
}

TEST_F(ParticleInstanceLimitTest, CountedOverEveryRunningScene){
    // as Sound Events: a layered scene's instances count against the same asset (R2)
    ParticleEffectLibrary::set("fx/boom.particles", looping(2, WhenLimited::Skip));
    Scene layer;
    Engine::setScene(&scene);
    Engine::addSceneLayer(&layer);
    std::shared_ptr<ParticleSubsystem> layerParticles = layer.getSystem<ParticleSubsystem>();
    ParticleSystem& a = add("fx/boom.particles");
    ParticleSystem& b = add("fx/boom.particles");
    ParticleSystem c(&layer);
    c.setPlayOnAwake(false);
    c.setEffect("fx/boom.particles");
    a.play();
    b.play();
    c.play();
    frames(1);
    layerParticles->update(1.0 / 30.0);
    EXPECT_FALSE(c.isPlaying()) << "two play in the main scene: the layer's start is the third";
    EXPECT_EQ(layerParticles->getInstanceCount("fx/boom.particles"), 2u);
    a.stop(true);
    frames(1);
    c.play();
    EXPECT_TRUE(c.isPlaying());
    Engine::removeScene(&layer);
    Engine::removeScene(&scene);
}

TEST_F(ParticleInstanceLimitTest, InlineEffectsAreNotCounted){
    ParticleSystem& a = add(std::string());
    ParticleSystem& b = add(std::string());
    ParticleEffectDocument d = looping(1, WhenLimited::Skip);
    a.setEffectDocument(d);
    b.setEffectDocument(d);
    a.play();
    b.play();
    frames(2);
    EXPECT_TRUE(a.isPlaying());
    EXPECT_TRUE(b.isPlaying()) << "an inline effect's Max Instances does nothing (R2)";
    EXPECT_EQ(a.getInstanceCount(), 0u);
    bool warned = false;
    for (const Diagnostic& diagnostic : ParticleSubsystem::bindingDiagnostics(&scene, a.getEntity()))
        warned = warned || diagnostic.code == "instances_inline";
    EXPECT_TRUE(warned);
}

}
