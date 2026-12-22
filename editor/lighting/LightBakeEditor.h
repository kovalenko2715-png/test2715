// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef LIGHTBAKEEDITOR_H
#define LIGHTBAKEEDITOR_H

// The editor's side of a scene's bake (docs/specs/S105-baked-dynamic-lighting.md R18, R25-R30, R72,
// R86), modelled on the NavMesh bake (NavigationEditor):
// - start() refuses up front what cannot bake (Play, no contributor, a light without a range, a full
//   atlas), snapshots the scene on the main thread (LightBakeCollector) and bakes on the Background
//   lane; the editor keeps drawing;
// - update() (every frame) lands a finished bake: the .lightbake written through
//   cook::writeLightBake at the scene's reference, else at
//   assets/<scene dir>/<SceneName>/LightBake-<SceneName>.lightbake, imported for its GUID, the
//   scene's bakedLighting reference set and the scene marked modified. Not an undo step;
// - the scene keeps its previous bake until one succeeds: a cancelled or failed bake changes nothing
//   on disk or in the scene. A failed bake logs one Console error and a successful one one line;
//   either result is kept for the session (lastResult);
// - staleness: at most once a second (and on demand) every Mixed light is compared with the bake
//   (computeLightBakeStaleness); the build reads it through cook::setUnbakedLightsProvider.
// A window and an MCP tool drive bakes through start / cancel / progress / lastResult, and read
// bakedData, staleness and findings. Main thread only.

#include "lighting/LightBaker.h"
#include "lighting/LightBakeFindings.h"
#include "lighting/LightBakeStaleness.h"
#include "math/AABB.h"
#include "mcp/JobEstimate.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace jasperengine {
    class Scene;
}

namespace jasperengine::editor {

    class Project;
    struct SceneProject;

    // bake_lighting's mode (R25)
    enum class LightBakeRunMode : uint8_t {
        DIRTY,  // re-trace the stale lights when only lights changed, else a full bake
        FULL,
        CLEAR   // remove the scene's .lightbake and its reference
    };
    const char* lightBakeRunModeName(LightBakeRunMode mode);   // "dirty", "full", "clear"

    // Bytes the bake holds in memory per platform family (R28, R59)
    struct LightBakeMemory {
        uint64_t desktop = 0;
        uint64_t mobile = 0;
        uint64_t web = 0;
    };

    // How a bake ended (R28's report): refused, cancelled, failed or landed
    struct LightBakeOutcome {
        bool ok = false;
        bool cancelled = false;
        // "" when ok; else "no_scene", "playing", "no_contributors", "invalid_input", "atlas_full",
        // "cancelled", "bake_failed", "save_failed", "scene_closed"
        std::string errorCode;
        std::string error;              // what went wrong and the fix
        LightBakeRunMode mode = LightBakeRunMode::DIRTY;
        LightBakeQuality quality = LightBakeQuality::FINAL;
        std::string ran;                // "full", "dirty" or "clear"
        std::string reason;             // why that ran (R25)
        LightBakeReport report;         // the baker's numbers (lights, texels, pages, rays, seconds per phase)
        LightBakeFindingsData findings; // the baker's facts (overflows, UV problems, atlas_full)
        LightBakeMemory memory;
        uint64_t diskBytes = 0;
        double seconds = 0.0;           // from start to landing
        std::string file;               // the .lightbake, assets-relative
        mcp::JobEstimate estimate;      // given at start
        // docs/specs/baked-probes-and-indirect.md R54: each reflection probe captured, its cube texture
        struct ReflectionFile {
            Entity entity = NULL_ENTITY;
            int resolution = 0;
            std::string file;           // assets-relative
            uint64_t bytes = 0;
        };
        std::vector<ReflectionFile> reflectionFiles;
    };

    struct LightBakeProgress {
        std::string title;              // "Bake lighting of '<scene>'" (the status bar's line)
        LightBakePhase phase = LightBakePhase::COLLECT;
        float phaseFraction = 0.0f;
        float fraction = 0.0f;          // of the whole bake, 0..1
        double elapsed = 0.0;
        double remaining = 0.0;         // from the estimate early, the progress late
        mcp::JobEstimate estimate;
    };

    class LightBakeEditor {
    public:
        using DoneFn = std::function<void(const LightBakeOutcome& outcome)>;

        struct StartOptions {
            LightBakeRunMode mode = LightBakeRunMode::DIRTY;
            LightBakeQuality quality = LightBakeQuality::FINAL;
            DoneFn onDone;              // on the main thread, once it ended (landed, failed or cancelled)
            // docs/specs/baked-probes-and-indirect.md R31: capture the Baked Reflection Probes (false
            // keeps each one's previous capture), or capture them alone keeping the rest of the bake
            bool reflectionProbes = true;
            bool reflectionProbesOnly = false;
            // R18: how long a start waits for its contributors to finish loading before it fails
            double readyTimeoutSeconds = 120.0;
        };

        static LightBakeEditor& get();

        // Starts a bake of the scene. False when refused up front: `refused` (optional) gets the
        // outcome, which is logged and kept as the scene's last result; onDone does not run. A
        // start while the scene bakes waits for that bake (onDone added). CLEAR runs at once and
        // calls onDone before returning. `estimate` (optional) gets the time estimate (S99 R13); the
        // editor records the measured time in the job history itself
        bool start(Project* project, uint32_t sceneId, StartOptions options, LightBakeOutcome* refused = nullptr,
                   mcp::JobEstimate* estimate = nullptr);
        // Asks the scene's bake to stop: it lands as cancelled and changes nothing (also when the
        // baker had finished but its result had not landed yet)
        bool cancel(uint32_t sceneId);
        bool isRunning(uint32_t sceneId) const;
        bool isBusy() const;
        // the scenes baking now, for the status bar (progress() gives each one's line)
        std::vector<uint32_t> runningScenes() const;
        bool progress(uint32_t sceneId, LightBakeProgress& out) const;
        // The scene's last bake this session (a refusal counts; a cancel leaves a failure standing);
        // null when none, or after a clear
        const LightBakeOutcome* lastResult(uint32_t sceneId) const;

        // Every frame: lands finished bakes, follows the scenes' references, checks staleness at
        // most once a second
        void update(Project* project);
        // Blocks until the scene's bake has landed (the CLI's --wait-job and tests): the job runs
        // here when no worker has taken it
        void wait(Project* project, uint32_t sceneId);

        // The scene's bake as the editor holds it (read from its reference), null without one
        std::shared_ptr<const BakedLightingData> bakedData(Project* project, uint32_t sceneId);
        // The scene's staleness, checked now when `refresh` or when the last check is over a second
        // old. Null without a scene
        const LightBakeStaleness* staleness(Project* project, uint32_t sceneId, bool refresh = false);
        // R50-R52: the scene's findings, computed again when asked after a second (or `refresh`)
        const std::vector<LightBakeFinding>* findings(Project* project, uint32_t sceneId, bool refresh = false);
        // R86: the scene's Mixed lights that are not BAKED now (the build ships them without data)
        std::set<Entity> unbakedLights(const Scene& scene);
        // Registers unbakedLights as the build's cook::setUnbakedLightsProvider (update() does it once)
        static void installBuildHook();
        // Registers the renderer's R55 fallbacks as the findings' provider (update() does it once)
        static void installRenderHooks();

        // The file a bake of the scene writes (absolute)
        static std::filesystem::path bakeFileOf(Project* project, const SceneProject& sceneProject);
        // The cube texture a Baked Reflection Probe's capture is written to (absolute, R26)
        static std::filesystem::path reflectionFileOf(Project* project, const SceneProject& sceneProject, Entity probe);
        // R26: the capture as a 4:3 cross of its six faces (RGBA8 rows), what reflectionFileOf holds
        static std::vector<uint8_t> reflectionCross(const LightBakeReflectionCapture& capture, int& width, int& height);
        // The cost model of S99 R13 (seconds of a typical machine): the texels times the lights each
        // traces, the bounce gather at a quarter resolution, and the occluder tree
        static double modelSeconds(uint64_t texels, size_t lights, size_t bounceLights, int samples, int bounceSamples, uint64_t triangles);

    private:
        struct Run;
        struct SceneState {
            Project* project = nullptr;
            uint32_t sceneId = 0;
            const Scene* scene = nullptr;   // a scene reloaded under the same id is another
            bool dataRead = false;
            std::string dataPath;           // the reference the data was read from
            std::shared_ptr<const BakedLightingData> data;
            std::unordered_map<Entity, AABB> bakedBounds;
            LightBakeStaleness staleness;
            std::chrono::steady_clock::time_point checkedAt;
            bool checked = false;
            std::vector<LightBakeFinding> findings;
            std::chrono::steady_clock::time_point findingsAt;
            bool findingsValid = false;
            std::vector<double> receiverAreas;  // of `data`'s receivers, read once
            std::unique_ptr<LightBakeOutcome> last;
            std::shared_ptr<Run> run;
        };

        LightBakeEditor() = default;

        std::map<uint32_t, SceneState> scenes;
        bool buildHookInstalled = false;
        bool scanned = false;
        std::chrono::steady_clock::time_point scannedAt;

        SceneState* stateOf(Project* project, uint32_t sceneId);
        void readData(Project* project, SceneProject& sceneProject, SceneState& state);
        void refreshStaleness(SceneProject& sceneProject, SceneState& state);
        // hands the editor's data to the scene's BakedLightingRuntime (or clears it), when it differs
        void publish(SceneState& state);
        void setData(SceneState& state, std::shared_ptr<const BakedLightingData> data, const std::string& path);
        bool clear(Project* project, SceneProject& sceneProject, SceneState& state, LightBakeOutcome& outcome);
        void land(Project* project, SceneState& state);
        // R26: the run's reflection captures written to hidden temporaries beside their files (one per
        // capture, in order), and their paths into the data; on a failure none is left
        bool stageReflectionCaptures(Project* project, SceneProject& sceneProject, LightBakeResult& result, LightBakeOutcome& outcome,
                                     std::vector<std::filesystem::path>& temporaries, std::string& error);
        // ... once the .lightbake naming them is written: moved onto their files, imported, given
        // their import settings; the temporaries left are removed
        bool publishReflectionCaptures(Project* project, SceneProject& sceneProject, const LightBakeResult& result,
                                       std::vector<std::filesystem::path>& temporaries, std::string& error);
        // docs/specs/baked-probes-and-indirect.md R26: after a full bake, the captures of probes that
        // are gone (named by entity, so a deleted probe's would stay), with their metas
        void removeOrphanedReflectionCaptures(Project* project, SceneProject& sceneProject, const BakedLightingData& data);
        // the snapshot and the job of a start whose contributors are ready; `deferred`: after a wait
        // (a refusal then reaches the callbacks)
        bool begin(Project* project, SceneProject* sceneProject, SceneState* state, const StartOptions& options,
                   std::vector<DoneFn> callbacks, bool deferred, LightBakeOutcome* refused, mcp::JobEstimate* estimate);
        // a waiting start: begins once its contributors are ready, fails past its timeout
        void pollWaiting(Project* project, SceneState& state);
        // logs a failure (one Console error) and keeps the outcome as the scene's last result
        void keep(SceneState& state, const std::string& sceneName, const LightBakeOutcome& outcome);
    };

}

#endif
