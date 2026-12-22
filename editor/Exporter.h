// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "titleart/localisation/TitleLanguageExport.h"
#include "Project.h"
#include "ShippingTypes.h"
#include "buildprofile/BuildProfile.h"
#include "cook/BuildReport.h"
#include "cook/LightBakeCook.h"
#include "cook/SceneCooker.h"
#include "players/ModuleUsage.h"
#include "shader/ShaderBuilder.h"
#include "ShaderDataSerializer.h"
#include "util/BuildDiagnostics.h"
#include "util/CommandRunner.h"
#include "export/AssetStripping.h"
#include "export/ExportFiles.h"

#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <vector>
#include <string>
#include <functional>
#include <atomic>
#include <mutex>

#include "jobs/JobSystem.h"
#include "io/ScopedFileLock.h"

#include <memory>

namespace jasperengine {
    struct ClipImportSettings;
}

namespace jasperengine::voxel {
    class BaseSource;
}

namespace jasperengine::editor::pixelart::aseprite {
    struct ImportRecord;
}

namespace jasperengine::player {
    struct PlayerConfig;
}

namespace jasperengine::editor {

    // an export's Sprite Atlas build and whether it remaps its members (Exporter.cpp; the header
    // names no sprite:: type, so the editor's sources keep a free `sprite` name)
    struct ExportSpriteAtlas;

    namespace fs = std::filesystem;

    enum class ShaderOutputFormat {
        Header,
        Binary,
        Json
    };

    enum class ExportMode {
        SourceCode,
        Desktop,
        Web,
        // a player for ExportConfig::platform, prebuilt or compiled (docs/specs/S30-shipping.md D1)
        Player
    };

    struct PlayerInfo;
    struct BundleCook;
    struct BundlePlan;
    struct CookedBundle;
    struct BundleSigningKey;
    struct BuildProtection;
    struct EngineLibraryRequest;
    struct EngineLibrarySelection;
    struct EngineLibraryEnvironment;

    struct ExportConfig {
        ExportMode mode = ExportMode::SourceCode;
        fs::path targetDir;        // SourceCode: user dir; Desktop/Web: overwritten with the build cache dir
        fs::path destinationDir;   // Desktop/Web only: where the final artifacts are copied
        bool overwriteTarget = false;  // SourceCode: allow exporting into a non-empty targetDir
        fs::path assetsDir;
        fs::path luaDir;
        uint32_t startSceneId = 0;
        // Resolved from the scenes and the overrides below; CLI shader generation
        // fills it in directly
        std::set<ShaderKey> selectedShaderKeys;
        // An explicit --shader list on an export replaces what the scenes reported
        std::set<ShaderKey> shaderKeysOverride;
        std::set<ShaderKey> shaderAdditions;
        std::set<ShaderKey> shaderExclusions;
        // graphic backends the shaders are compiled for
        std::set<::jasperengine::ShaderBackend> selectedBackends;
        ShaderOutputFormat shaderOutputFormat = ShaderOutputFormat::Header;
        // Desktop: compiler kit from the editor settings ("" = CMake default toolchain)
        std::string cmakeCCompiler;
        std::string cmakeCxxCompiler;
        std::string cmakeGenerator;
        unsigned int buildJobs = 0;          // 0 = automatic
        std::string buildType = "Release";
        // Development Build: the profiler and --profile in a Release game (Debug always has them)
        bool developmentBuild = false;
        // Desktop/Web: value passed to the exported CMake GRAPHIC_BACKEND
        // setting (glcore, gles3, d3d11, metal, or vulkan).
        std::string graphicBackend;
        // Native builds: pack assets/lua into resources.pak instead of copying folders.
        // Experimental and disabled by default.
        bool packNativeResources = false;
        // Web: emsdk root override ("" = auto-detect via EMSDK env / PATH)
        std::string emsdkPath;
        // Export anyway when a scene of the build references an asset that is missing (S04)
        bool allowMissingAssets = false;
        // Web: also a pthreads build (threads/), which the page picks when cross-origin
        // isolated (Project Settings > Player > Threading > Web: Multithreaded)
        bool webMultithreaded = false;

        // Player (S30): the target, how it is built (Auto: a prebuilt player unless the project
        // needs native code, chooseBuildMethod), the Android package, where players are found
        BuildPlatform platform = hostBuildPlatform();
        BuildMethod method = BuildMethod::Auto;
        AndroidFormat androidFormat = AndroidFormat::Aab;
        fs::path playersDir;
        // CLI only (engine developers): a player of another engine version; recorded in the
        // content manifest, refused by publish verify
        bool allowPlayerMismatch = false;
        // Android signing: never saved (the prompt, or JASPER_ANDROID_KS_PASS / _KEY_PASS);
        // empty keystore: the debug keystore
        std::string keystorePassword;
        std::string keyPassword;
        // Windows Code Signing: the certificate's password the editor asked for this build (never
        // saved); not given: the variable windows.signing.password_env names
        bool signingPasswordGiven = false;
        std::string signingPassword;
        // iOS: the simulator's unsigned .app instead of an archive
        bool iosSimulator = false;
        // the Build Profile the build resolves (docs/specs/build-profiles.md); "" none: today's build.
        // The caller has applied its platform, backend, flavour and folder (applyBuildProfile)
        std::string buildProfile;
        // Build And Run on an Android device (docs/specs/build-and-run-on-device.md R3): one APK of
        // this ABI, whatever androidFormat says; "" none
        std::string androidRunAbi;
        // Patch And Run (R6, D6): cook the content into the build cache as a build does, up to its
        // content manifest, and stop there: no package, no signing, the output folder untouched
        bool contentOnly = false;
        // S102: what a compiled build links (Auto: the project's build.engineLibrary), and where a
        // development editor's local archives are (--engine-libs-dir; else JASPER_ENGINE_LIBS_DIR)
        EngineLibraryMode engineLibrary = EngineLibraryMode::Auto;
        fs::path engineLibsDir;
        // S103 R12: build the project's Android template again (Rebuild Android Template, build
        // --rebuild-android-template)
        bool rebuildAndroidTemplate = false;
        // S103 AC7: the template route's package made by a full Gradle build of the template's project
        // (the build's libraries, content and per-build values) instead of the repack (build
        // --android-full-gradle)
        bool androidFullGradle = false;
        // content-bundles R8, R43: a Player build that exports bundles instead of a player: a bundle's
        // name, or "all"; "" a build as before. Its stamp (R10): 0 takes SOURCE_DATE_EPOCH, else now
        std::string bundle;
        uint64_t bundleStamp = 0;
    };

    // content-bundles R13, R65: one bundle a bundle export wrote
    struct ExportedBundle {
        std::string name;
        fs::path file;                         // <out>/<name>-<platform>[-<backend>].jbundle
        uint64_t stamp = 0;
        uint64_t downloadBytes = 0;            // the file
        uint64_t unpackedBytes = 0;            // what the game reads
        uint64_t alsoInBytes = 0;              // its source files another bundle holds too
        size_t files = 0;
        std::map<std::string, uint64_t> categories;   // the Build Report's, of the unpacked files
        std::vector<std::pair<std::string, uint64_t>> largestFiles;
        std::vector<BuildWarning> warnings;
        fs::path catalog;                      // the catalog it was merged into
        fs::path report;                       // <file>.report.json
    };

    // A build of `profileName`: its platform, Graphics API, Development Build and output folder
    // into `config` (an output folder of its own replaces `defaultOutputDir`). False with the
    // reason when it does not exist, cannot be read or does not validate.
    bool applyBuildProfile(Project& project, const std::string& profileName, ExportConfig& config, std::string& error);

    // Why a project needs the Compile method (R5); empty: a prebuilt player can build it
    struct BuildMethodChoice {
        BuildMethod method = BuildMethod::Prebuilt;
        std::vector<std::string> reasons;
        // the native inputs a prebuilt build carries (NativeNeeds), so nothing is dropped silently
        std::vector<std::string> carried;
        // W-NATIVE-MOCK: plugins only a Lua mock answers on the platform
        std::vector<std::string> nativeWarnings;
        // an Android Compile build's route (docs/specs/S103-android-compile-in-editor.md R2) and the
        // reasons that send it to the template route (a subset of `reasons`)
        AndroidRoute androidRoute = AndroidRoute::None;
        std::vector<std::string> androidTemplateReasons;
    };

    // What a Player build produced (the CLI's, MCP's and UI's report)
    struct ExportResult {
        BuildMethod methodUsed = BuildMethod::Auto;
        std::vector<std::string> compileReasons;
        // what a prebuilt build carried of plugins/native and the native settings
        std::vector<std::string> carried;
        std::string playerId;
        fs::path outputDir;
        fs::path contentManifest;
        fs::path executable;
        std::vector<fs::path> artifacts;
        std::vector<BuildWarning> warnings;
        std::vector<BuildFallback> fallbacks;
        // what the user does next ("Open on a Mac with Xcode")
        std::vector<std::string> notes;
        // S34: the engine modules the build ships (a prebuilt player's: the ones the project
        // needs; a Compile build's: the ones it compiled), why each is needed, and the rest
        std::vector<std::string> modules;
        std::vector<ModuleEvidence> moduleEvidence;
        std::vector<std::string> modulesLeftOut;
        // S53 R21: build-report.json next to the export, and its numbers
        fs::path buildReport;
        uint64_t buildBytes = 0;
        std::map<std::string, uint64_t> buildCategories;
        // build-size-tools: the report's history id and its size budget rows
        std::string buildReportId;
        std::vector<BuildReportBudget> sizeBudgets;
        // the Build Profile the build resolved ("" none)
        std::string buildProfile;
        // Android: the package name; iOS: the bundle identifier ("" elsewhere)
        std::string appId;
        // the cooked content folder (Patch And Run's source: the build cache's)
        fs::path contentDir;
        // an Android package that says android:debuggable (a Development Build of a runtime whose
        // manifest template has the {{DEBUGGABLE}} marker, R9)
        bool debuggable = false;
        // S99 R10, R11: the largest files (largest first), a web build's gzip download estimate
        // (0 otherwise), and the Download Budget the build was held to (0: none)
        std::vector<BuildReportFile> largestFiles;
        uint64_t downloadBytesGzip = 0;
        uint64_t downloadBudgetBytes = 0;
        std::string downloadBudgetFamily;     // "desktop", "mobile", "web"; empty: none (a source export)
        // S98 REQ-10: what Asset Stripping (and Exclude From Build) left out
        size_t strippedCount = 0;
        uint64_t strippedBytes = 0;
        // R60 of docs/specs/content-bundles.md: what the release check of the build's binaries found
        // ("2 binaries without symbols", "not checked: Development Build"; "" when it did not run)
        std::string symbolCheck;
        size_t symbolCheckedBinaries = 0;
        // S103 R15: an Android Compile build's route, its template ("cached <fingerprint>" or
        // "built <fingerprint>", the template route's) and the ABIs it built
        AndroidRoute androidRoute = AndroidRoute::None;
        std::string androidTemplate;
        std::vector<std::string> androidAbis;
        // S102 R12, R15: a compiled build's engine library: "prebuilt" or "local" ("" none compiled),
        // the archive's id, why it is not the prebuilt one, and what an agent runs next (a block's fix)
        std::string engineLibrary;
        std::string engineLibraryId;
        std::vector<std::string> engineLibraryReasons;
        std::string engineLibraryNext;
        // content-bundles: what a bundle export wrote (empty for any other build), and the bundles a
        // player build shipped (base and the Include In Build ones; empty without a signing key)
        std::vector<ExportedBundle> bundles;
        std::vector<std::string> embeddedBundles;
        // content-bundles R44, R58: the protection the build applied ("none", "basic", "stronger"),
        // from what it did; "" for a bundle export or a source export
        std::string protection;
        // Windows Code Signing: the tool, the files it signed (relative to the output) and those signed
        // already that it left alone
        std::string signingTool;
        std::vector<std::string> signedFiles;
        std::vector<std::string> signingKept;
    };

    struct ExportProgress {
        std::string currentStep;
        std::string detailLine;              // last streamed build-output line
        float overallProgress = 0.0f;
        bool started = false;
        bool finished = false;
        bool failed = false;
        std::string errorMessage;
        // a failed build's errors (the first BuildErrorLog::kMaxKept, unique) and how many there were
        std::vector<BuildDiagnostic> errors;
        size_t errorCount = 0;
        // the log of an attempt the export gave up and retried ends at this log id (the prebuilt engine library its
        // configure refused, then the engine built from source): its errors are not the build's; 0 none
        uint64_t abandonedLogId = 0;
    };

    // The Emscripten SDK a Web build uses. No emcmake wrapper (emcmake.bat would run through
    // cmd.exe, which parses its arguments): CMake is run directly with what emcmake.py adds
    // (Exporter::emscriptenCMakeArgs) and the SDK environment emsdk_env would set
    // (Exporter::emscriptenEnvironment), both from the SDK's layout and its .emscripten config.
    struct EmsdkInfo {
        bool found = false;
        std::string emscripten;              // the emscripten folder (emcc, cmake/Modules/Platform)
        std::string toolchainFile;           // <emscripten>/cmake/Modules/Platform/Emscripten.cmake
        std::string emsdkRoot;               // the emsdk holding it ("" when emscripten stands alone)
        std::string configFile;              // the .emscripten emcc reads ("" none found: its default)
        std::string node;                    // node.js (CMAKE_CROSSCOMPILING_EMULATOR, EMSDK_NODE), "" none
        std::string python;                  // the SDK's own python (EMSDK_PYTHON), "" none
        std::vector<std::string> pathDirs;   // SDK folders put first on PATH (as emsdk_env does)
        std::string description;             // where it was found, for the UI
    };

    struct ExporterTestAccess;

    namespace androidnative {
        struct NativeTools;
    }
    namespace NativePluginMerge { struct Effective; }

    class Exporter {
        friend struct ExporterTestAccess;

    private:
        Project* project = nullptr;
        // generateShaders: the project whose custom shaders (forks, UI effects) the keys name, read
        // for their sources only; shader-only generation stays shader-only (project is null)
        Project* shaderSourceProject = nullptr;
        ExportConfig config;
        // Build Profiles (R14): every Project Settings value of the build comes from `settings`, the
        // open project itself without a profile (R15) or its settings snapshot; scenes and assets
        // come from `project`. Made on the main thread when the export starts (prepareBuildProfile)
        std::shared_ptr<Project> settingsHolder;
        Project* settings = nullptr;
        std::shared_ptr<const BuildProfile> buildProfile;
        // what resolving it found (W-PROFILE-SUFFIX-NUMERIC, the store limits): the build's warnings
        std::vector<BuildWarning> profileWarnings;
        BuildContentFilter contentFilter;
        // the profile's Scene List as project scene ids (listed first, then the scenes they
        // involve), found while the scenes are loaded; empty: every scene of the project ships
        std::vector<uint32_t> profileListedScenes;
        std::set<uint32_t> shippedScenes;
        bool prepareBuildProfile();
        bool prepareBuildProfileSettings();
        // S103 R22: the drop-in native plugins merged into `settings` (made by prepareBuildProfile on
        // the main thread): what the plugin folders contribute, their Gradle modules and config files
        std::shared_ptr<const NativePluginMerge::Effective> nativePlugins;
        bool prepareNativePlugins();
        // a stored Android Min SDK below AndroidProjectSettings::MIN_SDK_FLOOR builds at the floor, with W-ANDROID-MIN-SDK
        // when the build is for Android (the project's own value is never written)
        void prepareAndroidMinSdk();
        // the platform whose native-plugin errors fail this build ("all" for Export as project)
        std::string nativePluginsPlatform() const;
        bool shipsScene(uint32_t sceneId) const { return shippedScenes.empty() || shippedScenes.count(sceneId) > 0; }
        // the profile's start scene, else the first it lists; 0 without a Scene List
        uint32_t profileStartScene() const;
        // a path under the project, project-relative and generic ("" outside it), for the content filter
        std::string projectRelativeForFilter(const fs::path& absolute) const;
        // the project-relative prefix of a folder's paths ("assets/", "" for the project root)
        std::string filterPrefixOf(const fs::path& folder) const;
        // R12: what the shipped scenes reach through the dependency graph against the exclusions
        // (main thread, the asset index ready); "" when nothing excluded is used
        std::string excludedReference() const;
        void warnExcludedLuaRequires(const fs::path& luaRoot);
        ExportProgress progress;
        mutable std::mutex progressMutex;
        std::atomic<bool> cancelRequested{false};

        // the export run on the process channel (it waits on cmake, the compilers, packagers)
        jobs::Task<void> exportTask;
        // the app (player) name, fixed when the export starts: a rename while it builds can't change
        // which file is produced and recorded
        std::string fixedAppName;
        fs::path producedExecutable;             // guarded by progressMutex

        ShaderBuilder shaderBuilder;
        CommandRunner commandRunner;
        // held while a build uses the shared compile tree (getSharedBuildCacheDir)
        std::unique_ptr<io::ScopedFileLock> sharedBuildLock;

        // The UI Documents of the exported scenes, collected while loadAndCookAllScenes() has
        // every scene loaded, for checkHtmlUIReferences()
        struct HtmlUIDocumentUse {
            std::string scene;
            std::string entity;
            std::string filename;   // asset-relative
        };
        std::vector<HtmlUIDocumentUse> htmlUIDocuments;
        // the build's references to missing assets (S04), found while the scenes are loaded
        std::vector<std::string> missingBuildReferences;

        // S14: the texture sources the export's cooks replaced (asset-relative), which
        // copyAssets() leaves out
        std::set<std::string> cookedTextureSources;
        // S87 R25: the Title Art language sets the build leaves out, and the sidecars it rewrites
        TitleLanguageShipping titleLanguages;
        // S53: the same for models (and the .bin files only they read)
        std::set<std::string> cookedModelSources;
        // S51 R34: the files only bitmap fonts read (sheets, pages, TrueType sources), which ship
        // inside the fonts' .jfont and not themselves (asset-relative)
        std::set<std::string> fontOnlySources;
        // S53 R21: what the export's cooks measured, for the Build Report: a cooked file's build
        // path -> its source asset and that source's bytes
        std::map<std::string, std::pair<std::string, uint64_t>> cookedModelSizes;
        // build-size-tools R19: the WAVs Force To Mono shipped mono, the same way (build path
        // "assets/<rel>" -> the asset and the original file's bytes)
        std::map<std::string, std::pair<std::string, uint64_t>> cookedAudioSizes;
        // the audio cook's clips (Compression Format Vorbis), for the Build Report
        std::vector<BuildReportAudioCook> audioCookRows;
        BuildReport buildReport;
        // build-size-tools R2: the sources copyAssets() did not ship as themselves, and why
        std::vector<BuildReportLeftOut> leftOutSources;
        // S98 REQ-8 to REQ-12: what Asset Stripping and Exclude From Build leave out of this
        // build (planAssetStripping), and the files the steps left out (copyAssets, copyLua,
        // copyCustomShaderSources), for the Build Report and a Development Build's manifest
        AssetStrippingPlan strippingPlan;
        std::vector<BuildReportStripped> leftOutAssets;
        // S44: the imports of the project's .aseprite files (gatherImportedAssets), shipped as
        // assets/je-imported/ with its index.json; the .aseprite files themselves never ship
        std::vector<std::shared_ptr<const pixelart::aseprite::ImportRecord>> importedRecords;
        // S45: the Sprite Atlases built for this export's family (gatherSpriteAtlases), whether each
        // remaps its members (Include in Build), the texture sheets' records (texture -> file),
        // and the member textures only sprites read, which copyAssets() leaves out
        std::vector<std::shared_ptr<const ExportSpriteAtlas>> atlasBuilds;
        std::map<std::string, std::string> textureSheetFiles;
        std::set<std::string> atlasOnlySources;

        // S30: the Player build's report, the cooked scenes and prefabs loadAndCookAllScenes()
        // made while every scene was loaded, and the player runtime it stages
        ExportResult result;
        std::vector<cook::CookedFileBytes> cookedFiles;
        std::vector<cook::CookedPrefabInfo> cookedPrefabs;
        // the C++ scripts of the build (scene_scripts.cpp), taken while its scenes are loaded
        std::vector<SceneScriptSource> buildCppScripts;
        // content-bundles: what this cook ships when bundles are made (a bundle export, the files of
        // a bundle a player build embeds, the bundles a player build ships): every stage honours it
        // (strippingPlan, shippedScenes, the cooked prefabs, the String Tables, the
        // shader keys). Null for every other build, which cooks as before (R7)
        std::shared_ptr<const BundleCook> bundleCook;
        // taken while the scenes are loaded: the C++ script classes the cook's scenes use, and the
        // properties they set on each attached Lua script (pack key -> name -> kind)
        std::set<std::string> bundleScriptClasses;
        std::map<std::string, std::map<std::string, std::string>> bundleSceneProperties;
        // R8: `build --bundle`, every named bundle cooked alone and packed, signed, cataloged
        void runBundleExport();
        // the content steps of a prebuilt build, and of a bundle cooked alone, into contentDir
        bool cookContent(bool selectPlayer);
        // a bundle cooked alone into the build cache, with what its manifest needs but the files
        bool cookBundle(const BundlePlan& plan, const std::string& name, uint64_t stamp, CookedBundle& out);
        bool exportBundle(const BundlePlan& plan, const std::string& name, uint64_t stamp, const BundleSigningKey& key);
        // R11: base and the Include In Build bundles a player build ships, each cooked alone for its
        // manifest, then the build's cook restricted to their union
        bool prepareEmbeddedBundles(std::vector<CookedBundle>& embedded, uint64_t& stamp);
        bool writeEmbeddedBundles(const std::vector<CookedBundle>& embedded, uint64_t stamp);
        // content-bundles R50 to R62: what Protect Content gives this build or bundle export (null:
        // none, so every step runs as it did before the feature, R57)
        std::shared_ptr<const BuildProtection> protection;
        // decides it at a build's start: a release build of a project with Protect Content loads the
        // content keys (R53) and, on Android, the certificates it binds to (R61); false with the error set
        bool prepareProtection(BuildMethod method);
        // a protected Compile build's content (contentDir): Lua as bytecode, its manifest, then one
        // encrypted pack at `packPath` (R50, R55); `packRootFiles` false leaves the files at the root
        // but game.json and the icon loose (a desktop build's executable and libraries)
        bool protectCompiledContent(const fs::path& packPath, bool packRootFiles);
        // the export tree's content in a content root's layout (assets/, lua/, the cooked content at
        // the root), the texture families `skip` names left out: what a protected Compile build packs
        bool stageProtectedLayout(const fs::path& dir, const std::vector<std::string>& skip);
        // R50: every file below `dir` but `exclude` (paths below it) into one pack of format version
        // 2 at `output`, encrypted with the current content key; with the key block of a prebuilt
        // player of `playerId` in its clear part (R59: a Compile build has its generated routine instead)
        bool writeProtectedPack(const fs::path& dir, const fs::path& output, const std::vector<std::string>& exclude, const std::string& playerId,
                                bool withKeyBlock, uint64_t& files, std::string& error);
        // the Build Profile's Scene List as scene ids and the scenes they involve (absent: no list)
        std::optional<std::vector<uint32_t>> profileSceneIds() const;
        // game.json as writeGameConfig writes it, without copying the icon
        void fillGameConfig(player::PlayerConfig& game);
        // assets-relative: the volumes some component ships with runtimeGeneration on (T6 R78)
        std::set<std::string> voxelKeptGenerators;
        std::map<std::string, std::shared_ptr<const voxel::BaseSource>> voxelTerrainBases;
        // assets-relative: the .lightbake files shipped scenes reference (S105 R86), taken while they are
        // loaded; what copyAssets() shipped without some lights' data, and each cooked file's source
        std::map<std::string, cook::LightBakeShipment> lightBakePlan;
        std::vector<BuildReportUnbakedLight> lightsWithoutBakedData;
        std::map<std::string, std::pair<std::string, uint64_t>> cookedLightBakeSizes;
        // S106 R138: assets-relative, the .tilerules a game reads (Values layers with Runtime Rules
        // on); the others ship cooked into the scenes. Unknown (every one ships) until the scan ran
        std::set<std::string> tileRulesShipped;
        bool tileRulesKnown = false;
        std::shared_ptr<PlayerInfo> player;
        // S34: what the project reaches of the optional modules, found while every scene was
        // loaded (loadAndCookAllScenes); a source export has no such answer (every module allowed)
        ModuleUsage moduleUsage;
        bool moduleUsageKnown = false;
        // with Runtime Shader Compilation off, what in the shipped scripts can ask for a shader
        // variant the export did not cook (ModuleUsage's runtimeshaders evidence); empty with it on
        std::vector<ModuleEvidence> scriptShaderNeeds;
        // the prebuilt build's player: the smallest installed variant with every needed module
        bool selectPlayerVariant();
        // the modules a Compile build compiles: those Project Settings allow, of the needed ones
        std::vector<std::string> compiledModules() const;
        // the modules the game itself needs (Strip Engine Code: what Project Settings allow and the content
        // reaches), whatever a prebuilt engine library's variant holds
        std::vector<std::string> neededModules() const;
        void reportModules(const std::vector<std::string>& shipped);
        // the staging directory the build is written to, and its content root inside it
        fs::path stagingDir;
        fs::path contentDir;
        // a Compile build's staged notices, by library
        std::vector<std::string> compileNotices;
        // a Compile build's split debug information, kept for publish prepare (content manifest)
        fs::path buildSymbolsDir;
        // a player build's Compile fallback runs runExport() inside it: the inner export does not
        // report the build finished, the fallback does once its own steps are done (the content
        // manifest, the executable a caller reads at once)
        bool holdFinish = false;
        // the build tree's symbols/ (an Android Compile build's androidSymbolsDir), under .jasperengine/symbols
        bool keepBuildSymbols(const fs::path& executable);
        // R60 of docs/specs/content-bundles.md: a release build's binaries carry no symbols (R62: a
        // Development Build is not checked); a finding fails the build naming the file, what it
        // carries and `fix`. executablesOnly: a desktop build, whose libraries are SDKs', not the engine's
        bool checkReleaseSymbols(const std::vector<fs::path>& binaries, bool executablesOnly, const std::string& fix);
        // An Android Compile build (docs/specs/S103-android-compile-in-editor.md R3-R6, export/
        // ExporterAndroid.cpp): runExport's generation into the shared tree, then per ABI the native
        // library (instead of the desktop configure and build), then the player template repacked
        bool androidCompile = false;
        std::shared_ptr<androidnative::NativeTools> androidTools;
        // per ABI: the stripped libraries the package carries, and a release bundle's debug metadata
        std::map<std::string, std::vector<fs::path>> androidLibraries;
        std::map<std::string, fs::path> androidDebugMetadata;
        // each ABI's unstripped library (<abi>/), whichever engine library it linked: not buildTreeDir(),
        // which names the prebuilt engine library's tree
        fs::path androidSymbolsDir() const { return config.targetDir / "build" / "symbols"; }
        std::vector<std::string> androidAbis;
        // per ABI, its engine library archive or the shared tree (S102 R5)
        std::vector<AndroidAbiEngineLibrary> androidEngineLibraries;
        void runAndroidCompile(const BuildMethodChoice& choice);
        bool selectAndroidEngineLibraries();
        void recordAndroidEngineLibraries();
        bool buildAndroidLibraries();
        // false with `refusal` holding configure's lines when the archive was refused (R7)
        bool buildAndroidAbi(const std::string& abi, const fs::path& engineLibrary, std::vector<std::string>& refusal);
        bool androidPrefabPackages(const std::string& abi, std::map<std::string, fs::path>& packageDirs);
        // the staging folder and the content at the assets root, then the fast route's repack of the
        // player template (R6) or the template route's of the project's template (R11, WS-E2)
        bool stageAndroidCompileContent();
        bool packageAndroidCompile();
        bool repackAndroidTemplate(const BuildMethodChoice& choice);
        std::string androidNdkRevision() const;

        // Lua sources copyLua() shipped (where they are on disk: the assets walk may reach them
        // through a link), so copyAssets() can skip them
        std::set<fs::path> luaCopiedSources;
        // Linked folders walkTree() left out (where each link is on disk), so each is warned about
        // once per export: the shader copy walks the project root and reaches the assets' links again
        std::set<fs::path> leftOutLinks;
        size_t treeLinksEntered = 0;
        // Paths copyLua() wrote, relative to the lua tree, so copyAssets() can keep
        // Android's merged assets root free of paths both trees would ship
        std::set<fs::path> luaExportedPaths;
        // C++ files copyGenerated() and copyCppScripts() wrote, relative to the project root,
        // so the Xcode workspace leaves out files an earlier export left there
        std::set<fs::path> cppExportedPaths;

        // Scales values passed to setProgress so the generation steps (written
        // for the [0,1] SourceCode range) map into [0, 0.5] for Desktop/Web,
        // leaving the upper half for configure/build/collect.
        float progressScale = 1.0f;

        // Every copy and write of an export: false (the export failed, naming the file and the
        // reason) when it did not land
        bool copyOrFail(const fs::path& from, const fs::path& to);
        bool writeOrFail(const fs::path& path, const std::string& content);
        // an earlier export's file this one no longer makes (false: it could not be removed)
        bool removeStale(const fs::path& path);
        // A tree the export copies file by file without entering linked folders (generated
        // sources, C++ scripts, a build's artifacts; the linked-folder walk of the assets, Lua and
        // shader sources is walkTree): folders that cannot be read are warned about
        // (W-UNREADABLE-FOLDER), any other error fails the export. `filter` sees the folders that
        // are not an earlier export's (isEarlierExport skips those)
        bool walkFiles(const fs::path& root, const exportfiles::DirFilter& filter, const exportfiles::Visitor& visit);
        // An export's folder met while walking the project (this export's own folders, or one an
        // earlier export left): skipped, and warned about once (W-EXPORT-FOLDER-SKIPPED)
        bool isEarlierExport(const fs::directory_entry& entry);
        std::set<fs::path> warnedExportFolders;
        // the build's compiler and linker errors (configureBuild, runBuild)
        BuildErrorLog buildErrors;
        // a failed configure or build: its errors at the end of the log, in the progress, and the
        // first in the failure message ("Build failed with 2 error(s). First: ...")
        void failBuild(const std::string& what);
        // the web page's icon: Web > Favicon, else the Player icon (a PNG), else the JasperEngine logo
        bool writeWebFavicon(const fs::path& target);
        // a fresh report for this export (every mode: warnings and notes)
        void resetResult();

        void setProgress(const std::string& step, float value);
        void setProgressRaw(const std::string& step, float value);
        void setDetail(const std::string& line);
        // the build fails with `message`; `reported`: error lines of its own (a compiler's) are in
        // the log already, so this line is not one more error in the Console
        void setError(const std::string& message, bool reported = false);
        void runExport();
        // ExportMode::Player: the method, then the prebuilt steps or the Compile build (D1)
        void runPlayerBuild();
        bool runPrebuilt();
        bool resolvePlayer();
        // R6 steps after the content ones
        bool cookScenes();
        bool writeGameConfig();
        bool stagePlayer();
        bool packContent();
        bool stageNotices();
        // `progress`: where the bar stands while it is written (after a finalizer: past the finalizer's)
        bool writeContentManifest(bool prebuilt, float progress = 0.88f);
        bool finalizeLinux();
        bool finalizeWindows();
        // Build Settings > Windows > Code Signing: what stops it before anything is built ("" none or
        // off), and the signing of every .exe and .dll below `root` once nothing changes them any more
        // (the content manifest, written after it, lists their signed hashes); a no-op when it is off
        std::string windowsSigningBlocker() const;
        bool signWindowsBuild(const fs::path& root);
        bool finalizeMacOS();
        bool finalizeWeb();
        bool finalizeAndroid();
        bool finalizeIOS();
        // R7: <dest>.staging-<pid> swapped in, the old build moved aside and deleted after
        bool swapStagingIntoPlace();
        void discardStaging();
        void warn(const std::string& code, const std::string& message);
        // W-SCRIPT-SHADER-VARIANTS: a compiled game or a source export without the runtime shader
        // compiler, whose scripts can make objects drawn with variants it may not carry
        void warnScriptShaderVariants();
        // ApplePrivacy::compose's warnings ("W-PRIVACY-...: message", else a plugin manifest's) as build warnings
        void warnPrivacy(const std::string& platform, const std::vector<std::string>& warnings);
        // NSUserTrackingUsageDescription in ios.plist_entries or ios.plist_xml
        bool iosDeclaresTrackingUsage() const;
        // the project's Microphone Usage Description ("" when it declares no microphone use)
        const std::string& microphoneUsage() const;
        // nativeRoot/ios/MICROPHONE_SESSION_FILE when the project declares microphone use, else none
        // (an earlier export's goes); a record_audio permission without a declaration is a warning
        bool writeMicrophoneSession(const fs::path& nativeRoot);
        void warnUndeclaredRecordAudio();
        // where the content steps' shaderlib notices come from (copyEngine's copy, else the editor's)
        fs::path shaderlibSourceDir() const;
        // the engine sources a build's notices come from (the export's engine copy, or the editor's)
        fs::path engineSourceDir() const;
        // returns once the export started by startExport has ended
        void waitForExport();

        bool isCancelled() const;

        void waitForDrawnScenes();
        void resolveShaderKeys();
        std::vector<int> terrainExportPlatforms() const;
        bool filteredShaderWarmup(std::string& list);

        fs::path getExportProjectRoot() const;
        // Canonical directory copyAssets() reads from
        fs::path getAssetsSourceDir() const;
        static bool shouldSkipExportSupportFile(const fs::path& relativePath);
        static bool isCppHeaderFile(const fs::path& path);
        static bool isCppSourceFile(const fs::path& path);
        static bool isLuaExportFile(const fs::path& path);
        static bool isLuaSourceFile(const fs::path& path);

        std::string getAppName() const;
        // the game's Android package name or iOS bundle identifier ("" for the other platforms)
        std::string applicationId() const;
    public:
        static std::string applicationIdOf(const Project& project, BuildPlatform platform, const std::string& appName);
        // What a Compile build names its per-user data folder after (JASPERENGINE_APP_IDENTIFIER,
        // System::getUserDataPath; the web's storage prefix): the build settings' Application
        // Identifier, else the project's name when the identifier is the default every project shares
        static std::string desktopDataIdentifier(const Project& settings, const std::string& projectName);
        // Whether a project file (project-relative) ships in the lua or the assets tree, by the rules
        // copyLua and copyAssets walk with: below the Lua root or the assets root, outside their
        // non-asset top-level folders and the test root, never an editor-only script nor a match of
        // Exclude From Build, nothing of plugins/native in the assets tree. What the module scan reads
        // (ModuleUsageDetector::collect); a Build Profile and bundles filter on top of it
        static bool shipsProjectFile(const Project& project, const fs::path& projectRelative);
        // the modules Project Settings allow (`settings`: the build's settings, a Build Profile's snapshot or
        // the project); Always Include Modules keeps no other (ModuleUsageDetector::alwaysIncluded)
        static std::vector<std::string> settingsModules(const Project& settings, const Project& project);
    private:
        // the per-file rules of the lua tree's walk (shipsProjectFile asks them too)
        static bool luaTreeTakes(const fs::path& absolute, const fs::path& relPath, const fs::path& projectRoot,
                                 bool luaRootIsProjectRoot, bool luaRootIsAssetsRoot);
        // a walk's top-level folder that holds nothing of the build (S27 R31, the game tests' root)
        static bool leavesOutTopLevel(const fs::path& treeRoot, const fs::path& relPath, const fs::path& testRoot);
        fs::path getBuildCacheDir() const;
        // The compile tree every project with this build's kit and engine settings shares (the
        // engine and vendored objects built once), in the user cache; docs/specs/S33-build-speed.md R11
        fs::path getSharedBuildCacheDir() const;
        // Generator cmake will actually use: the project kit's, or with no
        // explicit -G, the CMAKE_GENERATOR environment variable cmake honors.
        std::string getEffectiveGenerator() const;

        bool checkTargetDir();
        bool prepareCacheTarget();
        bool configureBuild();
        // the build's job count: ExportConfig::buildJobs (0: automatic), within the machine's cap
        unsigned int effectiveBuildJobs() const;
        bool runBuild();
        // a Compile build's output staged beside its destination (S30 R7), swapped in by finishOutputStaging
        bool beginOutputStaging();
        bool finishOutputStaging();
        void abandonOutputStaging();
        fs::path finalDestinationDir;
        bool outputStaged = false;
        bool collectDesktopArtifacts();
        bool collectWebArtifacts();
        // the pthreads build next to the single-thread one, the cross-origin isolation
        // service worker, and the page's choice between the two
        bool collectWebThreadsArtifacts();

        // the build tree configureBuild and runBuild work in ("build", or "build-threads"), with
        // "-prebuilt" when it links a prebuilt engine library: the engine's own objects stay in the other
        std::string buildDirName = "build";
        fs::path buildTreeDir() const { return config.targetDir / (buildDirName + (prebuiltEngine ? "-prebuilt" : "")); }
        // S102: a compiled build's engine library (selectEngineLibrary): linked from prebuiltEngineDir,
        // with its variant's modules (kept by a fallback: the tree was generated with them); a configure
        // that refuses its fingerprint falls back (R7)
        bool prebuiltEngine = false;
        fs::path prebuiltEngineDir;
        std::vector<std::string> prebuiltModules;
        bool selectEngineLibrary();
        // the selection's archive installed (a libs dir's zip, or downloaded with progress and cancel)
        bool installEngineLibrary(EngineLibrarySelection& selection, const EngineLibraryEnvironment& environment, std::string& error);
        // R9: a source export's iOS Xcode project links the archive when the Xcode rule holds
        bool applyIosEngineLibrary(std::string& xcodeProject, const fs::path& xcodeDir);
        // R7: the prebuilt configure refused the archive: the reason, and the build continues in the shared tree;
        // false when the build must link it (R12: engine library prebuilt), which then fails with the reason
        bool fallBackFromPrebuiltEngine(const std::string& reason);
        // the pinned Linux toolchain's CMake arguments (R18, R20) for a Desktop build on Linux, unless
        // Preferences chose a compiler; none before engine/cmake/JasperLinuxClang.cmake exists
        std::vector<std::string> linuxToolchainArgs() const;
        // CMake options of that tree beyond the export's
        std::string extraCMakeArgs;
        bool collectSourceResourcePack();
        bool collectPackedTreeEntries(const fs::path& dir, std::vector<fs::path>& out, const fs::path& keep = fs::path());
        bool removeResourcePack(const fs::path& packPath);
        bool writeNativeResourcePack(const fs::path& outputPath, bool& created);
        // Test hook (JASPER_TEST_EXPORT_HOLD=<path>): waits before the scenes are read while <path> exists
        void holdForTest();
        bool loadAndCookAllScenes();
        // its first step: returns once `waiting` (reloads waiting for their model cook) is 0, or on cancel
        void waitForModelCooks(const std::function<int()>& waiting);
        // runs checkHtmlUIReferences(...) on htmlUIDocuments; setError on a broken reference
        bool checkHtmlUIReferences();
        // S37 R24: an event whose clip is missing is a build warning naming both
        void checkSoundEventClips();
        bool copyGenerated();
        bool writeCompiledContent();
        // S14: every texture source cooked for the families of the export, into
        // assets/je-cooked/<family>; a cook error fails the export, naming the file
        // S80 R35: Title Art outputs stale or missing before the textures cook
        bool prepareTitleArt();
        // S81: what the build's Realtime and Glyph Atlas titles need at runtime (after copyAssets)
        bool writeTitleArtRuntime();
        // the platforms this export builds for (buildPlatformName's names; a source export: all)
        std::vector<std::string> exportPlatformNames() const;
        bool cookTextures();
        // S53: every model source cooked for the families of the export, into
        // assets/je-cooked/models; a cook error fails the export, naming the file
        bool cookModels();
        // The audio cook: every shipped clip whose Compression Format resolves to Vorbis for the export's
        // platform is re-encoded in place (never bigger), on the build's jobs, through the cook cache;
        // `clips` (the import table) is resolved again at a cooked clip's new rate
        bool cookAudio(std::map<std::string, ClipImportSettings>& clips);
        static constexpr uint64_t AUDIO_COOK_CACHE_BYTES = 1ull << 30;
        // False, with the error set, when an asset sits where the engine loads an FBX's import
        // from (<relPath>.glb, relative to the assets)
        bool checkFbxImportPathFree(const fs::path& relPath);
        // S53 R21: the build's content (`contentRoot`'s assets and lua trees, before packing),
        // its engine files, and the report written next to the export
        void measureBuildContent(const fs::path& contentRoot);
        void measureBuildEngine(const fs::path& root);
        // build-size-tools: the report's id and time, each file's asset, the reachability walk
        // (R3, R4), the engine and total budgets (unless a content budget already stopped the build),
        // then build-report.json and its history entry (R6). False when it cannot be written or a
        // fail budget stops the export.
        bool writeBuildReport(const fs::path& outputDir, const std::string& method, bool engineMeasured = true);
        // R13: the size budgets of the content (content true, right after measureBuildContent) or
        // of the engine and total; false when a fail budget stopped the export (its report written)
        bool checkSizeBudgets(bool content, const fs::path& outputDir, const std::string& method);
        std::string buildReportPlatform() const;
        // each file's asset (main thread) and, with the index ready, why each asset ships
        void mapBuildReportAssets();
        // What walkTree() does after visiting an entry: enter it (a folder; a file goes on to the
        // next entry), skip what it holds, or stop the walk
        enum class TreeStep { Enter, Skip, Stop };
        using TreeVisitor = std::function<TreeStep(const fs::directory_entry& entry, const fs::path& relPath, bool isDirectory, const fs::path& real)>;
        // A tree as the editor reaches it (S68 R1, R2): each folder listed, a link of any kind entered
        // as a folder under its own name, so relPath (never canonicalized) is the path a scene or
        // script reads the file by; real is where the entry is on disk. A link to a folder that holds
        // it (it would hold itself) is left out with a warning. ec: the root could not be listed.
        // A folder that cannot be read for permission is left out with W-UNREADABLE-FOLDER; any other
        // listing error stops the walk, ec set and the folder in treeListFailure.
        void walkTree(const fs::path& root, const TreeVisitor& visit, std::error_code& ec);
        fs::path treeListFailure;
        // False, with the error set, when a trusted root of the project leads elsewhere than when it
        // was pinned: the game would ship whatever is there now
        bool checkRootsPinned();
        // S44: every .aseprite file imported (waited for on the main thread's importer); an import
        // that fails fails the export, naming the file
        bool gatherImportedAssets();
        // S44: the imports' sheets, pages and clips into assets/je-imported/ and its index.json
        bool copyImportedAssets(const fs::path& assetsDst);
        // S45 R19: every atlas built for the export's family, and the texture sheets' records
        bool gatherSpriteAtlases(const std::vector<std::string>& platforms);
        bool copyAssets();
        // S98 REQ-9, REQ-12: the plan on the main thread, then the FBX files it ships imported
        // (their linked textures ship with them); fails naming an FBX that cannot be imported
        bool planAssetStripping();
        // whether the plan leaves a project-relative file out (recorded once, with its bytes)
        bool leftOutOfBuild(const std::string& projectRelative, const fs::path& absolute);
        // .vert and .frag, and .glsl includes when the game compiles shaders at runtime: what
        // copyCustomShaderSources() ships and copyAssets() leaves to it (S98 REQ-11)
        static bool isShippedShaderSource(const fs::path& path, bool runtimeShaders);
        // a .cube LUT cooked to <destination's name>.jlut; false (warned) when it does not parse
        bool cookColorLut(const fs::path& source, const fs::path& destination);
        // S51 R34: the project's bitmap fonts' sources no asset references (main thread)
        void collectFontOnlySources();
        // a .bitmapfont or .fnt cooked to <destination>.jfont (lossless); false (warned) when it
        // does not load, and it ships as it is
        bool cookBitmapFont(const fs::path& relPath, const fs::path& destination);
        // S50: a .tileset written with each source's current path (its GUID resolved) and no GUIDs,
        // so the game loads its images by path; false (it ships as it is) when it does not parse or write
        bool writeResolvedTileset(const fs::path& source, const fs::path& destination);
        // S106 R138: a .tilerules a game reads, likewise with its rule layers' tilesets by path
        bool writeResolvedTileRules(const fs::path& source, const fs::path& destination);
        // S04: a reference of the build's scenes (and the prefabs and materials they use) that
        // resolves to no asset fails the export, listing each one, unless allowMissingAssets
        bool checkMissingAssets();
        // S04: assetmap.bin at the exported assets root, the runtime's GUID <-> path map
        bool writeAssetMap();
        // S95 REQ-24: je-dataassets.json at the exported assets root (the data classes and their
        // assets: DataAsset.loadAll); a Data Asset whose class is missing or does not ship is warned
        bool writeDataAssetIndex();
        // S95: a .dataasset written with its references' current paths (their GUIDs resolved), so a
        // game finds them by path too; false (it ships as it is) when it does not parse or write
        bool writeResolvedDataAsset(const fs::path& source, const fs::path& destination);
        // Runtime shader compilation builds a fork's variants from its sources, which it
        // reads from the build's assets at their project-relative paths: a script can
        // put any fork of the project on a mesh, so all of them ship
        bool copyCustomShaderSources();
        bool copyLua();
        bool copyCppScripts();
        // plugins/native/{android,apple,ios,macos,web} -> <export>/project/plugins/native/...
        // (mirrored: what the project no longer has goes); cpp/ ships as a script root
        bool copyNativePlugins();
        // the given platform folders of plugins/native mirrored below `destination`
        bool copyNativePluginFolders(const fs::path& destination, const std::vector<std::string>& platforms);
        bool copyEngine();
        bool writeExportSettingsScript(std::string& cmakeContent);
        bool writeAndroidProjectSettings();
        bool writeAppleProjectSettings();
        // the project's ios.icon and macos.icon over the template's default AppIcon slots
        bool writeAppleAppIcon(const fs::path& appIconSetDir);
        // The exported project's sources (scenes, prefabs, scene_scripts.cpp, C++ scripts) in
        // the Xcode app targets, with the include directories CMake gives the game target
        bool addXcodeProjectSources(std::string& xcodeProject);
        bool addXcodeProjectContent(std::string& xcodeProject);
        // The project's C++ standard and the scene capacities, as the CMake build sets them
        bool writeXcodeBuildSettings(std::string& xcodeProject);
        // Where the native plugins sit in an Xcode project: the source export's workspace (both
        // app targets, the copy in ../../project) or the prebuilt iOS player's template (its one
        // target, the copy next to it, JasperNative.h in include/)
        struct XcodeNativeLayout {
            fs::path nativeRoot;              // the copied plugins/native
            std::string pluginsPath;          // the same as a build setting path
            std::string engineHeaders;        // the folder of JasperNative.h
            std::string entitlements;         // CODE_SIGN_ENTITLEMENTS, relative to the project
            bool player = false;
            bool engineFrameworks = true;     // link appleEngineFrameworks (the template links its own)
        };
        // native plugins: plugins/native/{apple,ios,macos} sources and SDKs, system frameworks,
        // Swift packages, Swift settings, entitlements, deployment target
        bool addNativePluginsToXcode(std::string& xcodeProject, const XcodeNativeLayout& layout);
        // workspaces/xcode: the entitlements file and the CocoaPods Podfile (removed when unset)
        bool writeNativeAppleFiles();
        // ios.entitlements_xml as an entitlements plist at `path` (removed when unset)
        bool writeEntitlements(const fs::path& path);
        // The prebuilt iOS player's staged project: the game's Apple plugins, settings and privacy manifest
        bool addNativeToIosPlayer(const fs::path& projectDir);
        bool writeWindowsResourceFile(bool includeIcon);
        bool writeAppIcon();
        bool buildAndSaveShaders();
        // The third-party notices the shipped shaders need, under licenses/ (each removed when
        // not needed): shaders.com-LICENSE.txt when the shaders contain a UI effect (phase-5
        // spec 3.16), webgl-fluid-simulation-LICENSE.txt when they run Pavel Dobryakov's fluid
        // (shipsWebGLFluid). copyLicenses: the build's to the destination.
        // licenses/post-fx-LICENSE.txt likewise when they contain an uber pass with the VHS tape,
        // film damage or the Lens / Filmic grain (S13: adapted MIT shader code)
        bool writeEffectLicense();
        bool copyLicenses();
        // licenses/THIRD-PARTY-AUDIO.txt (with its build warnings) when a shipped clip has a provenance
        bool writeAudioCredits();
        // assets/je-audio-imports.json when any shipped clip has import settings
        bool writeAudioImports();
        // game-ui-localization.md D5, R21: the String Tables cooked into assets/l10n (nothing without tables)
        bool writeLocalization();
        // assets/je-dialogue.json: Project Settings > Dialogue's variable defaults (nothing without any)
        bool writeDialogueSettings();
        // VFX R105, AC53: each shipped .vfx rewritten without its `preview` and `library` members,
        // with its bake files beside it when the project has them (nothing without a .vfx)
        bool writeVisualEffects();
        bool localizationShipped = false;
        // the paths the export writes the notices to, relative to its root
        static const char* effectLicensePath();
        static const char* fluidLicensePath();
        // Pavel Dobryakov's WebGL-Fluid-Simulation (MIT) ships when either of these does: the
        // native FluidSimulation component (its FLUID variants: a scene or prefab of the export
        // has one) or the HTML UI `fluid` effect (its UI_EFFECT variants)
        bool shipsWebGLFluid() const;
        bool shipsFluidComponent() const;
        bool shipsFluidEffect() const;
        static const char* postFxLicensePath();
        static const char* openEngineLicensePath();
        // licenses/dynamiclighting-LICENSE.txt: every game links the light effects and presets (S105 R88)
        static const char* dynamicLightingLicensePath();
        // Every player links the CORTAO lookup table, even when it ships no AO shaders.
        static const char* cortaoLicensePath();
        // licenses/vfx-lab-LICENSE.txt when the export holds material ported from VFX.LAB (VFX
        // AC44): a Visual Effect program (a library:vfx_* custom shader or the vfx_screen pass) or
        // the library:halftone pass among the shaders, or a built-in pattern or sprite image
        // (assets/vfx/patterns, assets/vfx/sprites) among the copied assets
        static const char* vfxLicensePath();
        bool shipsVfxShaders() const;
        bool shipsVfxBuiltinImages() const;
        // that notice written or removed (writeEffectLicense's part for it)
        bool writeVfxLicense();

        // the first scene or prefab file of `project` with a Video Player playing an http(s) url ("" for
        // none: Android exports then need no INTERNET for videos)
        static std::string videoUrlScene(const Project& project);
        // Project-relative form of a script root, empty when it falls outside the project.
        fs::path scriptDirRelativePath(const fs::path& scriptDir) const;
        // Script roots inside the exported project, as copyCppScripts() lays them out.
        std::vector<std::string> getExportedScriptRoots() const;
        // target_include_directories() call putting the script roots on the exported game target.
        std::string buildScriptDirIncludes() const;


    public:
        // T2 R45: whether an asset of the project ships, as far as the noise module decides it. Noise Graphs
        // are recipes: they ship only when the game can load one at run time, and then all of them, since a
        // Lua string can name any. usage null: not known (a source export), which keeps everything.
        static bool shipsForNoise(const fs::path& relPath, const ModuleUsage* usage);
        // dialogue-graphs.md R15: .dialogue files ship only when the project needs the dialogue module
        static bool shipsForDialogue(const fs::path& relPath, const ModuleUsage* usage);
        // Why `dir` can't take an export of `project` ("" when it can): it is, or is inside, the
        // project, its assets or its Lua folder (the editor would import the exported files as
        // project assets), unless it is below a hidden folder or the project's top-level build/
        static std::string outputFolderRefusal(const Project* project, const fs::path& dir);
        // Adds the execute bits (owner, group, others) to each file, as a terminal needs them for
        // ./gradlew and ./jasperengine.py (an installed or unzipped editor may have lost them); a
        // no-op on Windows. False with error naming the file when one can't be changed.
        static bool ensureExecutable(const std::vector<fs::path>& files, std::string& error);
        // A macOS CMake build's plugin SDKs (NativePlugins::macosSdks of projectRoot's
        // plugins/native) beside its executable in `destination`: the dynamic frameworks in
        // Frameworks/ (the executable's rpath), the resource bundles beside it, as the exported
        // CMake's post-build step lays them out; frameworks an earlier build embedded go
        static bool copyMacosNativeSdks(const fs::path& projectRoot, const fs::path& destination, std::string& error);

        // a scene or prefab file's text: a Video Player with an http(s) url
        static bool hasUrlVideoPlayer(const std::string& sceneText);
        // the first of `files` (relative to `root`: Lua, C++ scripts, HTML UI documents) that may
        // play a URL video (sets a Video Player's url, an HTML <video> of an http(s) URL); ""
        static std::string scriptVideoUrlFile(const std::filesystem::path& root, const std::vector<std::filesystem::path>& files);

        // a PNG copied (read once) without its jasper.* text chunks (util/PngEditorChunks.h; one
        // without them, or not a well-formed PNG, as it is); false when it is not a .png or could
        // not be read or written this way (the caller then copies the file)
        static bool copyPngWithoutEditorChunks(const std::filesystem::path& source, const std::filesystem::path& destination);
        // a .woff / .woff2 written as the sfnt it encodes (titlefonts::decodeWebFont), at the same
        // path: players have no web font decoder. False when it is not a web font, or (warned with
        // the decoder's reason) cannot be decoded or written; the caller then copies it as it is
        static bool shipWebFontDecoded(const std::filesystem::path& source, const std::filesystem::path& destination);
        // dialogue-graphs.md R16: a .dialogue written to `destination` as its compiled program
        // (dialogue::Program::cook), which the game reads at `assetPath` without parsing JSON; false
        // with `error` when it does not compile (the caller ships it as it is: the game logs the same)
        static bool cookDialogue(const std::filesystem::path& source, const std::filesystem::path& destination, const std::string& assetPath,
                                 std::string& error);
        // What the HTML/CSS of each UI Document refers to (HtmlUIDependencies): a missing
        // file, a path outside the assets directory or a remote URL is an error with
        // file:line:column (project-relative); an absolute path is a warning. documents =
        // {where it is used, asset-relative filename}. False when there are errors.
        static bool checkHtmlUIReferences(const fs::path& projectPath, const fs::path& assetsPath,
                                          const std::vector<std::pair<std::string, std::string>>& documents,
                                          std::vector<std::string>& errors, std::vector<std::string>& warnings);

        Exporter();
        ~Exporter();

        void startExport(Project* project, const ExportConfig& config);
        // the last Player build's report
        ExportResult getResult() const;
        // R5: Prebuilt unless the project has C++ script sources, a ProjectBuild.cmake, capacities
        // above the player's, a feature the player lacks, or the user forced Compile. `player`
        // may be null (no runtime installed: the capacities are the engine defaults)
        static BuildMethodChoice chooseBuildMethod(Project* project, const ExportConfig& config, const PlayerInfo* player);
        // the runtime id a Player build of this config uses
        static std::string playerIdFor(const ExportConfig& config, bool development);
        // S102: what a compiled build of `project` for that target would ask of the engine libraries,
        // before its scenes are read (the modules Project Settings allow: a C++-script game's)
        static EngineLibraryRequest engineLibraryRequestFor(Project* project, BuildPlatform platform, const std::string& backend, bool development);
        bool exportProject(Project* project, const ExportConfig& config);
        // Compiles config.selectedShaderKeys into config.targetDir; sourceProject (may be null)
        // resolves the custom shaders those keys name
        bool generateShaders(const ExportConfig& config, Project* sourceProject = nullptr);
        void cancelExport();
        ExportProgress getProgress() const;
        bool isRunning() const;

        // Sets every CLANG_CXX_LANGUAGE_STANDARD of an Xcode project to gnu++<standard>;
        // false when the project has none
        static bool applyXcodeCxxStandard(std::string& pbxproj, int standard);
        // S102 R9: the Xcode workspace's "JasperEngine iOS" app links the prebuilt engine library
        // (`framework`, SRCROOT-relative) instead of building jasperengine-ios and its libraries: it
        // compiles the archive's per-game units (engine-relative) itself, with the archive's engine
        // definitions and include directories (its fingerprint's), and a build phase refuses an
        // Xcode older than `xcodeFloor`. False with the reason when the template lacks what it edits
        struct XcodeEngineLibrary {
            std::string framework;                      // "ios/JasperEngine.xcframework"
            std::vector<std::string> perGameUnits;      // "core/pool/ShaderPool.cpp"
            std::vector<std::string> definitions;       // "JASPERENGINE_PHYSICS_3D", "JASPERENGINE_VOXEL=1"
            std::vector<std::string> includes;          // engine-relative: "core", "libs/rmlui/Include"
            std::string xcodeFloor = "26.1.1";
        };
        static bool applyXcodeEngineLibrary(std::string& pbxproj, const XcodeEngineLibrary& library, std::string& error);
        // the archive's fingerprint inputs (lib/fingerprint.txt): its engine unit's definitions and
        // its engine-relative include directories
        static void readEngineLibraryCompileInputs(const std::string& fingerprintText, std::vector<std::string>& definitions,
                                                   std::vector<std::string>& includes);
        // The system frameworks the engine links on iOS (true) or macOS: every Apple build path
        // links them (engine/CMakeLists.txt keeps the iOS list too, AppleTemplatesTest)
        static const std::vector<std::string>& appleEngineFrameworks(bool ios);
        // Native Plugins Info.plist entries (replacing keys), then raw <key>..</key> pairs
        static void applyNativePlistEntries(std::string& plist, const std::map<std::string, NativePlistValue>& entries,
                                            const std::string& rawXml);
        // Player > Resolution and Presentation in an iOS Info.plist, the source export's and a prebuilt
        // player's alike: UISupportedInterfaceOrientations and its ~ipad key (the allowed set, the
        // default first) and UIRequiresFullScreen; true when that is on
        static bool applyIosOrientations(std::string& plist, const PresentationSettings& presentation);
        // An iOS app icon's RGBA made opaque, as the App Store requires: composited over the flat
        // background of the engine's default icons (tools/make_logo_art.py BACKGROUND)
        static void flattenAppIcon(std::vector<unsigned char>& rgba);
        static std::string getShaderDisplayName(ShaderType type, uint64_t properties, uint16_t customId = 0);
        static std::string getCMakeGraphicBackend(::jasperengine::ShaderBackend backend);
        static EmsdkInfo detectEmsdk(const std::string& overridePath);
        // the manifest names of the Android permission keys and orientations (a Compile build's
        // AndroidManifest.xml and a prebuilt package's alike)
        static const char* androidPermissionName(const std::string& key);
        // The <uses-permission> names ("android.permission.INTERNET") of an Android build of `project` with
        // these settings, whichever way it is packaged: a Gradle project, a prebuilt player, an Android
        // Compile template (#1133, #1032). The ticked ones; INTERNET (and ACCESS_NETWORK_STATE) for Internet
        // Access "require", a Development Build (the remote console), Http in the code that ships or a video
        // URL; VIBRATE and ACCESS_NETWORK_STATE for the scripts' System.vibrate and getInternetReachability.
        // `codeDirs` (below `codeRoot`) hold the Lua, HTML UI documents and C++ scripts the build ships. With
        // `report`, each addition is logged and native plugins without INTERNET are warned about
        static std::vector<std::string> androidManifestPermissions(const Project& project, const AndroidProjectSettings& android,
                                                                    bool development, const fs::path& codeRoot,
                                                                    const std::vector<fs::path>& codeDirs, bool report = true);
        // Project Settings > Player > Allow Insecure HTTP (plain http://) as every route of a build declares it to the
        // platform: Android's network security config (localhost always; other hosts only when allowed) and Apple's
        // App Transport Security in an Info.plist (local networking, or arbitrary loads when allowed)
        static std::string androidNetworkSecurityConfig(bool allowInsecureHttp);
        static void writeAppTransportSecurity(std::string& plist, bool allowInsecureHttp);
        static std::string escapeXml(const std::string& value);
        // Player > Microphone Usage Description (docs/specs/microphone-capture.md R16-R19): what a build
        // declares only when it is set. The Android permission keys with record_audio added; an Apple
        // Info.plist's NSMicrophoneUsageDescription set to it, or removed (Native Plugins plist entries,
        // applied after, may still set one); macOS's audio-input entitlement in an entitlements plist (or
        // taken out); and the iOS session bridge (engine/platform/apple/ios/MicrophoneSessionIOS.m) that
        // a declaring iOS game compiles
        static std::set<std::string> androidPermissionsWithMicrophone(std::set<std::string> permissions, bool microphone);
        static void applyMicrophoneUsage(std::string& plist, const std::string& usage);
        static std::string applyMicrophoneEntitlement(std::string entitlements, bool microphone);
        static std::string microphoneSessionSource();
        // the bridge's file in an Xcode build's plugins/native/ios (written or removed)
        static constexpr const char* MICROPHONE_SESSION_FILE = "JasperEngineMicrophone.m";
        // a prebuilt web page: the markers filled, the head additions of the Compile shell, the loader tag
        static std::string composeWebPage(std::string page, const std::string& title, const std::string& headInclude, bool resize,
                                          bool hideUi, bool favicon, int canvasWidth, int canvasHeight, bool threads,
                                          const std::string& nativeScripts = "");
        // Web native plugins, the same for both build methods: the JasperNative stub (first in
        // <head>: scripts may register before the engine starts), the plugins/native/web/*.js
        // file names in name order, and the <script> tags of web.script_urls then of those files
        // (served from plugins/ next to the page)
        static const char* webNativeStub();
        static std::vector<std::string> webNativePluginFiles(const fs::path& webPluginsDir);
        // the drop-in plugin folders' web/*.js below plugins/native (nativeRoot): "AdsKit/ads.js",
        // in plugin-name order; the page loads them from plugins/<Name>/ after the flat ones
        static std::vector<std::string> webNativeFolderFiles(const fs::path& nativeRoot);
        static std::string webNativeScripts(const std::vector<std::string>& scriptUrls, const std::vector<std::string>& files);
        // What emcmake.py adds to a CMake configure: the Emscripten toolchain file, node as the
        // cross-compiling emulator, and on Windows a generator (emscriptenWindowsGeneratorArgs).
        // `env` is the environment CMake runs in (emscriptenEnvironment). error set when it can't.
        static std::vector<std::string> emscriptenCMakeArgs(const EmsdkInfo& sdk, bool generatorGiven,
                                                            const CommandRunner::Environment& env, std::string& error);
        // emcmake.py's Windows generator choice (platform-independent, for tests): nothing when a
        // generator is given or CMAKE_GENERATOR is set in `env`; else -G "MinGW Makefiles" when
        // mingw32-make is on env's PATH (';'-separated), else -G Ninja when ninja is, else Ninja
        // with CMAKE_MAKE_PROGRAM when visualStudioNinja (CommandRunner::findVisualStudioNinja)
        // is given; else error.
        static std::vector<std::string> emscriptenWindowsGeneratorArgs(const CommandRunner::Environment& env, bool generatorGiven,
                                                                       std::string& error, const fs::path& visualStudioNinja = {});
        // Windows Web builds: the first file or folder below `roots` (what the build copies or
        // compiles: assets, Lua, C++ script folders) whose path holds '%' or '"' (emcc.bat runs
        // through cmd.exe), as a refusal; "" when none. At most maxEntries are looked at: more is
        // refused too (it can't be checked). Platform-independent; webTreeRefusal applies it on
        // Windows only.
        static std::string webTreePathRefusal(const std::vector<fs::path>& roots, size_t maxEntries = 200000);
        static std::string webTreeRefusal(const std::vector<fs::path>& roots);
        // The folders a Web build of `project` takes files from (assets, Lua, C++ script folders)
        static std::vector<fs::path> webSourceRoots(const Project* project);
        // The environment the SDK's tools run in: this process's, with the SDK folders first on
        // PATH and EMSDK / EM_CONFIG / EMSDK_NODE / EMSDK_PYTHON set (what emsdk_env sets)
        static CommandRunner::Environment emscriptenEnvironment(const EmsdkInfo& sdk);
        // A Web build on Windows still runs emcc.bat (the SDK's compiler driver) through cmd.exe,
        // via CMake / Ninja / make, and cmd.exe expands %VAR% even inside quotes: "" when none of
        // `paths` (the project, the build tree, the output folder) holds '%' or '"', else the
        // refusal naming the first that does. Platform-independent; applied on Windows only
        // (webBuildRefusal).
        static std::string webPathRefusal(const std::vector<fs::path>& paths);
        // webPathRefusal on Windows, "" elsewhere
        static std::string webBuildRefusal(const std::vector<fs::path>& paths);
        // The build tree of `project`'s exports in `mode` (<internal>/export/desktop|web)
        static fs::path buildCacheDirFor(Project* project, ExportMode mode);

        // The Desktop player the last export produced (destination folder / name fixed when the
        // export started); empty when none was.
        fs::path getProducedExecutable() const;
    };

}
