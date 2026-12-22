// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// je-bench-vfx: the Visual Effects budget vfx_ref_20 (docs/specs/VFX-visual-effects.md R54, AC13;
// docs/perf/vfx.md).
//
//   je-bench-vfx [--json <file>] [--frames <n>] [--count-allocs]
//
// 20 instances, 10 of tools/fixtures/vfx/reference_slash.vfx and 10 of reference_blast.vfx, looping,
// in view, Live, Screen Effects on, their start times spread evenly over each effect's duration so
// every phase is live in every frame. Each frame steps all 20 by 1/60 s through VfxInstance::update
// (the clock, vfx::evaluate, marker crossings, the Screen requests, the emitters and the draw
// preparation) and, apart, vfx::evaluate alone on the same times. No GPU: update() prepares draws on
// the CPU; the GPU objects are made by a draw, which this bench never issues. Reports the mean, the
// median and the p95 of a frame, in milliseconds, and with --count-allocs the heap allocations of the
// steady-state frames (AC12: 0). tools/perf/check_bench.py reads the JSON (no budget until R54's
// first figures are recorded in tools/perf/bench-thresholds.json).

#include "BenchUtil.h"
#include "AllocationCounter.h"
#include "JobsTestSystem.h"

#include "Engine.h"
#include "jobs/JobSystem.h"
#include "math/Matrix4.h"
#include "vfx/VfxCodec.h"
#include "vfx/VfxEffectAsset.h"
#include "vfx/VfxEvaluator.h"
#include "vfx/VfxInstance.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

using namespace jasperengine;

namespace {

    constexpr double kVfxBenchStep = 1.0 / 60.0;
    constexpr int kVfxBenchPerEffect = 10;

    std::shared_ptr<vfx::VfxEffectAsset> vfxBenchLoad(const char* file){
        const std::string path = std::string(JASPER_TEST_REPO_DIR) + "/tools/fixtures/vfx/" + file;
        std::ifstream in(path, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        vfx::VfxDocument doc;
        std::vector<vfx::Issue> issues;
        if (text.empty() || !vfx::VfxCodec::read(text, doc, issues)){
            std::fprintf(stderr, "cannot read %s\n", path.c_str());
            for (const vfx::Issue& issue : issues)
                std::fprintf(stderr, "  %s %s: %s\n", issue.code.c_str(), issue.path.c_str(), issue.message.c_str());
            std::exit(1);
        }
        return vfx::VfxEffectAsset::fromDocument(doc);
    }

    struct VfxBenchInstance {
        std::unique_ptr<vfx::VfxInstance> instance;
        std::shared_ptr<vfx::VfxEffectAsset> effect;
        vfx::FrameState evaluated;
        Matrix4 transform;
    };

    struct VfxBenchScene {
        std::vector<VfxBenchInstance> instances;
        vfx::VfxUpdate step;

        VfxBenchScene(){
            const std::shared_ptr<vfx::VfxEffectAsset> slash = vfxBenchLoad("reference_slash.vfx");
            const std::shared_ptr<vfx::VfxEffectAsset> blast = vfxBenchLoad("reference_blast.vfx");
            int column = 0;
            for (const std::shared_ptr<vfx::VfxEffectAsset>& effect : {slash, blast}){
                const double duration = std::max(0.001, (double)effect->compiled().duration);
                for (int i = 0; i < kVfxBenchPerEffect; i++){
                    VfxBenchInstance entry;
                    entry.effect = effect;
                    entry.instance = vfx::VfxInstance::create();
                    entry.instance->setEffect(effect);
                    entry.instance->setLoop(vfx::LoopMode::On);
                    entry.instance->setRenderMode(vfx::RenderMode::Live);
                    // a row of instances in front of the default camera (z = 10, looking down -z)
                    entry.transform = Matrix4::translateMatrix((float)(column - kVfxBenchPerEffect) * 0.6f, 0.0f, 0.0f);
                    entry.instance->setTransform(entry.transform);
                    entry.instance->setTime(duration * (double)i / (double)kVfxBenchPerEffect);
                    vfx::prepareFrameState(effect->compiled(), entry.evaluated);
                    instances.push_back(std::move(entry));
                    column++;
                }
            }
            step.dt = kVfxBenchStep;
            step.visible = true;
            step.screenEffects = true;
            step.submitScreen = true;
        }

        void frame(){
            for (VfxBenchInstance& entry : instances)
                entry.instance->update(step);
        }

        // vfx::evaluate alone, at each instance's current time
        void evaluateOnly(){
            for (VfxBenchInstance& entry : instances){
                vfx::EvalContext context;
                context.time = (float)entry.instance->time();
                context.loop = 1;
                context.seed = entry.instance->seed();
                context.transform = entry.transform;
                vfx::evaluate(entry.effect->compiled(), context, entry.evaluated);
            }
        }

        uint32_t particles() const{
            uint32_t n = 0;
            for (const VfxBenchInstance& entry : instances)
                n += entry.instance->particleCount();
            return n;
        }

        uint32_t liveLayers() const{
            uint32_t n = 0;
            for (const VfxBenchInstance& entry : instances)
                n += entry.instance->frame().totals.liveLayers;
            return n;
        }
    };

    struct VfxBenchTimes {
        double mean = 0.0;
        double median = 0.0;
        double p95 = 0.0;
    };

    template <typename Work>
    VfxBenchTimes vfxBenchMeasure(int frames, Work&& work){
        std::vector<double> samples;
        samples.reserve((size_t)frames);
        for (int i = 0; i < frames; i++){
            const auto start = bench::Clock::now();
            work();
            samples.push_back(bench::secondsSince(start) * 1000.0);
        }
        VfxBenchTimes times;
        times.mean = std::accumulate(samples.begin(), samples.end(), 0.0) / (double)std::max(1, frames);
        times.median = bench::percentile(samples, 0.5);
        times.p95 = bench::percentile(samples, 0.95);
        return times;
    }

}

int main(int argc, char** argv){
    bool countAllocs = false;
    int frames = 600;
    for (int i = 1; i < argc; i++){
        const std::string arg = argv[i];
        if (arg == "--count-allocs")
            countAllocs = true;
        else if (arg == "--frames" && i + 1 < argc)
            frames = std::max(10, std::atoi(argv[++i]));
    }
    Engine::systemInit(argc, argv, new testsupport::JobsTestSystem());
    std::printf("je-bench-vfx: vfx_ref_20, %d frames at 60 Hz\n", frames);
    bench::Results results("je-bench-vfx");

    VfxBenchScene scene;
    // to the steady state: every emitter has spawned and every ribbon window has grown (one
    // longest duration and then some)
    for (int i = 0; i < 180; i++) scene.frame();
    results.add("vfx_ref_20_instances", (double)scene.instances.size(), "instances");
    results.add("vfx_ref_20_particles", scene.particles(), "particles");
    results.add("vfx_ref_20_live_layers", scene.liveLayers(), "layers");

    const VfxBenchTimes update = vfxBenchMeasure(frames, [&](){ scene.frame(); });
    results.add("vfx_ref_20_update_mean_ms", update.mean, "ms");
    results.add("vfx_ref_20_update_median_ms", update.median, "ms");
    results.add("vfx_ref_20_update_p95_ms", update.p95, "ms");

    const VfxBenchTimes evaluation = vfxBenchMeasure(frames, [&](){ scene.evaluateOnly(); });
    results.add("vfx_ref_20_evaluate_mean_ms", evaluation.mean, "ms");
    results.add("vfx_ref_20_evaluate_p95_ms", evaluation.p95, "ms");
    // what update() adds to the evaluation: the clock, the emitters and the draw preparation
    results.add("vfx_ref_20_prepare_mean_ms", std::max(0.0, update.mean - evaluation.mean), "ms");

    if (countAllocs){
        if (!testsupport::countsAllocations()){
            std::fprintf(stderr, "--count-allocs: this build cannot count allocations\n");
            return 1;
        }
        testsupport::AllocationCountScope scope;
        for (int i = 0; i < frames; i++) scene.frame();
        results.add("steady_state_allocations", (double)scope.count(), "allocations");
    }

    const char* path = bench::jsonPath(argc, argv, "je-bench-vfx.json");
    if (!results.write(path)){
        std::fprintf(stderr, "cannot write %s\n", path);
        return 1;
    }
    std::printf("wrote %s\n", path);
    jobs::shutdown();
    return 0;
}
