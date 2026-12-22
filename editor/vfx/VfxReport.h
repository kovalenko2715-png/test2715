// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Contract (docs/specs/VFX-visual-effects.md R93, R95-R97, R101, AC29, AC35)
// - Purpose: the numeric half of previewing a Visual Effect: one request builder and one report for
//   the Designer's Checks, the Inspector, check --vfx and preview_vfx (R101, AC35), so they show the
//   same rows. Nothing here renders. A renderer measures pixels into VfxFrameStats (one per sampled
//   time) through VfxPreviewSource; without one, or with frames 0, the report is built from the
//   document alone and the checks that need pixels SKIP.
// - The flow: buildVfxRunInputs(request) reads and compiles the document, resolves the sample times,
//   the seed and the platform, and finds what the effect references that is missing, its bake and the
//   project's thresholds; a renderer fills `stats` (and, when it ran twice, the two runs' hashes);
//   buildVfxReport(inputs) makes the report. runVfxCheck does the three steps with the registered
//   source (vfxPreviewSource()).
// - Analytic estimates (no pixels): draw calls per layer kind (R50), overdraw from each layer's
//   evaluated bounds on a grid over the run's framing (a Particles layer: its analytic count of
//   billboards over its reach), peak particles from the emitter's analytic count curve, CPU cost from
//   a bench table, always labelled an estimate (R97).
// - Deterministic: the same inputs give the same report bytes. `state_hash` hashes the evaluated frame
//   states at the sampled times (the timeline's samples with frames 0) with the seed, and each
//   Particles layer's emitter state hash when the caller gives one.
// - Thread-safety: main thread (the default particle resolver reads ParticleEffectLibrary).

#pragma once

#include "util/QaChecks.h"
#include "vfx/VfxCompiled.h"
#include "vfx/VfxDocument.h"
#include "vfx/VfxEvaluator.h"
#include "vfx/VfxQaSettings.h"
#include "vfx/VfxTiming.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::vfxedit {

    // ---------------------------------------------------------------- what a renderer measures

    // a rectangle in a frame's pixels, x right and y down from the top left
    struct VfxScreenRect {
        bool empty = true;
        float minX = 0.0f, minY = 0.0f;
        float maxX = 0.0f, maxY = 0.0f;
    };

    // One layer (or the composite) in one frame. Pixels are of the frame the renderer drew (its
    // width x height); luma is of display values, 0 to 1.
    struct VfxLayerStats {
        std::string layer;              // the layer id ("" for the composite)
        bool live = false;              // the evaluator said it draws (or requests) at this time
        uint64_t coveragePixels = 0;    // pixels with alpha above zero (or a visible additive colour)
        float maxLuma = 0.0f;
        uint64_t clippedPixels = 0;     // covered pixels at display white (red, green and blue all 250 or more of 255)
        VfxScreenRect bounds;           // where it drew
        int64_t particles = -1;         // live particles (Particles layers), -1 when not known
    };

    // What a renderer measured at one sampled time
    struct VfxFrameStats {
        double time = 0.0;              // the sampled time, seconds of the clip
        int width = 0;                  // the frame's pixels
        int height = 0;
        VfxLayerStats composite;        // the whole effect
        std::vector<VfxLayerStats> layers;  // per layer when the request asked for layers; may be empty
    };

    // ---------------------------------------------------------------- the run

    // a file the effect references that is not there
    struct VfxMissingAsset {
        std::string layer;              // the layer id ("" for a marker's sound)
        std::string field;              // the field key ("effect" for a Particles layer's emitter, "sound" for a marker)
        std::string path;               // as the document names it
        std::string marker;             // the marker id, for "sound"
    };

    // the effect's Baked data (R44), when there is one
    struct VfxBakeInfo {
        bool exists = false;
        std::string path;               // the index, project-relative
        bool readable = true;
        std::string error;              // why the index does not read
        int width = 0;                  // the sheet's pixels
        int height = 0;
        int frames = 0;
        std::string recipe;             // the recipe hash the index records
        std::string currentRecipe;      // the document's recipe hash now ("" when the caller cannot tell)
        bool olderThanDocument = false; // the index was written before the document's last change
    };

    struct VfxRunInputs {
        std::string path;               // the .vfx, project-relative ("" for a document not saved): messages, fixes, rounds
        vfx::VfxDocument document;
        vfx::CompiledEffect compiled;   // compile(document)
        std::vector<vfx::Issue> issues; // compile's (validate()'s) findings
        uint32_t seed = 1;              // the run's seed (the request's, else the document's)
        std::string platform = "mobile";    // desktop, web, mobile
        std::vector<double> times;      // the sampled times, seconds of the clip
        // estimateVfx's timeline samples cover [0, sampleEnd]; <= 0: the duration (the report's
        // run). A still's busiest frame passes vfxRunEnd, so a one-shot's particle tail counts
        double sampleEnd = -1.0;
        // per time, in `times` order, what a renderer measured; empty: the report alone (frames 0, or
        // no renderer)
        std::vector<VfxFrameStats> stats;
        // a second run of the same request (the determinism pass): each run's hash; empty when not done
        std::string firstRunHash;
        std::string secondRunHash;
        // Particles layers' emitter state hash at the end of the run, by layer id, when the caller simulated them
        std::map<std::string, uint64_t> emitterHashes;
        std::vector<VfxMissingAsset> missingAssets;
        // the player modules the export ships (R38); unknown: module_off lists what the effect needs and PASSes (an export keeps them)
        bool modulesKnown = false;
        std::vector<std::string> modulesAvailable;
        // the target the effect draws over has scene depth (Soft Intersection reads it, R47)
        bool sceneDepth = true;
        VfxBakeInfo bake;
        VfxQaSettings qa;
        std::map<std::string, int> rounds;  // consecutive FAILs before this run, by check id
        // resolves a Particles layer's referenced .particles; empty: ParticleEffectLibrary
        VfxTimingTable::Resolver resolve;
    };

    // ---------------------------------------------------------------- the request (R93)

    struct VfxPreviewRequest {
        std::string path;               // a .vfx: absolute, project-relative or assets-relative
        bool hasDocument = false;       // check `document` instead of the file (an open document, a try)
        vfx::VfxDocument document;
        uint32_t seed = 0;              // 0: the document's
        std::vector<double> times;      // seconds of the clip; empty: `frames` spread over the run
        int frames = 6;                 // 0 to MAX_FRAMES; 0: the report only
        std::string view = "three_quarter";     // front, side, top, three_quarter
        std::string background = "dark";        // dark, light, checker, sky, plates
        std::string look;               // a Look id; "" the document's preview.look
        std::string platform = "mobile";        // desktop, web, mobile
        bool layers = false;            // one row per layer as well as the composite
        bool overdrawMap = false;
        std::string failOn;             // "", fail or warn
        int cellSize = 192;
        bool sceneDepth = true;
        bool modulesKnown = false;
        std::vector<std::string> modulesAvailable;
        // the thresholds; buildVfxRunInputs takes the project's when it has a project
        VfxQaSettings qa;
        std::map<std::string, int> rounds;

        static constexpr int MAX_FRAMES = 24;
    };

    // The interface a renderer implements (D11's VfxPreviewRender): measures `inputs.times` of
    // `inputs.document` as `request` says (its view, background, look, layers), with inputs.seed.
    // Fills inputs.stats with one VfxFrameStats per time, in order; may fill firstRunHash and
    // secondRunHash (a second run made for determinism) and emitterHashes. False with `error` when it
    // could not render; the caller then reports nothing. An error starting `not_ready:` means a
    // shader, pipeline or texture is still being made: nothing is wrong, call again on a later
    // frame. Main thread; it may take several frames' work but returns when done (an asynchronous
    // renderer calls buildVfxRunInputs, fills stats and calls buildVfxReport itself).
    class VfxPreviewSource {
    public:
        virtual ~VfxPreviewSource() = default;
        virtual bool measure(const VfxPreviewRequest& request, VfxRunInputs& inputs, std::string& error) = 0;
    };

    // the renderer runVfxCheck uses (null: none; frames above 0 then give the report only)
    void setVfxPreviewSource(VfxPreviewSource* source);
    VfxPreviewSource* vfxPreviewSource();

    // the consecutive FAILs of each check per effect in this session (scope: the effect's path)
    qa::FailRounds& vfxFailRounds();

    // a mistake in the request (frames or times out of range, an unknown platform or fail_on), else ""
    std::string validateVfxRequest(const VfxPreviewRequest& request);
    // The sample times: the request's times; else the middle of each of `frames` equal shares of the
    // run [0, runSeconds] (frames 0: none)
    std::vector<double> resolveVfxTimes(const VfxPreviewRequest& request, double runSeconds);

    // The single request builder (R101): reads (or takes) the document and compiles it, and fills the
    // seed, times, platform, missing assets, bake, thresholds and rounds. `project` may be null (no
    // file checks, default thresholds). False with `error` when the request is wrong or the document
    // does not read.
    bool buildVfxRunInputs(Project* project, const VfxPreviewRequest& request, VfxRunInputs& out, std::string& error);

    // ---------------------------------------------------------------- the analytic estimates

    struct VfxLayerEstimate {
        std::string id;
        std::string name;
        vfx::LayerType type = vfx::LayerType::Ribbon;
        int32_t index = -1;             // CompiledEffect::layers index, -1 when not compiled
        bool enabled = true;
        bool screenSpace = false;
        float activeStart = 0.0f;
        float activeEnd = 0.0f;         // infinite: for ever
        uint32_t drawCalls = 0;         // R50, while live
        std::vector<std::string> textures;
        double avgLayers = 0.0;         // the layer's own overdraw at its densest sample
        double peakLayers = 0.0;
        double peakAt = 0.0;
        vfx::VfxBounds bounds;          // world, over the run (empty for screen-space kinds)
        uint32_t ribbonVertices = 0;
        double cpuMs = 0.0;             // estimate

        // Particles
        bool particles = false;
        bool emitterRead = false;
        std::string emitterError;
        bool simulated = false;         // Simulated mode: a seek re-simulates (D3)
        bool looping = false;
        uint32_t maxParticles = 0;
        uint32_t emitters = 0;          // the emitter and its sub-emitter children
        bool subEmitters = false;
        bool noise = false;
        double ticksPerSecond = 30.0;
        double peakParticles = 0.0;     // the analytic count, capped at Max Particles
        double uncappedPeak = 0.0;      // the same without the cap
        double peakParticlesAt = 0.0;
    };

    struct VfxSample {
        double t = 0.0;
        uint32_t liveLayers = 0;
        double particles = 0.0;
        double coverage = 0.0;          // analytic % of the framed view covered
        uint32_t drawCalls = 0;
        double avgLayers = 0.0;
        double peakLayers = 0.0;
    };

    struct VfxEstimates {
        VfxTiming timing;
        std::vector<VfxLayerEstimate> layers;   // draw order
        std::vector<VfxSample> samples;         // the timeline, about 32 samples over the run
        vfx::VfxBounds bounds;                  // the world layers over the run
        double avgLayers = 0.0;
        double peakLayers = 0.0;
        double overdrawAt = 0.0;
        std::string overdrawLayer;              // the layer that adds most at the peak
        uint32_t drawCallsPeak = 0;
        double drawCallsAt = 0.0;
        double particlesPeak = 0.0;
        double particlesAt = 0.0;
        uint32_t livePeak = 0;
        // CPU a frame, estimates (ms)
        double evalMs = 0.0;
        double ribbonMs = 0.0;
        double prepMs = 0.0;
        double particlesMs = 0.0;
        double cpuMs = 0.0;
        std::string stateHash;
    };

    // the analytic estimates of a run (the report's and the checks' numbers)
    VfxEstimates estimateVfx(const VfxRunInputs& inputs);

    // ---------------------------------------------------------------- the report (R95)

    // {format: "jasperengine.vfx-check", version, verdict, seed, state_hash, platform, path, duration,
    // loop, frames, times, layers: [{id, name, type, active, peak_particles, peak_at, draw_calls_est,
    // overdraw, bounds, textures, cost}], totals, timeline: [[t, live_layers, particles, coverage]],
    // checks, fixes: [{check, path, op}], thresholds {values, changed}, guidance, next}
    qa::Json buildVfxReport(const VfxRunInputs& inputs);

    // build, measure with `source` (null: vfxPreviewSource()) when there are times, report. False
    // with `error` when the request is wrong, the document does not read or the renderer failed.
    bool runVfxCheck(Project* project, const VfxPreviewRequest& request, qa::Json& report, std::string& error, VfxPreviewSource* source = nullptr);

    // the report as text: a head line, then one line per row ("FAIL id: <measured>. <limited_by> <fix_hint>"),
    // the cost line and the guidance
    std::string vfxReportText(const std::string& scope, const qa::Json& report);

}
