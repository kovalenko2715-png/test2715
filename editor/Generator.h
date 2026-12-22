// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "audio/AudioCookValues.h"
#include "audio/AudioQaSettings.h"
#include "render/GpuCreation.h"
#include "registry/SortingLayers.h"
#include <array>
#include <functional>
#include <string>
#include <filesystem>
#include "util/Signal.h"
#include <vector>
#include <atomic>
#include <mutex>
#include <unordered_set>
#include <map>

#include "jobs/JobSystem.h"
#include "Scene.h"
#include "DebugSettings.h"
#include "registry/TagManager.h"
#include "util/Prefab.h"
#include "util/BuildDiagnostics.h"
#include "util/CommandRunner.h"
#include "io/watch/FileIdentity.h"
#include "manager/SceneManager.h"
#include "shader/ShaderGlobals.h"
#include "pixelart/ScreenTransition.h"

namespace fs = std::filesystem;

namespace jasperengine::editor {

    struct ScriptPropertyInfo {
        std::string name;
        bool isPtr;
        std::string ptrTypeName;
    };

    struct SceneScriptSource {
        fs::path path;
        fs::path headerPath;
        std::string className;
        std::vector<ScriptPropertyInfo> properties;
    };


    struct PrefabSceneInfo {
        std::filesystem::path prefabPath; // relative path of the .prefab file
        std::string guid;                 // the prefab's asset GUID (the path follows it)
    };

    // Which cmake the editor would run, and where it came from.
    struct CMakeInfo {
        bool found = false;
        std::string path;         // e.g. "/usr/local/bin/cmake"
        std::string version;      // e.g. "3.31.6", empty when it could not be read
        std::string source;       // "configured path" or "on PATH"
        std::string error;        // why a configured path was rejected
    };

    struct CMakeKit {
        std::string displayName;  // e.g. "GCC 15.2.0 x86_64-linux-gnu"
        std::string cCompiler;    // e.g. "/usr/bin/gcc"
        std::string cxxCompiler;  // e.g. "/usr/bin/g++"
        std::string generator;    // e.g. "MinGW Makefiles" (Windows only, empty = CMake default)
        bool available = true;            // false = detected but not usable (shown disabled in UI)
        std::string unavailableReason;    // e.g. "requires Ninja on PATH"
    };

    // Values must stay in sync with the JASPERENGINE_WINDOW_MODE macro consumed by
    // the engine platform backends (0 = windowed, 1 = maximized, 2 = fullscreen).
    enum class WindowMode {
        WINDOWED = 0,
        MAXIMIZED = 1,
        FULLSCREEN = 2
    };

    // Initial window state for generated/exported desktop builds.
    // Web and mobile targets ignore these settings.
    struct WindowSettings {
        WindowMode mode = WindowMode::WINDOWED;
        unsigned int width = 1280;
        unsigned int height = 720;
        bool resizable = true;
        std::string title = "JasperEngine";
    };

    // SceneManager loading screen of generated builds and the editor's Play
    struct LoadingSettings {
        uint32_t sceneId = 0; // none
        float delay = 0.0f;
        float timeout = 5.0f;
        bool asyncLoading = false;
    };

    // Project Settings > Player > Threading (project.yaml `threading:`): game.json's, which a game
    // applies with Engine::setThreadingSettings. -1 is Auto.
    // Project Settings > Graphics > Shader Creation (spec S32): the engine's ShaderCreationSettings
    // and the editor's shader warm-up options, on a reflection table (editor/reflect/
    // ShaderCreationReflect.cpp: the project file's shaderCreation block, the settings rows)
    struct ShaderCreationProjectSettings {
        bool asyncCreation = true;
        float mainThreadBudgetMs = 2.0f;     // 0.5-16
        bool glWarmDraws = true;             // desktop hardware GL (S32, GPU campaign)
        bool recordDuringPlay = false;       // the editor's Play records the warm-up list
        bool includeInBuilds = true;         // exports build and ship the list's variants
        bool holdFirstScene = true;          // a game's first scene waits for the list
        bool cacheCompiledShaders = true;    // the compiled-shader cache (spec S32 deviation 10)

        // the budget into its range (a hand-edited project.yaml)
        void clamp(){
            if (!(mainThreadBudgetMs >= 0.5f)) mainThreadBudgetMs = 0.5f;
            if (mainThreadBudgetMs > 16.0f) mainThreadBudgetMs = 16.0f;
        }
        ShaderCreationSettings engineSettings() const{
            ShaderCreationSettings settings;
            settings.asyncCreation = asyncCreation;
            settings.mainThreadBudgetMs = mainThreadBudgetMs;
            settings.glWarmDraws = glWarmDraws;
            settings.holdFirstSceneForWarmup = holdFirstScene;
            settings.cacheCompiledShaders = cacheCompiledShaders;
            return settings;
        }
        bool operator==(const ShaderCreationProjectSettings& other) const{
            return asyncCreation == other.asyncCreation && mainThreadBudgetMs == other.mainThreadBudgetMs &&
                   glWarmDraws == other.glWarmDraws && recordDuringPlay == other.recordDuringPlay &&
                   includeInBuilds == other.includeInBuilds && holdFirstScene == other.holdFirstScene &&
                   cacheCompiledShaders == other.cacheCompiledShaders;
        }
        bool operator!=(const ShaderCreationProjectSettings& other) const{ return !(*this == other); }
    };

    struct ThreadingProjectSettings {
        int workers = -1;                // 1-15
        int reservedFrameWorkers = -1;   // 0-4
        int ioThreads = -1;              // 0-4
        float webPumpBudgetMs = 4.0f;    // single-thread web: Background work per frame
        bool webMultithreaded = false;   // web export: also a pthreads build (cross-origin isolation)

        bool operator==(const ThreadingProjectSettings& other) const{
            return workers == other.workers && reservedFrameWorkers == other.reservedFrameWorkers && ioThreads == other.ioThreads
                && webPumpBudgetMs == other.webPumpBudgetMs && webMultithreaded == other.webMultithreaded;
        }
        bool operator!=(const ThreadingProjectSettings& other) const{ return !(*this == other); }
    };

    // Project Settings > Graphics > HTML UI (S16): the glyph atlas budget in MiB (0: the
    // platform's default), SDF primitives and transform-aware text
    struct HtmlUiRenderSettings {
        int glyphAtlasMiB = 0;           // 0, or 4-256
        bool sdfPrimitives = true;
        bool transformAwareText = true;
        int imageCacheMiB = -1;          // S93: -1 (the platform's default), or 0-1024 (0 keeps no released image)

        bool operator==(const HtmlUiRenderSettings& other) const{
            return glyphAtlasMiB == other.glyphAtlasMiB && sdfPrimitives == other.sdfPrimitives &&
                   transformAwareText == other.transformAwareText && imageCacheMiB == other.imageCacheMiB;
        }
        bool operator!=(const HtmlUiRenderSettings& other) const{ return !(*this == other); }
    };

    // Project Settings > Graphics > GPU Instancing (spec S55): the automatic instancing of
    // MeshComponent draws
    struct DrawSubmissionSettings {
        bool gpuInstancing = true;

        bool operator==(const DrawSubmissionSettings& other) const{
            return gpuInstancing == other.gpuInstancing;
        }
        bool operator!=(const DrawSubmissionSettings& other) const{ return !(*this == other); }
    };

    // Project Settings > Audio (audio-mixer spec 9): the exported init configures the voices and
    // loads the mixer before the first scene
    struct AudioSettings {
        std::string mixer;              // asset-relative path of the project's .mixer ("" = none: an implicit Master)
        int maxRealVoices = 32;
        int maxVoices = 256;
        int sampleRate = 0;             // 0 = the device's
        std::string defaultOutputGroup; // the group new Audio Sources get ("" = Master)
        std::string musicGroup;         // the group music plays through when nothing names one ("" = Master)
        int seed = 1;                   // the Sound Event generator's seed in a deterministic run
        // MiB unused clips stay cached (SoundPool::setUnusedBudget, S97 REQ-10); 0 drops a clip at its release
        int unusedClipCacheMb = 16;
        // Play's audio captures (docs/specs/S35-agent-audio.md): editor only, not exported
        int captureMaxSeconds = 120;
        int captureKeep = 3;
        bool captureStems = false;
        AudioQaSettings qa;
        bool creditsFile = true;        // exports write licenses/THIRD-PARTY-AUDIO.txt
        // Measurement only: what the Mixer window, get_play_state and the checks read against
        float loudnessTargetLufs = -18.0f;
        float loudnessToleranceLu = 2.0f;
        float truePeakCeilingDbtp = -1.0f;
        std::string outputStage = "roundoff";        // roundoff | linear
        std::string iosSessionCategory = "default";  // default (miniaudio's) | ambient | solo_ambient | playback
        // Import Defaults: how exports cook a clip that does not say, per platform (AudioCookSettings.h)
        std::array<AudioCookValues, kAudioPlatformCount> importDefaults{};

        bool operator==(const AudioSettings& other) const {
            return mixer == other.mixer && maxRealVoices == other.maxRealVoices && maxVoices == other.maxVoices &&
                   sampleRate == other.sampleRate && defaultOutputGroup == other.defaultOutputGroup && musicGroup == other.musicGroup &&
                   loudnessTargetLufs == other.loudnessTargetLufs && loudnessToleranceLu == other.loudnessToleranceLu &&
                   truePeakCeilingDbtp == other.truePeakCeilingDbtp && outputStage == other.outputStage &&
                   iosSessionCategory == other.iosSessionCategory && seed == other.seed && creditsFile == other.creditsFile &&
                   unusedClipCacheMb == other.unusedClipCacheMb &&
                   captureMaxSeconds == other.captureMaxSeconds && captureKeep == other.captureKeep && captureStems == other.captureStems && qa == other.qa &&
                   importDefaults == other.importDefaults;
        }
        bool operator!=(const AudioSettings& other) const { return !(*this == other); }
    };

    // Layer Collision Matrix of Project Settings > Physics or Physics 2D: index = layer,
    // bit j set when that layer and layer j collide (kept symmetric)
    using LayerCollisionRows = std::array<uint32_t, MAX_LAYERS>;

    inline LayerCollisionRows allLayersCollide() {
        LayerCollisionRows rows;
        rows.fill(LAYER_MASK_EVERYTHING);
        return rows;
    }

    // A script build's state, published by every Generator (Play, compile_scripts, C++ reload,
    // the C++ editor scripts) through Generator::buildEvents(), from the build's thread
    struct ScriptBuildEvent {
        enum class Kind { Started, Progress, Finished };
        Kind kind = Kind::Started;
        std::string row;                     // "cpp" (the scripts) or "editor" (C++ editor scripts)
        float fraction = -1.0f;              // Progress: 0..1, -1 unknown
        bool success = false;                // Finished
        bool cancelled = false;
        double seconds = 0.0;
        fs::path projectPath;
        std::vector<std::string> output;     // Finished: the build's lines (diagnostics are read from them)
    };

    // Player > Resolution and Presentation and the application, in game.json (player::applySettings:
    // Screen::initialize, Engine::setTargetFrameRate, System::setApplicationInfo)
    struct PlayerSettings {
        ScreenOrientation defaultOrientation = ScreenOrientation::AutoRotation;
        uint8_t allowedOrientations = (1u << 1) | (1u << 3) | (1u << 4);
        bool keepScreenOn = true;
        int targetFrameRate = -1;
        // Player > Pause On Focus Loss
        bool pauseOnFocusLoss = false;
        // Project Settings > Graphics > Dynamic Batching
        bool dynamicBatching = true;
        // Project Settings > Localization > Default Language, its fallbacks applied (S87 R64)
        std::string defaultLanguage = "en";
        // the project has String Tables: the game loads l10n/manifest.json (game-ui-localization.md D5)
        bool localization = false;
        // what System.getAppName/Identifier/Version/Build return on each desktop and the web
        // (with their platform overrides); Android and iOS read their package and bundle
        ApplicationInfo linuxApp, windowsApp, macosApp, webApp;
    };

    // editor/tests/PlatformServicesTest.cpp: the generated platform source lists
    struct GeneratorTestAccess;

    class Generator {
        friend struct GeneratorTestAccess;
    private:
        // what the build's events name (setStatusRow)
        std::string statusRow = "cpp";
        // the arguments of the last writeSourceFiles, for rewriteScriptSources
        struct SourceFileArgs {
            bool valid = false;
            fs::path projectPath, projectInternalPath, assetsPath, luaPath;
            std::string libName;
            std::vector<SceneScriptSource> scriptFiles;
            bool vsyncEnabled = true;
            WindowSettings windowSettings;
            std::vector<fs::path> scriptDirs;
            int cxxStandard = 20;
        };
        SourceFileArgs lastSourceArgs;
        // the script sources' toolchain fingerprint (S23 R15): the marker and the export
        static std::string scriptFingerprintSource();
        // the build on the process channel, or one running inline in a channel job
        jobs::Task<void> buildTask;
        std::atomic<int> inlineBuilds{0};
        // macos.frameworks (Project Settings > Native Plugins): linked with the Objective-C plugins
        std::vector<std::string> macOSFrameworks;
        std::atomic<bool> lastBuildSucceeded;
        CommandRunner commandRunner;
        // the compiler and linker errors of the last C++ script build, repeated at its end
        BuildErrorLog buildErrors;

        static fs::path getGeneratedPath(const fs::path& projectInternalPath);
        static std::string getEditorPluginAbiCheck();
        static const CMakeKit* chooseDefaultKit(const std::vector<CMakeKit>& kits);

        bool configureCMake(const fs::path& projectPath, const fs::path& buildPath, const std::string& configType, const std::string& cCompiler, const std::string& cxxCompiler, const std::string& generator, unsigned int parallelJobs);
        bool buildProject(const fs::path& buildPath, const std::string& configType, const std::string& generator, unsigned int parallelJobs);
        // Resolve a "Default" (all-empty) selection in place to the best
        // ABI-compatible kit. No-op off Windows; false if none is compatible.
        bool resolveDefaultKit(std::string& cCompiler, std::string& cxxCompiler, std::string& generator);
        bool clearStaleCMakeCache(const fs::path& projectPath, const fs::path& buildPath);
        // Remove CMake's cached configuration so the next configure starts clean.
        // Returns false (with a logged error) if the cache could not be removed,
        // usually because another program holds a lock on the build directory.
        bool cleanBuildDirectory(const fs::path& buildPath);
        std::string getPlatformCMakeConfig(bool vsyncEnabled, const WindowSettings& windowSettings, const fs::path& projectPath, const fs::path& assetsPath, const fs::path& luaPath);
        static std::string buildInitSceneScriptsSource(const std::vector<SceneScriptSource>& scriptFiles);
        static std::string buildCleanupSceneScriptsSource(const std::vector<SceneScriptSource>& scriptFiles);

        void writeSourceFiles(const fs::path& projectPath, const fs::path& projectInternalPath, std::string libName, const std::vector<SceneScriptSource>& scriptFiles, bool vsyncEnabled, const WindowSettings& windowSettings, const fs::path& assetsPath, const fs::path& luaPath, const std::vector<fs::path>& scriptDirs, int cxxStandard);

    public:
        void setMacOSFrameworks(std::vector<std::string> frameworks) { macOSFrameworks = std::move(frameworks); }
        // AGENTS.md at the project root, written when the project has none or still has the editor's
        // unedited one (then CLAUDE.md when missing)
        static void writeAgentsFile(const fs::path& projectPath, const fs::path& projectInternalPath);
        // The generated AGENTS.md text closed by a marker line holding the hash of what precedes it
        static std::string withAgentsMarker(const std::string& body);
        // True when the text ends with that marker and its hash still matches: nobody edited it
        static bool isUneditedAgentsText(const std::string& text);
        // CLAUDE.md importing AGENTS.md, written only when the project has none
        static void writeClaudeFile(const fs::path& projectPath);
        // Files for code tools and language servers, refreshed on project open and on every
        // build: the Lua API stubs (<internal>/engine-api/lua) and the lua-language-server plugin
        // (<internal>/engine-api/luals-plugin.lua.txt) with a .luarc.json pointing
        // lua-language-server at them, and a compile database (<internal>/clangd) with a .clangd
        // pointing clangd at it. A .luarc.json is merged into, a .clangd without the generated
        // marker line is left alone.
        static void writeEditorTooling(const fs::path& projectPath, const fs::path& projectInternalPath, int cxxStandard, const std::vector<fs::path>& scriptDirs);
        // Lua script classes for lua-language-server: <internal>/engine-api/lua/scripts/<Name>.lua
        // declares `---@class <Name> : ScriptInstance` with a `---@field` per property of the
        // script <Name>.lua (read by running its top level in an isolated Lua state, as the
        // `check` CLI does). A script that declares the class itself gets `self` typed. Main
        // thread only. changedFiles empty: every script, stale classes removed; otherwise only
        // those (absolute paths; a deleted script drops its class).
        static void writeLuaScriptStubs(const fs::path& projectPath, const fs::path& projectInternalPath,
                                        const std::vector<fs::path>& changedFiles = {});
        // CMake that fails a plugin configure below the compiler floors of the engine build
        // (engine/cmake/JasperEngineToolchain.cmake), for the generated CMakeLists.txt
        static std::string getToolchainFloorCheck();
        // The Jolt and Box2D macros the editor's engine library was built with (space-separated
        // definitions): every C++ that links it compiles with them (scripts, editor scripts, clangd)
        static std::string physicsCompileDefinitions();
        // Engine API include directories of a project's C++ scripts, relative to <internal>/engine-api
        static const std::vector<std::string>& engineApiIncludeDirs();
        Generator();
        ~Generator();
        // Export rebuilds the engine, so it does not need the editor's ABI.
        // Optionally returns the resolved Default kit for the caller to reuse.
        static std::string checkBuildTools(bool requireEditorCompatibility = false, CMakeKit* resolvedDefaultKit = nullptr);
        static std::vector<CMakeKit> detectAvailableKits();
        // Explicit Visual Studio kits target the editor's architecture in both
        // Play and Export. Empty for Default and non-VS/non-Windows generators.
        static std::string getGeneratorPlatform(const std::string& generator);
        static CMakeInfo detectCMake();
        // cmake for a command line: the configured path (quoted) or plain
        // "cmake" for PATH to resolve.
        static std::string cmakeExecutable();
        // The CMake program path for an argv launch (unquoted; "cmake" when none is configured)
        static std::string cmakeProgram();
        // Whether `generator` is a CMake generator name the editor will pass to CMake (allow-list)
        static bool isKnownGenerator(const std::string& generator);
        // A file dialog pick turned into a cmake executable, "" when it holds none.
        static std::string resolveCMakePath(const std::string& userPath);
        // Version a cmake executable reports, "" when it is not one.
        static std::string probeCMakeVersion(const std::string& path);
        // MSVC's /MP processMax accepts at most 65536, making this the universal
        // (machine-independent) ceiling for a stored Parallel Jobs value.
        static constexpr unsigned int MAX_SUPPORTED_PARALLEL_BUILD_JOBS = 65536;
        // Parallel Jobs "automatic": the compiles this machine's memory holds, never more than its cores
        // (automaticParallelBuildJobs of its logical CPUs and HostServices::systemMemoryMiB)
        static unsigned int getAutomaticParallelBuildJobs();
        // tools/ci/build_jobs.py's rule, so the editor and CI agree: the memory to the nearest GiB (a half to the even one) over
        // 2.5 GiB a compile (4 GiB a unity or sanitizer one), within the cores, at least 1; memory 0
        // (unknown) leaves the cores
        static unsigned int automaticParallelBuildJobs(unsigned int cores, unsigned long long memoryMiB, bool unity);
        // the most a stored or given Parallel Jobs may be: 4 a logical CPU (never bounded by memory)
        static unsigned int getMaxParallelBuildJobs();
        // cmake --build's --parallel for the tree configured at buildPath: `jobs`, but 1 under a
        // Visual Studio generator. There each project's cl already compiles `jobs` files at once
        // (/MP<jobs> from the configure's JASPERENGINE_PARALLEL_BUILD_JOBS), and --parallel is
        // MSBuild's /m, how many projects build at once: both at `jobs` run up to jobs x jobs
        // compilers while the engine's libraries build side by side.
        static unsigned int buildStepParallelJobs(const fs::path& buildPath, unsigned int jobs);
        // main.cpp (the same for every project: player::runGame with the C++ scripts' hooks), the
        // project's CMakeLists.txt and scene_scripts.cpp
        void configure(std::string libName, const std::vector<SceneScriptSource>& scriptFiles, const fs::path& projectPath, const fs::path& projectInternalPath, const fs::path& assetsPath, const fs::path& luaPath, const std::vector<fs::path>& scriptDirs, int cxxStandard, bool vsyncEnabled = true, const WindowSettings& windowSettings = WindowSettings());
        static std::string mainSource();
        // scene_scripts.cpp: the C++ scripts' entry points main.cpp hands to player::runGame
        static std::string sceneScriptsSource(const fs::path& projectPath, const std::vector<SceneScriptSource>& scriptFiles);
        void build(const fs::path projectPath, const fs::path buildPath, const std::string& cCompiler = "", const std::string& cxxCompiler = "", const std::string& generator = "", unsigned int parallelJobs = 0);
        // Configures and builds on the process channel; called from a channel job (the Play
        // startup), it builds on that thread instead and returns when done.
        void runBuild(const fs::path& projectPath, const fs::path& buildPath, const std::string& cCompiler, const std::string& cxxCompiler, const std::string& generator, unsigned int parallelJobs);
        bool isBuildInProgress() const;
        void waitForBuildToComplete();
        bool didLastBuildSucceed() const;
        // Requests cancellation without blocking: the running process is terminated, a build
        // not started yet never runs. waitForBuildToComplete() then returns once it ended.
        void cancelBuild();

        // The script builds' events (any thread; ScriptStatus subscribes)
        static ThreadSafeSignal<const ScriptBuildEvent&>& buildEvents();
        // "cpp" (default) or "editor": the status row this generator's builds update
        void setStatusRow(const std::string& row) { statusRow = row; }
        // A C++ reload during Play (S23 R10): the init/cleanup script sources and SCRIPT_SOURCES
        // written again for these scripts (their classes or DPROPERTYs changed), everything
        // else as the last configure() wrote it. False before any configure().
        bool rewriteScriptSources(const std::vector<SceneScriptSource>& scriptFiles);
        // PluginGeneration.cmake: the reload generation the next plugin build links (its MSVC PDB name)
        static std::string pluginGenerationCMake(size_t generation) {
            return "set(JASPERENGINE_PLUGIN_GENERATION " + std::to_string(generation) + ")\n";
        }
        // The script sources of the last configure() (what the loaded library was built from)
        const std::vector<SceneScriptSource>& lastScriptSources() const { return lastSourceArgs.scriptFiles; }
        // A build output line's progress: "[12/50]" (Ninja), "[ 45%]" (Make); false otherwise
        static bool parseBuildProgress(const std::string& line, float& fraction);
    };
}

