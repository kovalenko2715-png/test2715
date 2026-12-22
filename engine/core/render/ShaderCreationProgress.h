// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef ShaderCreationProgress_h
#define ShaderCreationProgress_h

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace jasperengine {

    // What a player says while shaders are being created (spec S32): a slow driver (a software GL
    // in `deferred` mode creates one program a frame) can hold a loaded scene, and a Transition's
    // cover over it, for minutes. A run starts when something is pending and ends when nothing
    // is; a run longer than FIRST_LINE_S logs "creating shaders: N of M" at most every
    // LINE_INTERVAL_S, and one "shaders ready" line when it ends. A short run logs nothing.
    // M is what this run created plus what is pending now, so it grows while scenes still ask
    // for variants. Fed once a frame (ShaderPool::updateCreationProgress); time is given, so the
    // rules are tested without a clock.
    class ShaderCreationProgress {
    public:
        static constexpr double FIRST_LINE_S = 2.0;
        static constexpr double LINE_INTERVAL_S = 5.0;

        // the line to log now, or empty; createdShaders and cachedShaders (those of them the
        // compiled-shader cache gave) are running totals (GpuCreationStats)
        std::string update(double nowSeconds, size_t pendingShaders, size_t pendingPipelines, uint64_t createdShaders,
                           uint64_t cachedShaders = 0){
            const bool busy = pendingShaders > 0 || pendingPipelines > 0;
            // the running total starts again when the creation is set up again
            if (createdShaders < runStartCreated)
                runStartCreated = createdShaders;
            if (cachedShaders < runStartCached)
                runStartCached = cachedShaders;
            if (!running){
                if (!busy)
                    return std::string();
                running = true;
                logged = false;
                startSeconds = nowSeconds;
                // what this frame published before it was seen pending is not counted
                runStartCreated = createdShaders;
                runStartCached = cachedShaders;
            }
            created = createdShaders - runStartCreated;
            cached = cachedShaders - runStartCached;
            total = created + pendingShaders;
            seconds = nowSeconds - startSeconds;
            char line[160];
            if (!busy){
                running = false;
                if (!logged)
                    return std::string();
                const int length = std::snprintf(line, sizeof(line), "[gpu] shaders ready: %llu in %.0f s", (unsigned long long)created, seconds);
                if (cached > 0 && length > 0 && (size_t)length < sizeof(line))
                    std::snprintf(line + length, sizeof(line) - (size_t)length, " (%llu from the cache)", (unsigned long long)cached);
                return line;
            }
            if (seconds < FIRST_LINE_S || (logged && nowSeconds - lastLineSeconds < LINE_INTERVAL_S))
                return std::string();
            logged = true;
            lastLineSeconds = nowSeconds;
            int length = std::snprintf(line, sizeof(line), "[gpu] creating shaders: %llu of %llu (%.0f s)",
                                       (unsigned long long)created, (unsigned long long)total, seconds);
            if (pendingPipelines > 0 && length > 0 && (size_t)length < sizeof(line))
                std::snprintf(line + length, sizeof(line) - (size_t)length, "; %zu pipelines pending", pendingPipelines);
            return line;
        }

        // The separate, once-per-process cache summary uses its own counters. The worker may
        // have finished before update ever saw a pending program, leaving the bar's total at zero.
        bool takeCacheReport(uint64_t hits, uint64_t misses){
            if (cacheReported || running || (hits == 0 && misses == 0))
                return false;
            cacheReported = true;
            return true;
        }

        // the current run's (the last run's once nothing is pending; 0 before any)
        uint64_t getCreated() const { return created; }
        uint64_t getTotal() const { return total; }
        uint64_t getCached() const { return cached; }
        bool isRunning() const { return running; }

    private:
        bool running = false;
        bool logged = false;
        bool cacheReported = false;
        double startSeconds = 0.0;
        double lastLineSeconds = 0.0;
        uint64_t runStartCreated = 0;
        uint64_t runStartCached = 0;
        uint64_t cached = 0;
        uint64_t created = 0;
        uint64_t total = 0;
        double seconds = 0.0;
    };

}

#endif /* ShaderCreationProgress_h */
