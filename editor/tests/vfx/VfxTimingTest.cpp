// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R10, R64, R91: the analytic timing table of a Visual Effect. Every layer of the reference
// effects gets its resolved bar (markers applied) as its active window; a Particles layer's window
// runs from its emitter's first emission to its last particle's death, a layer duration stops its
// emission, and a looping emitter without one emits for ever with a finite tail.

#include "particles/ParticleEffect.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxDocumentOps.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxTiming.h"

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace VfxTimingTest_cpp {

namespace fs = std::filesystem;
namespace vx = jasperengine::vfx;
namespace px = jasperengine::particles;
using jasperengine::editor::vfxedit::VfxTiming;
using jasperengine::editor::vfxedit::VfxTimingRow;
using jasperengine::editor::vfxedit::VfxTimingTable;

namespace {

    std::string timingDescribe(const std::vector<vx::Issue>& issues){
        std::string text;
        for (const vx::Issue& i : issues)
            text += std::string(i.error ? "error " : "warning ") + i.code + " at " + i.path + ": " + i.message + "\n";
        return text;
    }

    vx::VfxDocument timingFixture(const char* file){
        const fs::path path = fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/vfx" / file;
        std::ifstream in(path, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        vx::VfxDocument doc;
        std::vector<vx::Issue> issues;
        EXPECT_TRUE(vx::VfxCodec::read(text, doc, issues)) << file << "\n" << timingDescribe(issues);
        return doc;
    }

    // one emitter in the .particles form: a rate or a burst, constant lifetime
    vx::Json timingEmitter(bool looping, float rate, float burstAt, float lifetime){
        vx::Json emission = {{"type", "emission"}, {"rateOverTime", rate}};
        if (burstAt >= 0.0f) emission["bursts"] = vx::Json::array({{{"time", burstAt}, {"count", 30}}});
        return {{"version", 1}, {"duration", 2}, {"looping", looping}, {"maxParticles", 1000}, {"simulationMode", "analytic"},
                {"modules", vx::Json::array({{{"type", "main"}, {"startLifetime", lifetime}, {"startSpeed", 0}, {"startSize", 0.2}}, emission})}};
    }

    vx::VfxDocument timingParticlesDoc(const vx::Json& emitter, float start, bool hasDuration, float duration){
        vx::VfxDocument doc;
        doc.duration = 2.0f;
        vx::Layer layer;
        layer.id = "s1";
        layer.name = "Sparks";
        layer.type = vx::LayerType::Particles;
        layer.start.seconds = start;
        layer.hasDuration = hasDuration;
        layer.duration = duration;
        layer.inlineEmitter = emitter;
        doc.layers.set(layer.id, layer);
        return doc;
    }

}

TEST(VfxTiming, ReferenceFixturesTimeEveryLayer){
    for (const char* file : {"reference_slash.vfx", "reference_blast.vfx"}){
        const vx::VfxDocument doc = timingFixture(file);
        const VfxTiming timing = VfxTimingTable::compute(doc);
        EXPECT_EQ(timing.rows.size(), doc.layers.size()) << file;
        EXPECT_FLOAT_EQ(timing.duration, doc.duration);
        EXPECT_GE(timing.span, doc.duration);
        for (const VfxTimingRow& row : timing.rows){
            const vx::Layer* layer = doc.layers.find(row.id);
            ASSERT_NE(layer, nullptr) << row.id;
            EXPECT_FLOAT_EQ(row.start, vx::resolveStart(doc, *layer)) << file << " " << row.id;
            EXPECT_FLOAT_EQ(row.end, vx::layerEnd(doc, *layer)) << file << " " << row.id;
            if (!row.particles){
                EXPECT_FLOAT_EQ(row.activeStart, row.start) << row.id;
                EXPECT_FLOAT_EQ(row.activeEnd, row.end) << row.id;
            }
            EXPECT_EQ(row.marker, layer->start.marker) << row.id;
            EXPECT_FALSE(row.markerMissing) << row.id;
        }
        const nlohmann::ordered_json json = VfxTimingTable::toJson(timing);
        ASSERT_EQ(json["rows"].size(), timing.rows.size());
        for (const nlohmann::ordered_json& row : json["rows"]){
            EXPECT_TRUE(row.contains("id"));
            EXPECT_TRUE(row["active"].is_array());
            EXPECT_EQ(row["active"].size(), 2u);
        }
    }

    // the blast's shockwave is attached to impact (0.1) + 0.02 and lasts 0.7
    const VfxTiming blast = VfxTimingTable::compute(timingFixture("reference_blast.vfx"));
    const VfxTimingRow* shockwave = blast.find("shockwave");
    ASSERT_NE(shockwave, nullptr);
    EXPECT_NEAR(shockwave->start, 0.12f, 1e-5f);
    EXPECT_NEAR(shockwave->end, 0.82f, 1e-5f);
    EXPECT_EQ(shockwave->marker, "impact");
    EXPECT_NEAR(shockwave->offset, 0.02f, 1e-6f);
    const nlohmann::ordered_json json = VfxTimingTable::toJson(blast);
    EXPECT_EQ(json["rows"][0]["marker"]["id"], "impact");
}

TEST(VfxTiming, ParticlesLayerHasEmissionWindowAndTail){
    // a rate over the emitter's 2 s, particles living 1 s, the layer starting at 0.25 s
    {
        const VfxTiming timing = VfxTimingTable::compute(timingParticlesDoc(timingEmitter(false, 100.0f, -1.0f, 1.0f), 0.25f, false, 1.0f));
        ASSERT_EQ(timing.rows.size(), 1u);
        const VfxTimingRow& row = timing.rows[0];
        ASSERT_TRUE(row.particles);
        ASSERT_FALSE(row.emitterMissing) << row.emitterError;
        EXPECT_TRUE(row.analytic);
        EXPECT_NEAR(row.emitStart, 0.25f, 1e-5f);
        EXPECT_NEAR(row.emitEnd, 2.25f, 1e-5f);
        EXPECT_NEAR(row.tail, 1.0f, 1e-5f);
        EXPECT_NEAR(row.activeStart, 0.25f, 1e-5f);
        EXPECT_NEAR(row.activeEnd, 3.25f, 1e-5f);
        EXPECT_GE(timing.span, 3.25f);
        ASSERT_EQ(row.emitterRows.size(), 1u);
        EXPECT_NEAR(row.emitterRows[0].end, 3.25f, 1e-5f) << "the emitter's own rows are in the clip's seconds";
    }
    // R10: a layer duration stops emission at that local time; the particles still live their life
    {
        const VfxTiming timing = VfxTimingTable::compute(timingParticlesDoc(timingEmitter(false, 100.0f, -1.0f, 1.0f), 0.25f, true, 0.5f));
        const VfxTimingRow& row = timing.rows[0];
        EXPECT_NEAR(row.end, 0.75f, 1e-5f);
        EXPECT_NEAR(row.emitEnd, 0.75f, 1e-5f);
        EXPECT_NEAR(row.activeEnd, 1.75f, 1e-5f);
        EXPECT_NEAR(row.tail, 1.0f, 1e-5f);
    }
    // bursts alone: the first emission is the burst's time
    {
        const VfxTiming timing = VfxTimingTable::compute(timingParticlesDoc(timingEmitter(false, 0.0f, 0.1f, 1.0f), 0.25f, false, 1.0f));
        const VfxTimingRow& row = timing.rows[0];
        EXPECT_NEAR(row.emitStart, 0.35f, 1e-5f);
        EXPECT_NEAR(row.emitEnd, 0.35f, 1e-5f);
        EXPECT_NEAR(row.activeEnd, 1.35f, 1e-5f);
        ASSERT_EQ(row.emitterRows.size(), 1u);
        ASSERT_EQ(row.emitterRows[0].bursts.size(), 1u);
        EXPECT_NEAR(row.emitterRows[0].bursts[0], 0.35f, 1e-5f);
    }
}

// R43, R59: one whole run, what a still, a hover strip and a bake's default range cover: a
// one-shot plays its particles' tail out past the duration; a loop is its duration
TEST(VfxTiming, RunEndIncludesAOneShotsTail){
    vx::VfxDocument doc = timingParticlesDoc(timingEmitter(false, 100.0f, -1.0f, 1.0f), 0.25f, false, 1.0f);
    EXPECT_NEAR(jasperengine::editor::vfxedit::vfxRunEnd(VfxTimingTable::compute(doc)), 3.25, 1e-5);
    doc.loop = true;
    EXPECT_NEAR(jasperengine::editor::vfxedit::vfxRunEnd(VfxTimingTable::compute(doc)), 2.0, 1e-5);
}

TEST(VfxTiming, LoopingEmitterEmitsForEverWithAFiniteTail){
    const VfxTiming timing = VfxTimingTable::compute(timingParticlesDoc(timingEmitter(true, 50.0f, -1.0f, 0.8f), 0.0f, false, 1.0f));
    const VfxTimingRow& row = timing.rows[0];
    EXPECT_TRUE(row.looping);
    EXPECT_TRUE(std::isinf(row.emitEnd));
    EXPECT_TRUE(std::isinf(row.activeEnd));
    EXPECT_NEAR(row.tail, 0.8f, 1e-5f);
    const nlohmann::ordered_json json = VfxTimingTable::toJson(timing);
    const nlohmann::ordered_json& particles = json["rows"][0]["particles"];
    EXPECT_TRUE(particles["emit"][1].is_null()) << particles.dump();
    EXPECT_TRUE(json["rows"][0]["active"][1].is_null());
    EXPECT_FALSE(particles["tail"].is_null());

    // the same emitter given a layer duration stops
    const VfxTiming stopped = VfxTimingTable::compute(timingParticlesDoc(timingEmitter(true, 50.0f, -1.0f, 0.8f), 0.0f, true, 1.0f));
    EXPECT_NEAR(stopped.rows[0].emitEnd, 1.0f, 1e-5f);
    EXPECT_NEAR(stopped.rows[0].activeEnd, 1.8f, 1e-5f);
}

TEST(VfxTiming, MissingEmitterAndAlwaysOnOccluder){
    vx::VfxDocument doc = timingParticlesDoc(vx::Json(), 0.2f, true, 0.5f);
    doc.layers.find("s1")->effect = "Effects/gone.particles";
    vx::Layer occluder;
    occluder.id = "o1";
    occluder.type = vx::LayerType::Occluder;
    occluder.order = 1;
    occluder.start.seconds = 0.5f;
    occluder.duration = 0.5f;
    doc.layers.set(occluder.id, occluder);

    const VfxTimingTable::Resolver none = [](const std::string&) -> const px::ParticleEffectDocument* { return nullptr; };
    const VfxTiming timing = VfxTimingTable::compute(doc, none);
    const VfxTimingRow* sparks = timing.find("s1");
    ASSERT_NE(sparks, nullptr);
    EXPECT_TRUE(sparks->emitterMissing);
    EXPECT_NE(sparks->emitterError.find("gone.particles"), std::string::npos) << sparks->emitterError;
    EXPECT_NEAR(sparks->activeStart, 0.2f, 1e-5f);
    EXPECT_NEAR(sparks->activeEnd, 0.7f, 1e-5f);
    EXPECT_EQ(VfxTimingTable::toJson(timing)["rows"][0]["particles"]["missing"], true);

    // Always On (its default) keeps an Occluder for the whole clip
    const VfxTimingRow* hider = timing.find("o1");
    ASSERT_NE(hider, nullptr);
    EXPECT_NEAR(hider->activeStart, 0.0f, 1e-6f);
    EXPECT_NEAR(hider->activeEnd, doc.duration, 1e-6f);
}

}  // namespace VfxTimingTest_cpp
