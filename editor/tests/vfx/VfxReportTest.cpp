// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// VFX R93, R95, R97, R101, AC29: the effect report. It has every member R95 names, the same input
// gives the same bytes, state_hash follows the seed, the default sample times are the middle of
// equal shares of the run, analytic estimates follow R50 and the emitter's count curve, every
// result carries the cost-honesty text and the closing line, and a renderer plugged in through
// VfxPreviewSource gives the pixel checks their frames.

#include "util/QaChecks.h"
#include "vfx/VfxChecks.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxCompiled.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxLayerFields.h"
#include "vfx/VfxReport.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace VfxReportTest_cpp {

namespace fs = std::filesystem;
namespace vx = jasperengine::vfx;
namespace qa = jasperengine::editor::qa;
using namespace jasperengine::editor::vfxedit;

namespace {

    vx::VfxDocument reportFixture(const char* file){
        const fs::path path = fs::path(JASPER_TEST_REPO_DIR) / "tools/fixtures/vfx" / file;
        std::ifstream in(path, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        vx::VfxDocument doc;
        std::vector<vx::Issue> issues;
        EXPECT_TRUE(vx::VfxCodec::read(text, doc, issues)) << file;
        return doc;
    }

    VfxRunInputs reportInputs(const vx::VfxDocument& doc, uint32_t seed = 0){
        VfxRunInputs in;
        in.path = "Effects/test.vfx";
        in.document = doc;
        vx::compile(in.document, in.compiled, in.issues);
        in.seed = seed != 0 ? seed : doc.seed;
        return in;
    }

    // a one-shot of a 30-particle burst at 0.1 s (lifetime 1 s), its layer attached to impact
    vx::VfxDocument reportBurstDoc(){
        vx::VfxDocument doc;
        doc.duration = 2.0f;
        vx::Marker impact;
        impact.time = 0.25f;
        doc.markers.set("impact", impact);
        vx::Layer layer;
        layer.id = "sparks";
        layer.name = "Sparks";
        layer.type = vx::LayerType::Particles;
        layer.start.marker = "impact";
        layer.hasDuration = false;
        layer.inlineEmitter = {{"version", 1}, {"duration", 1}, {"looping", false}, {"maxParticles", 256}, {"simulationMode", "analytic"},
                               {"modules", vx::Json::array({{{"type", "main"}, {"startLifetime", 1}, {"startSpeed", 2}, {"startSize", 0.1}},
                                                            {{"type", "emission"}, {"rateOverTime", 0},
                                                             {"bursts", vx::Json::array({{{"time", 0.1}, {"count", 30}}})}}})}};
        doc.layers.set(layer.id, layer);
        return doc;
    }

    // a renderer that "draws" every time with a fixed coverage
    class ReportFakeSource : public VfxPreviewSource {
    public:
        int calls = 0;
        bool measure(const VfxPreviewRequest&, VfxRunInputs& inputs, std::string&) override {
            calls++;
            for (double t : inputs.times){
                VfxFrameStats f;
                f.time = t;
                f.width = 64;
                f.height = 36;
                f.composite.live = true;
                f.composite.coveragePixels = 400;
                f.composite.maxLuma = 0.7f;
                inputs.stats.push_back(f);
            }
            return true;
        }
    };

}

TEST(VfxReport, HasEveryMemberOfR95){
    const qa::Json report = buildVfxReport(reportInputs(reportFixture("reference_blast.vfx")));
    EXPECT_EQ(report["format"], "jasperengine.vfx-check");
    EXPECT_EQ(report["version"], 1);
    for (const char* member : {"verdict", "seed", "state_hash", "platform", "path", "duration", "loop", "frames", "times", "layers", "totals",
                               "timeline", "checks", "fixes", "thresholds", "guidance", "next"})
        EXPECT_TRUE(report.contains(member)) << member;
    const std::string verdict = report.value("verdict", "");
    EXPECT_TRUE(verdict == "PASS" || verdict == "WARN" || verdict == "FAIL") << verdict;
    EXPECT_EQ(report.value("state_hash", "").size(), 16u);
    EXPECT_EQ(report["frames"], 0);

    const vx::VfxDocument doc = reportFixture("reference_blast.vfx");
    ASSERT_EQ(report["layers"].size(), doc.layers.size());
    for (const qa::Json& layer : report["layers"]){
        for (const char* member : {"id", "name", "type", "active", "peak_particles", "peak_at", "draw_calls_est", "overdraw", "bounds", "textures", "cost"})
            EXPECT_TRUE(layer.contains(member)) << layer.value("id", "") << " has no " << member;
        EXPECT_EQ(layer["active"].size(), 2u);
        for (const char* member : {"avg_layers", "peak_layers", "peak_at"}) EXPECT_TRUE(layer["overdraw"].contains(member)) << member;
        EXPECT_EQ(layer["cost"]["method"], "estimate_from_bench_table");
        EXPECT_TRUE(layer["textures"].is_array());
        if (!layer["bounds"].is_null()){
            EXPECT_EQ(layer["bounds"]["min"].size(), 3u);
            EXPECT_EQ(layer["bounds"]["max"].size(), 3u);
        }
    }
    const qa::Json& totals = report["totals"];
    EXPECT_EQ(totals["cost"]["method"], "estimate_from_bench_table");
    EXPECT_EQ(totals["cost"]["note"], "estimate, not measured on a device");
    EXPECT_TRUE(totals["overdraw"].contains("peak_layers"));

    // about 32 samples of [t, live_layers, particles, coverage], in time order
    ASSERT_EQ(report["timeline"].size(), 32u);
    double last = -1.0;
    for (const qa::Json& sample : report["timeline"]){
        ASSERT_EQ(sample.size(), 4u);
        EXPECT_GT(sample[0].get<double>(), last);
        last = sample[0].get<double>();
    }
    EXPECT_EQ(report["checks"].size(), VfxChecks::checkIds().size());
    EXPECT_TRUE(report["fixes"].is_array());
    EXPECT_TRUE(report["thresholds"].contains("values"));
    EXPECT_TRUE(report["thresholds"].contains("changed"));

    // R97: the cost-honesty text and the closing line in every result
    const std::string guidance = report.value("guidance", "");
    EXPECT_NE(guidance.find("estimate, not measured on a device"), std::string::npos) << guidance;
    EXPECT_NE(guidance.find("A metric cannot judge the look"), std::string::npos) << guidance;
    EXPECT_TRUE(report["next"].is_string());
}

TEST(VfxReport, SameInputGivesTheSameBytes){
    for (const char* file : {"reference_slash.vfx", "reference_blast.vfx"}){
        const VfxRunInputs in = reportInputs(reportFixture(file));
        EXPECT_EQ(buildVfxReport(in).dump(), buildVfxReport(in).dump()) << file;
    }
    const VfxRunInputs burst = reportInputs(reportBurstDoc());
    EXPECT_EQ(buildVfxReport(burst).dump(), buildVfxReport(burst).dump());
}

TEST(VfxReport, StateHashFollowsTheSeed){
    const vx::VfxDocument doc = reportFixture("reference_blast.vfx");
    const std::string one = buildVfxReport(reportInputs(doc, 1)).value("state_hash", "");
    EXPECT_EQ(one, buildVfxReport(reportInputs(doc, 1)).value("state_hash", ""));
    EXPECT_NE(one, buildVfxReport(reportInputs(doc, 2)).value("state_hash", ""));
    EXPECT_EQ(buildVfxReport(reportInputs(doc, 7))["seed"], 7);

    // an emitter's own state, when the caller simulated it, is part of the hash
    VfxRunInputs simulated = reportInputs(doc, 1);
    simulated.emitterHashes["sparks"] = 42u;
    EXPECT_NE(one, buildVfxReport(simulated).value("state_hash", ""));
}

TEST(VfxReport, ResolveTimesSplitsTheRun){
    VfxPreviewRequest request;
    request.frames = 0;
    EXPECT_TRUE(resolveVfxTimes(request, 2.0).empty());

    request.frames = 1;
    const std::vector<double> one = resolveVfxTimes(request, 2.0);
    ASSERT_EQ(one.size(), 1u);
    EXPECT_NEAR(one[0], 1.0, 1e-9);

    request.frames = 6;
    const std::vector<double> six = resolveVfxTimes(request, 1.2);
    ASSERT_EQ(six.size(), 6u);
    for (size_t k = 0; k < six.size(); k++) EXPECT_NEAR(six[k], 1.2 * ((double)k + 0.5) / 6.0, 1e-3) << k;

    request.frames = 24;
    const std::vector<double> many = resolveVfxTimes(request, 2.4);
    ASSERT_EQ(many.size(), 24u);
    EXPECT_NEAR(many.front(), 0.05, 1e-9);
    EXPECT_NEAR(many.back(), 2.35, 1e-9);
    for (size_t k = 1; k < many.size(); k++) EXPECT_GT(many[k], many[k - 1]);

    // given times win
    request.times = {0.0, 0.3};
    EXPECT_EQ(resolveVfxTimes(request, 2.4), request.times);
}

TEST(VfxReport, ValidatesTheRequest){
    VfxPreviewRequest request;
    request.hasDocument = true;
    EXPECT_EQ(validateVfxRequest(request), "");
    request.frames = 25;
    EXPECT_NE(validateVfxRequest(request), "");
    request.frames = 6;
    request.platform = "console";
    EXPECT_NE(validateVfxRequest(request), "");
    request.platform = "web";
    request.failOn = "error";
    EXPECT_NE(validateVfxRequest(request), "");
    request.failOn = "warn";
    request.times = {-1.0};
    EXPECT_NE(validateVfxRequest(request), "");
    request.times.clear();
    request.hasDocument = false;
    EXPECT_NE(validateVfxRequest(request), "") << "neither a path nor a document";
}

TEST(VfxReport, DrawCallsFollowR50){
    const qa::Json report = buildVfxReport(reportInputs(reportFixture("reference_blast.vfx")));
    for (const qa::Json& layer : report["layers"]){
        const std::string type = layer.value("type", "");
        const int draws = layer.value("draw_calls_est", -1);
        if (type == "mesh" || type == "ribbon") {
            EXPECT_EQ(draws, 1) << layer.value("id", "");
        }
        if (type == "screen") {
            EXPECT_EQ(draws, 0) << layer.value("id", "") << ": the screen pass is shared";
        }
        if (type == "mesh") {
            EXPECT_TRUE(layer["peak_particles"].is_null());
        }
    }
    // the blast's Hit flashes: its draw is the screen pass, counted once in the totals
    EXPECT_GE(report["totals"].value("draw_calls_peak", 0), 1);
}

TEST(VfxReport, PeakParticlesFromTheCountCurve){
    const qa::Json report = buildVfxReport(reportInputs(reportBurstDoc()));
    ASSERT_EQ(report["layers"].size(), 1u);
    const qa::Json& sparks = report["layers"][0];
    // 30 particles born at impact (0.25 s) + 0.1 s, all alive until 1 s later
    EXPECT_EQ(sparks["peak_particles"], 30);
    EXPECT_NEAR(sparks.value("peak_at", 0.0), 0.35, 1e-3);
    EXPECT_NEAR(sparks["active"][0].get<double>(), 0.35, 1e-3);
    EXPECT_NEAR(sparks["active"][1].get<double>(), 1.35, 1e-3);
    EXPECT_EQ(sparks.value("draw_calls_est", 0), 1);
    EXPECT_EQ(report["totals"].value("particles_peak", 0), 30);
    // the timeline counts them while they live
    bool counted = false;
    for (const qa::Json& sample : report["timeline"]) counted = counted || sample[2].get<int>() == 30;
    EXPECT_TRUE(counted) << report["timeline"].dump();
}

TEST(VfxReport, ChangedThresholdsAndRoundsReachTheResult){
    VfxRunInputs in = reportInputs(vx::VfxDocument());
    in.qa.overdrawMobile = 6.0f;
    in.rounds["invisible"] = 2;
    const qa::Json report = buildVfxReport(in);
    ASSERT_EQ(report["thresholds"]["changed"].size(), 1u);
    EXPECT_EQ(report["thresholds"]["changed"][0]["key"], "vfx.qa.overdraw_mobile");
    // an empty effect fails invisible a third time in a row: stop fixing and report
    EXPECT_EQ(report.value("verdict", ""), "FAIL");
    for (const qa::Json& row : report["checks"]){
        if (row.value("id", "") == "invisible") {
            EXPECT_EQ(row.value("round", 0), 3);
        }
    }
    const std::string guidance = report.value("guidance", "");
    EXPECT_EQ(guidance.rfind("A check failed 3 times in a row", 0), 0u) << guidance;
    EXPECT_NE(guidance.find("A metric cannot judge the look"), std::string::npos);
}

TEST(VfxReport, RendererFramesReachThePixelChecks){
    VfxPreviewRequest request;
    request.hasDocument = true;
    request.document = reportFixture("reference_slash.vfx");
    request.frames = 0;
    ReportFakeSource source;
    qa::Json report;
    std::string error;
    // frames 0: the report only, the renderer is not asked
    ASSERT_TRUE(runVfxCheck(nullptr, request, report, error, &source)) << error;
    EXPECT_EQ(source.calls, 0);
    EXPECT_EQ(report["frames"], 0);
    for (const qa::Json& row : report["checks"]){
        if (row.value("id", "") == "invisible") {
            EXPECT_EQ(row.value("status", ""), "SKIP");
        }
    }

    request.frames = 4;
    ASSERT_TRUE(runVfxCheck(nullptr, request, report, error, &source)) << error;
    EXPECT_EQ(source.calls, 1);
    EXPECT_EQ(report["frames"], 4);
    EXPECT_EQ(report["times"].size(), 4u);
    ASSERT_TRUE(report.contains("frame_stats"));
    for (const qa::Json& row : report["checks"]){
        const std::string id = row.value("id", "");
        if (id == "invisible" || id == "blown_out") {
            EXPECT_EQ(row.value("status", ""), "PASS") << row.dump();
        }
    }

    // a wrong request is refused before anything runs
    request.frames = 30;
    EXPECT_FALSE(runVfxCheck(nullptr, request, report, error, &source));
    EXPECT_NE(error, "");
    EXPECT_EQ(source.calls, 1);
}

TEST(VfxReport, TextHasTheRowsAndTheHonestyLines){
    const qa::Json report = buildVfxReport(reportInputs(reportFixture("reference_slash.vfx")));
    const std::string text = vfxReportText("Effects/slash.vfx", report);
    EXPECT_EQ(text.rfind("Effects/slash.vfx: ", 0), 0u) << text;
    EXPECT_NE(text.find("invisible"), std::string::npos);
    EXPECT_NE(text.find("(estimate, not measured on a device)"), std::string::npos);
    EXPECT_NE(text.find("A metric cannot judge the look"), std::string::npos);
}

}  // namespace VfxReportTest_cpp
