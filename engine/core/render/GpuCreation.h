// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef GpuCreation_h
#define GpuCreation_h

#include "Export.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace jasperengine {

    // How GPU programs and pipelines are created (spec S32): Project Settings > Graphics > Shader
    // Creation (the editor reflects it, S08), set by an exported game's main
    // (Engine::setShaderCreationSettings) and applied when the render system is set up
    struct ShaderCreationSettings {
        // off: every shader and pipeline is created at once, on the render thread, as before S32
        // (a change sets the creation up again)
        bool asyncCreation = true;
        // the render thread's share of finishing creations, per frame (one always finishes); and
        // of starting them where the render thread issues GL's compiles (one always starts)
        float mainThreadBudgetMs = 2.0f;
        // GL with a worker context: draw a new program and state once there before the frame uses
        // them, so the driver's first-draw compile happens on the worker. On by default since the
        // GPU campaign (NVIDIA GL: an 8 ms first-draw compile per new variant moved off the render
        // thread). The project's wish: the GPU quirks gl_no_warm_draws (GLES, until a device run)
        // and gl_no_worker_context (a software GL) take them away where they apply
        bool glWarmDraws = true;
        // a game replaying its shader warm-up list (ShaderWarmup) reports its scenes loaded only
        // once the list is ready, so the loading screen covers it
        bool holdFirstSceneForWarmup = true;
        // keep what the driver compiled (GL program binaries, the Vulkan pipeline cache) in the
        // cache directory, so the next launch on this device loads it instead of compiling (spec
        // S32 deviation 10). Off: every program is compiled from source, nothing is read or written
        // (a change sets the creation up again)
        bool cacheCompiledShaders = true;

        bool operator==(const ShaderCreationSettings& other) const {
            return asyncCreation == other.asyncCreation && mainThreadBudgetMs == other.mainThreadBudgetMs &&
                   glWarmDraws == other.glWarmDraws && holdFirstSceneForWarmup == other.holdFirstSceneForWarmup &&
                   cacheCompiledShaders == other.cacheCompiledShaders;
        }
        bool operator!=(const ShaderCreationSettings& other) const { return !(*this == other); }
    };

    enum class GpuCreationMode : uint8_t {
        Sync,           // asynchronous creation off (or forced)
        GlWorker,       // GL: a shared worker context compiles, links and warm-draws
        GlParallel,     // GL: KHR_parallel_shader_compile on the render context
        GlDeferred,     // GL: compile and link issued, the status read two frames later
        Thread,         // D3D11 shaders / Vulkan pipelines on a worker thread
        Metal           // Metal completion handlers
    };

    // "sync", "worker", "parallel", "deferred", "thread", "metal"
    JASPERENGINE_API const char* gpuCreationModeName(GpuCreationMode mode);

    struct GpuCreationStats {
        GpuCreationMode mode = GpuCreationMode::Sync;
        size_t pendingShaders = 0;
        size_t pendingPipelines = 0;
        size_t pendingWarmDraws = 0;
        uint64_t createdShaders = 0;        // published since setup (asynchronously or not)
        uint64_t createdPipelines = 0;
        uint64_t warmDraws = 0;             // warm draws the worker ran
        size_t internedPipelines = 0;       // SokolPipelineCache's shared pipelines
        double lastFrameMainMs = 0.0;       // the render thread's creation work in the last frame
        double maxMainMs = 0.0;             // the most of any frame since setup or resetMax
        double maxCreateMs = 0.0;           // the longest single creation (any thread)
        uint64_t cachedShaders = 0;         // programs loaded from the compiled-shader cache
        uint64_t cacheMisses = 0;           // programs compiled with the cache on (then saved to it)
        uint64_t cacheRejected = 0;         // cached programs the driver refused (compiled instead)
    };

    // The compiled-shader cache of this run (Cache Compiled Shaders): get_render_stats, the setup line
    struct ShaderCacheInfo {
        bool enabled = false;
        std::string reason;                 // why it is off ("" when on)
        uint64_t hits = 0;
        uint64_t misses = 0;
        uint64_t rejected = 0;
        size_t entries = 0;                 // files of this device's directory
        uint64_t bytes = 0;
        std::string path;
    };

    // The creation budget of a frame under a held screen transition cover (spec S32 deviation 8):
    // nothing under it is seen, so instead of the Main Thread Budget the creation gets
    // COVERED_CREATION_SHARE times the rest of the last frame (its raster, its scripts: a slow GPU's
    // frame is mostly raster, which would leave creation a sliver of it), at least
    // COVERED_CREATION_MIN_MS and at most COVERED_CREATION_MAX_MS (a frame stays well under the hang
    // watchdog's 3-5 s and Android's input timeout). With something drawn over the cover (Cover UI
    // off: the layer scenes, a spinner or tips; the debug overlay) it is COVERED_CREATION_SHOWN_MS,
    // so that keeps 60 fps
    constexpr double COVERED_CREATION_MIN_MS = 50.0;
    constexpr double COVERED_CREATION_MAX_MS = 500.0;
    constexpr double COVERED_CREATION_SHARE = 2.0;
    constexpr double COVERED_CREATION_SHOWN_MS = 16.0;

    // lastFrameMs: the last frame's length; lastCreationMs: its creation update's share of it
    inline double coveredCreationBudgetMs(double lastFrameMs, double lastCreationMs, bool drawnOver){
        if (drawnOver)
            return COVERED_CREATION_SHOWN_MS;
        const double otherMs = lastFrameMs > lastCreationMs ? lastFrameMs - lastCreationMs : 0.0;
        const double budget = COVERED_CREATION_SHARE * otherMs;
        return budget < COVERED_CREATION_MIN_MS ? COVERED_CREATION_MIN_MS : (budget > COVERED_CREATION_MAX_MS ? COVERED_CREATION_MAX_MS : budget);
    }

}

#endif /* GpuCreation_h */
