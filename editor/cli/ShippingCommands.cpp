// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ShippingCommands.h"

#include "AppSettings.h"
#include "EditorHost.h"
#include "Exporter.h"
#include "Engine.h"
#include "Out.h"
#include "Platform.h"
#include "Project.h"
#include "bundle/BundleCatalogFile.h"
#include "bundle/BundleContentCipher.h"
#include "bundle/BundleKeys.h"
#include "bundle/BundleManifest.h"
#include "bundle/BundlePack.h"
#include "bundle/BundleTable.h"
#include "cli/CommandLine.h"
#include "cook/BuildReport.h"
#include "io/JPak.h"
#include "player/PlayerModules.h"
#include "serialization/CookedScene.h"
#include "util/Sha256.h"
#include "cook/RuntimeFieldsEmitter.h"
#include "io/AtomicFile.h"
#include "platform/ExternalTools.h"
#include "mcp/tools/BuildDevices.h"
#include "platform/DeviceRunner.h"
#include "players/PlayerRuntimes.h"
#include "export/EngineLibrary.h"
#include "util/ZipArchive.h"
#include "pool/ShaderPool.h"
#include "publish/Publishing.h"
#include "shader/ShaderBuilder.h"

#include "json.hpp"
#include "util/FileUtils.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <thread>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#if defined(_WIN32)
    #ifndef NOMINMAX
    #define NOMINMAX
    #endif
    #include <windows.h>
    #include <fcntl.h>
    #include <io.h>
#else
    #include <fcntl.h>
    #include <unistd.h>
#endif

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;
using nlohmann::ordered_json;

namespace {

    // the GUI-subsystem editor on Windows gets its parent's console back for a CLI command
    void attachConsole() {
#if defined(_WIN32)
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            FILE* out = nullptr;
            FILE* err = nullptr;
            (void)freopen_s(&out, "CONOUT$", "w", stdout);
            (void)freopen_s(&err, "CONOUT$", "w", stderr);
        }
#endif
    }

    // While a build runs, the engine's and exporter's log lines go to stderr: stdout carries only
    // the result (`key: value` lines or --json)
    class StdoutToStderr {
    public:
        StdoutToStderr() {
            std::cout.flush();
            std::fflush(stdout);
#if defined(_WIN32)
            saved = _dup(1);
            const int target = _dup(2);
            if (target >= 0) {
                _dup2(target, 1);
                _close(target);
            }
#else
            saved = dup(1);
            const int target = dup(2);
            if (target >= 0) {
                dup2(target, 1);
                close(target);
            }
#endif
        }
        ~StdoutToStderr() { restore(); }
        void restore() {
            std::cout.flush();
            std::fflush(stdout);
            if (saved < 0) return;
#if defined(_WIN32)
            _dup2(saved, 1);
            _close(saved);
#else
            dup2(saved, 1);
            close(saved);
#endif
            saved = -1;
        }
        StdoutToStderr(const StdoutToStderr&) = delete;
        StdoutToStderr& operator=(const StdoutToStderr&) = delete;

    private:
        int saved = -1;
    };

    struct EngineRuntimeGuard {
        Project& project;
        ~EngineRuntimeGuard() {
            // the project's scenes and their renders go while the engine runs: ~Project, which
            // comes after this guard, leaves them to the process exit
            project.releaseScenes();
            ShaderPool::setShaderBuilder(nullptr);
            ShaderBuilder::requestShutdown();
            Engine::systemShutdown();
        }
    };

    struct EditorHostOverrideGuard {
        EditorHost* previousHost = nullptr;
        explicit EditorHostOverrideGuard(EditorHost* host): previousHost(&getEditorHost()) { setEditorHost(host); }
        ~EditorHostOverrideGuard() { setEditorHost(previousHost); }
    };

    bool takeValue(int argc, char** argv, int& i, std::string& value, const std::string& command) {
        if (i + 1 >= argc) {
            std::fprintf(stderr, "%s: %s needs a value\n", command.c_str(), argv[i]);
            return false;
        }
        value = argv[++i];
        return true;
    }

    std::string envOr(const char* name, const std::string& fallback = "") {
        const char* value = std::getenv(name);
        return value && *value ? std::string(value) : fallback;
    }

    // the scene of --start-scene: an id, or a scene's name or file
    uint32_t sceneIdOf(const Project& project, const std::string& requested) {
        if (requested.empty()) return 0;
        char* end = nullptr;
        const unsigned long id = std::strtoul(requested.c_str(), &end, 10);
        if (end && *end == '\0' && id > 0) return static_cast<uint32_t>(id);
        for (const SceneProject& scene : project.getScenes())
            if (scene.name == requested || scene.filepath.stem().string() == requested || scene.filepath.generic_string() == requested)
                return scene.id;
        return 0;
    }

    void printBuildUsage(const char* executableName) {
        std::printf(
            "Usage: %s build --project P --platform <windows|linux|macos|android|ios|web> --out D [options]\n"
            "       %s build --project P --profile <name> [--out D] [options]\n"
            "Builds a game: with a prebuilt player when the project needs no native code, else from source (S30).\n"
            "  --profile name           a Build Profile (EditorSettings/BuildProfiles): its platform, backend,\n"
            "                           flavour and Output Folder; a --platform that differs exits 2\n"
            "  --backend b              glcore, gles3, vulkan, d3d11 or metal (default: the platform's first)\n"
            "  --method m               auto (default: the project's), prebuilt or compile\n"
            "  --engine-library e       a compiled build's engine: auto (default: the project's), prebuilt (fail\n"
            "                           listing why it cannot be used) or local (compile the engine)\n"
            "  --engine-libs-dir D      where local engine library archives are (also JASPER_ENGINE_LIBS_DIR)\n"
            "  --development            the development flavour (the profiler, --profile)\n"
            "  --pack                   the content in content.jpak\n"
            "  --android-format f       aab (Google Play: one ABI per device), apk-per-abi, or apk (one\n"
            "                           universal APK of every ABI). Default: Project Settings > Android\n"
            "  --start-scene s          the scene the game starts with (id or name)\n"
            "  --players-dir D          where the player runtimes are (also JASPER_PLAYERS_DIR)\n"
            "  --allow-player-mismatch  a player of another engine version (engine development only)\n"
            "  --ios-simulator          an unsigned simulator .app instead of an archive\n"
            "  --allow-missing-assets   build even when a scene references a missing asset\n"
            "  --rebuild-android-template  build the project's Android template again with Gradle (Android SDK projects)\n"
            "  --android-full-gradle    Android SDK projects: a full Gradle build of the template's project instead of\n"
            "                           the repack (what S103 AC7 compares the repack with)\n"
            "  --run-device d           Build And Run on a device: an adb serial or simulator UDID, auto (the\n"
            "                           only usable one) or web; a Development Build patches the installed app\n"
            "  --no-patch               with --run-device: a full install, never Patch And Run\n"
            "  --run-seconds S          with --run-device: follow its log for S seconds (default 0: return\n"
            "                           once it launched; web: serve the page until interrupted)\n"
            "  --bundle name|all        export content bundles (docs/specs/content-bundles.md) instead of a player:\n"
            "                           <out>/<name>-<platform>[-<backend>].jbundle each, signed with the project's key,\n"
            "                           merged into <out>/bundles-<platform>[-<backend>].jcatalog, with a .report.json\n"
            "  --stamp n                the bundles' build stamp (default: SOURCE_DATE_EPOCH, else now, UTC seconds):\n"
            "                           the newest stamp wins on a device; the same stamp gives the same bytes\n"
            "  --json                   the result as JSON\n"
            "With --bundle: prints bundle (name and file), bundle_bytes (download, unpacked, also in other bundles),\n"
            "catalog, report and warning lines; exits 1 naming the cause and the fix when a bundle cannot export.\n"
            "Otherwise prints method, compile_reason, android_route, android_template, abis (an Android compile), engine_library\n"
            "(prebuilt <id>, or local (<reason>)), player, modules (the engine modules the build ships), left_out,\n"
            "module (why one is needed), output, executable, content_manifest, artifact, signed (Windows Code Signing),\n"
            "warning and note\n"
            "lines (and profile: with --profile; device:, installed: and url: with --run-device); exits 1 when the\n"
            "build or the device run fails, 2 on bad arguments.\n",
            executableName, executableName);
    }

}

// ---------------------------------------------------------------- build

int ShippingCommands::runBuild(int argc, char** argv, const char* executableName) {
    attachConsole();
    EditorHostOverrideGuard hostOverride(nullptr);
    fs::path projectPath, out, playersDir, engineLibsDir;
    std::string engineLibrary = "auto";
    std::string platformName, backend, method = "auto", androidFormat, startScene, profileName, runDevice;
    bool noPatch = false;
    double runSeconds = 0.0;
    bool development = false, pack = false, json = false, mismatch = false, simulator = false, allowMissing = false;
    bool rebuildAndroidTemplate = false, androidFullGradle = false;
    std::string bundleName;
    uint64_t bundleStamp = 0;
    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i];
        std::string value;
        if (arg == "-h" || arg == "--help") {
            printBuildUsage(executableName);
            return 0;
        } else if (arg == "--bundle") {
            if (!takeValue(argc, argv, i, bundleName, "build")) return 2;
        } else if (arg == "--stamp") {
            if (!takeValue(argc, argv, i, value, "build")) return 2;
            char* end = nullptr;
            const unsigned long long stamp = std::strtoull(value.c_str(), &end, 10);
            if (value.empty() || !end || *end != '\0' || stamp == 0) {
                std::fprintf(stderr, "build: --stamp is a positive number of UTC seconds (got %s)\n", value.c_str());
                return 2;
            }
            bundleStamp = static_cast<uint64_t>(stamp);
        } else if (arg == "--project") {
            if (!takeValue(argc, argv, i, value, "build")) return 2;
            projectPath = CommandLine::projectArgPath(value);
        } else if (arg == "--platform") {
            if (!takeValue(argc, argv, i, platformName, "build")) return 2;
        } else if (arg == "--profile") {
            if (!takeValue(argc, argv, i, profileName, "build")) return 2;
        } else if (arg == "--out") {
            if (!takeValue(argc, argv, i, value, "build")) return 2;
            out = CommandLine::absoluteArgPath(value);
        } else if (arg == "--backend") {
            if (!takeValue(argc, argv, i, backend, "build")) return 2;
        } else if (arg == "--method") {
            if (!takeValue(argc, argv, i, method, "build")) return 2;
        } else if (arg == "--engine-library") {
            if (!takeValue(argc, argv, i, engineLibrary, "build")) return 2;
        } else if (arg == "--engine-libs-dir") {
            if (!takeValue(argc, argv, i, value, "build")) return 2;
            engineLibsDir = CommandLine::absoluteArgPath(value);
        } else if (arg == "--android-format") {
            if (!takeValue(argc, argv, i, androidFormat, "build")) return 2;
        } else if (arg == "--start-scene") {
            if (!takeValue(argc, argv, i, startScene, "build")) return 2;
        } else if (arg == "--players-dir") {
            if (!takeValue(argc, argv, i, value, "build")) return 2;
            playersDir = CommandLine::absoluteArgPath(value);
        } else if (arg == "--development") {
            development = true;
        } else if (arg == "--pack") {
            pack = true;
        } else if (arg == "--json") {
            json = true;
        } else if (arg == "--allow-player-mismatch") {
            mismatch = true;
        } else if (arg == "--ios-simulator") {
            simulator = true;
        } else if (arg == "--allow-missing-assets") {
            allowMissing = true;
        } else if (arg == "--rebuild-android-template") {
            rebuildAndroidTemplate = true;
        } else if (arg == "--android-full-gradle") {
            androidFullGradle = true;
        } else if (arg == "--run-device") {
            if (!takeValue(argc, argv, i, runDevice, "build")) return 2;
        } else if (arg == "--no-patch") {
            noPatch = true;
        } else if (arg == "--run-seconds") {
            if (!takeValue(argc, argv, i, value, "build")) return 2;
            char* end = nullptr;
            runSeconds = std::strtod(value.c_str(), &end);
            if (!end || *end != '\0' || runSeconds < 0.0 || runSeconds > 86400.0) {
                std::fprintf(stderr, "build: --run-seconds is 0 to 86400 seconds (got %s)\n", value.c_str());
                return 2;
            }
        } else {
            std::fprintf(stderr, "build: unknown argument %s (try --help)\n", arg.c_str());
            return 2;
        }
    }
    ExportConfig config;
    config.mode = ExportMode::Player;
    if (projectPath.empty() || (profileName.empty() && (platformName.empty() || out.empty()))) {
        std::fprintf(stderr, "build: --project, and --platform and --out (or --profile) are required (try --help)\n");
        return 2;
    }
    if (!platformName.empty() && !parseBuildPlatform(platformName, config.platform)) {
        std::fprintf(stderr, "build: unknown platform %s (windows, linux, macos, android, ios, web)\n", platformName.c_str());
        return 2;
    }
    if (!parseBuildMethod(method, config.method)) {
        std::fprintf(stderr, "build: --method is auto, prebuilt or compile (got %s)\n", method.c_str());
        return 2;
    }
    if (!parseEngineLibraryMode(engineLibrary, config.engineLibrary)) {
        std::fprintf(stderr, "build: --engine-library is auto, prebuilt or local (got %s)\n", engineLibrary.c_str());
        return 2;
    }
    config.engineLibsDir = engineLibsDir;
    if (!androidFormat.empty() && !parseAndroidFormat(androidFormat, config.androidFormat)) {
        std::fprintf(stderr, "build: --android-format is aab, apk-per-abi or apk (got %s)\n", androidFormat.c_str());
        return 2;
    }
    if (!backend.empty() && normalizeBackend(backend).empty()) {
        std::fprintf(stderr, "build: unknown backend %s (glcore, gles3, vulkan, d3d11, metal)\n", backend.c_str());
        return 2;
    }
    config.destinationDir = out;
    config.graphicBackend = backend;
    config.developmentBuild = development;
    config.packNativeResources = pack;
    config.playersDir = playersDir;
    config.allowPlayerMismatch = mismatch;
    config.iosSimulator = simulator;
    config.allowMissingAssets = allowMissing;
    config.rebuildAndroidTemplate = rebuildAndroidTemplate;
    config.androidFullGradle = androidFullGradle;
    config.keystorePassword = envOr("JASPER_ANDROID_KS_PASS");
    config.keyPassword = envOr("JASPER_ANDROID_KEY_PASS");

    if ((noPatch || runSeconds > 0.0) && runDevice.empty()) {
        std::fprintf(stderr, "build: --no-patch and --run-seconds go with --run-device (try --help)\n");
        return 2;
    }
    if (bundleStamp != 0 && bundleName.empty()) {
        std::fprintf(stderr, "build: --stamp goes with --bundle (try --help)\n");
        return 2;
    }
    if (!bundleName.empty() && !runDevice.empty()) {
        std::fprintf(stderr, "build: --bundle exports bundle files; it does not run on a device (try --help)\n");
        return 2;
    }
    config.bundle = bundleName;
    config.bundleStamp = bundleStamp;

    bool ok = false;
    int exitCode = 1;
    ExportResult result;
    std::string error;
    std::shared_ptr<mcp::builddevice::BuildDeploy> deploy;
    {
        StdoutToStderr quiet;
        Out::setConsoleWindow(nullptr);
        AppSettings::initialize();
        Project project;
        auto platform = std::make_unique<Platform>(&project);
        Engine::systemInit(argc, argv, platform.get());
        EngineRuntimeGuard engineRuntime{project};
        Engine::pauseGameEvents(true);
        Engine::setAsyncLoading(true);
        ShaderPool::setShaderBuilder([projectPtr = &project](ShaderKey shaderKey) -> ShaderBuildResult {
            static ShaderBuilder builder;
            return builder.buildShader(shaderKey, projectPtr);
        }, &ShaderBuilder::getRunningBuildCount);
        project.setSkipProjectLock(true);
        if (!project.loadProject(projectPath, false)) {
            error = "cannot load the project " + projectPath.string();
        } else {
            config.assetsDir = project.getAssetsDir();
            config.luaDir = project.getLuaDir();
            config.startSceneId = sceneIdOf(project, startScene);
            // no --android-format: the project's (Project Settings > Android > Package Format)
            if (androidFormat.empty()) parseAndroidFormat(project.getAndroidProjectSettings().packageFormat, config.androidFormat);
            // a Build Profile supplies the platform, backend, flavour and folder; an explicit one that differs is refused
            const BuildPlatform asked = config.platform;
            const std::string askedBackend = normalizeBackend(config.graphicBackend);
            bool profileOk = true;
            if (!profileName.empty()) {
                if (!applyBuildProfile(project, profileName, config, error)) {
                    profileOk = false;
                } else if (!platformName.empty() && asked != config.platform) {
                    error = "--platform " + platformName + " differs from Build Profile '" + config.buildProfile + "', which builds for " +
                            buildPlatformName(config.platform);
                    profileOk = false;
                } else if (!backend.empty() && askedBackend != normalizeBackend(config.graphicBackend)) {
                    error = "--backend " + backend + " differs from Build Profile '" + config.buildProfile + "' (" + config.graphicBackend + ")";
                    profileOk = false;
                } else {
                    if (!out.empty()) config.destinationDir = out;
                    if (config.destinationDir.empty()) {
                        error = "--out is needed: Build Profile '" + config.buildProfile + "' has no Output Folder";
                        profileOk = false;
                    }
                }
                if (!profileOk) exitCode = 2;
            }
            if (!profileOk) {
                // the reason is in error, the exit code 2
            } else if (!startScene.empty() && config.startSceneId == 0) {
                error = "--start-scene " + startScene + ": no scene of that id or name";
            } else {
                // --run-device: the device first (its ABI, patch or full install), then the build
                if (!runDevice.empty()) {
                    std::string pickError;
                    const std::vector<platform::RunDevice> devices = platform::devicesOf(config.platform, std::max(project.getAndroidProjectSettings().minSdk, AndroidProjectSettings::MIN_SDK_FLOOR));
                    const platform::RunDevice* device = platform::pickDevice(devices, config.platform, runDevice, pickError);
                    if (!device) error = "--run-device: " + pickError;
                    else deploy = mcp::builddevice::prepare(&project, config, *device, noPatch ? std::optional<bool>(false) : std::nullopt, error);
                    if (deploy) {
                        config.contentOnly = deploy->patch;
                        config.androidRunAbi = deploy->patch ? std::string() : deploy->androidAbi;
                        if (config.platform == BuildPlatform::IOS) config.iosSimulator = true;
                        if (!deploy->fullBecause.empty() && !deploy->patch && !noPatch) Out::info("Build And Run installs in full: %s", deploy->fullBecause.c_str());
                    }
                }
                if (runDevice.empty() || deploy) {
                    Exporter exporter;
                    ok = exporter.exportProject(&project, config);
                    result = exporter.getResult();
                    if (!ok) error = exporter.getProgress().errorMessage;
                }
                if (ok && deploy) {
                    ok = mcp::builddevice::deploy(*deploy, project.getProjectPath(), result, config, [](const std::string& step) { Out::info("%s", step.c_str()); });
                    if (!ok) error = "the run on " + deploy->device.name + " failed: " + deploy->result.error;
                    // its log until it exits, or for --run-seconds
                    const auto start = std::chrono::steady_clock::now();
                    // (the web page is served by this process: without --run-seconds it serves until interrupted)
                    const bool serving = deploy->device.kind == platform::RunDeviceKind::Browser;
                    if (ok && serving && runSeconds <= 0.0) Out::info("Serving %s until interrupted (Ctrl+C)", deploy->result.url.c_str());
                    while (ok && (runSeconds > 0.0 || serving)) {
                        const std::optional<platform::DeviceRunState> state = platform::DeviceRuns::get().state(deploy->device.id);
                        if (!state || !state->running) break;
                        if (runSeconds > 0.0 && std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() >= runSeconds) break;
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    }
                    if (ok) {
                        const std::optional<platform::DeviceRunState> state = platform::DeviceRuns::get().state(deploy->device.id);
                        if (state && state->crashed) {
                            ok = false;
                            error = deploy->device.name + " crashed: " + (state->fatalLines.empty() ? std::string("see its log") : state->fatalLines.front());
                        }
                    }
                    // the game keeps running; nothing follows it once the command returns
                    platform::DeviceRuns::get().releaseAll();
                }
            }
        }
    }
    if (json) {
        ordered_json report;
        report["ok"] = ok;
        if (!result.buildProfile.empty()) report["profile"] = result.buildProfile;
        report["method_used"] = buildMethodName(result.methodUsed);
        report["compile_reasons"] = result.compileReasons;
        report["carried"] = result.carried;
        report["player_id"] = result.playerId;
        // R60 of docs/specs/content-bundles.md: the release check of the build's binaries
        if (!result.symbolCheck.empty()) report["symbol_check"] = result.symbolCheck;
        // S103 R15: an Android Compile build's route, template and ABIs
        if (result.androidRoute != AndroidRoute::None) {
            report["android_route"] = androidRouteName(result.androidRoute);
            if (!result.androidTemplate.empty()) report["android_template"] = result.androidTemplate;
            report["android_abis"] = result.androidAbis;
        }
        // S102 R12: the compiled build's engine library
        if (!result.engineLibrary.empty()) {
            report["engine_library"] = result.engineLibrary;
            report["engine_library_id"] = result.engineLibraryId;
            report["engine_library_reasons"] = result.engineLibraryReasons;
            if (!result.engineLibraryNext.empty()) report["next"] = result.engineLibraryNext;
        }
        report["modules"] = result.modules;
        report["modules_left_out"] = result.modulesLeftOut;
        ordered_json evidence = ordered_json::array();
        for (const ModuleEvidence& item : result.moduleEvidence)
            evidence.push_back({{"module", item.module}, {"where", item.where}, {"what", item.what}});
        report["module_evidence"] = evidence;
        report["output"] = result.outputDir.string();
        report["executable"] = result.executable.string();
        report["content_manifest"] = result.contentManifest.string();
        // content-bundles R44, R58: the protection the build applied
        if (!result.protection.empty()) report["protection"] = result.protection;
        if (!result.signingTool.empty()) report["signed"] = {{"tool", result.signingTool}, {"files", result.signedFiles}, {"kept", result.signingKept}};
        ordered_json artifacts = ordered_json::array();
        for (const fs::path& artifact : result.artifacts) artifacts.push_back(artifact.string());
        report["artifacts"] = artifacts;
        ordered_json warnings = ordered_json::array();
        for (const BuildWarning& warning : result.warnings) warnings.push_back({{"code", warning.code}, {"message", warning.message}});
        report["warnings"] = warnings;
        report["notes"] = result.notes;
        // S53 R21: what ships, by category
        if (!result.buildReport.empty()) {
            report["build_report"] = result.buildReport.string();
            report["build_bytes"] = result.buildBytes;
            // S99 R10, R11: as build_project and build-report.json have them (every category)
            ordered_json categories = ordered_json::object();
            for (const std::string& name : BuildReport::categoryNames())
                categories[name] = result.buildCategories.count(name) ? result.buildCategories.at(name) : 0;
            report["build_categories"] = categories;
            // build-size-tools R35: the history id and the size budget rows the build met
            report["build_report_id"] = result.buildReportId;
            ordered_json budgets = ordered_json::array();
            for (const BuildReportBudget& budget : result.sizeBudgets)
                budgets.push_back({{"platform", budget.platform}, {"category", budget.category}, {"limit_bytes", budget.limitBytes},
                                   {"bytes", budget.bytes}, {"over_bytes", budget.overBytes()}});
            report["size_budgets"] = budgets;
            ordered_json top = ordered_json::array();
            for (size_t i = 0; i < result.largestFiles.size() && i < 5; i++)
                top.push_back({{"path", result.largestFiles[i].path}, {"bytes", result.largestFiles[i].bytes}});
            report["top_files"] = top;
            if (result.downloadBytesGzip) report["download_bytes_gzip"] = result.downloadBytesGzip;
            if (result.downloadBudgetBytes) {
                const uint64_t actual = result.downloadBytesGzip ? result.downloadBytesGzip : result.buildBytes;
                report["download_budget"] = {{"budget_bytes", result.downloadBudgetBytes}, {"actual_bytes", actual},
                                             {"over", actual > result.downloadBudgetBytes}};
            }
            report["stripped_count"] = result.strippedCount;
            report["stripped_bytes"] = result.strippedBytes;
        }
        if (!result.bundles.empty()) {
            ordered_json bundles = ordered_json::array();
            for (const ExportedBundle& bundle : result.bundles) {
                ordered_json item;
                item["name"] = bundle.name;
                item["file"] = bundle.file.string();
                item["stamp"] = bundle.stamp;
                item["download_bytes"] = bundle.downloadBytes;
                item["unpacked_bytes"] = bundle.unpackedBytes;
                item["also_in_bytes"] = bundle.alsoInBytes;
                item["files"] = bundle.files;
                item["catalog"] = bundle.catalog.string();
                item["report"] = bundle.report.string();
                ordered_json bundleWarnings = ordered_json::array();
                for (const BuildWarning& warning : bundle.warnings) bundleWarnings.push_back({{"code", warning.code}, {"message", warning.message}});
                item["warnings"] = bundleWarnings;
                bundles.push_back(item);
            }
            report["bundles"] = bundles;
        }
        if (!result.embeddedBundles.empty()) report["embedded_bundles"] = result.embeddedBundles;
        if (deploy) {
            report["device"] = deploy->device.id;
            report["device_name"] = deploy->device.name;
            report["installed"] = deploy->result.installed;
            report["pushed_files"] = deploy->result.pushedFiles;
            if (!deploy->result.url.empty()) report["url"] = deploy->result.url;
        }
        if (!ok) report["error"] = error;
        std::printf("%s\n", report.dump(2).c_str());
    } else {
        if (!result.buildProfile.empty()) std::printf("profile: %s\n", result.buildProfile.c_str());
        if (result.methodUsed != BuildMethod::Auto) std::printf("method: %s\n", buildMethodName(result.methodUsed));
        if (!result.symbolCheck.empty()) std::printf("symbols: %s\n", result.symbolCheck.c_str());
        for (const std::string& reason : result.compileReasons) std::printf("compile_reason: %s\n", reason.c_str());
        if (result.androidRoute != AndroidRoute::None) std::printf("android_route: %s\n", androidRouteName(result.androidRoute));
        if (!result.androidTemplate.empty()) std::printf("android_template: %s\n", result.androidTemplate.c_str());
        if (!result.androidAbis.empty()) {
            std::string abis;
            for (const std::string& abi : result.androidAbis) abis += (abis.empty() ? "" : " ") + abi;
            std::printf("abis: %s\n", abis.c_str());
        }
        for (const std::string& item : result.carried) std::printf("carried: %s\n", item.c_str());
        // S102 R12: "prebuilt <id>" or "local (<reason>)"; a block names its fix
        if (result.engineLibrary == "prebuilt") {
            std::printf("engine_library: prebuilt %s\n", result.engineLibraryId.c_str());
        } else if (!result.engineLibrary.empty()) {
            std::printf("engine_library: %s (%s)\n", result.engineLibrary.c_str(),
                        result.engineLibraryReasons.empty() ? "Compile Locally chosen" : result.engineLibraryReasons.front().c_str());
            for (size_t i = 1; i < result.engineLibraryReasons.size(); i++)
                std::printf("engine_library_reason: %s\n", result.engineLibraryReasons[i].c_str());
        }
        if (!result.engineLibraryNext.empty()) std::printf("next: %s\n", result.engineLibraryNext.c_str());
        for (const ExportedBundle& bundle : result.bundles) {
            std::printf("bundle: %s %s\n", bundle.name.c_str(), bundle.file.string().c_str());
            std::printf("bundle_bytes: %s %llu %llu %llu\n", bundle.name.c_str(), (unsigned long long)bundle.downloadBytes,
                        (unsigned long long)bundle.unpackedBytes, (unsigned long long)bundle.alsoInBytes);
            std::printf("report: %s\n", bundle.report.string().c_str());
        }
        if (!result.bundles.empty()) std::printf("catalog: %s\n", result.bundles.back().catalog.string().c_str());
        for (const std::string& name : result.embeddedBundles) std::printf("embedded_bundle: %s\n", name.c_str());
        if (ok && config.bundle.empty()) {
            if (!result.playerId.empty()) std::printf("player: %s\n", result.playerId.c_str());
            auto joined = [](const std::vector<std::string>& names) {
                std::string text;
                for (const std::string& name : names) text += (text.empty() ? "" : " ") + name;
                return text.empty() ? std::string("none") : text;
            };
            std::printf("modules: %s\n", joined(result.modules).c_str());
            std::printf("left_out: %s\n", joined(result.modulesLeftOut).c_str());
            for (const std::string& module : result.modules) {
                for (const ModuleEvidence& item : result.moduleEvidence) {
                    if (item.module != module) continue;
                    std::printf("module: %s: %s: %s\n", module.c_str(), item.where.c_str(), item.what.c_str());
                    break;
                }
            }
            std::printf("output: %s\n", result.outputDir.string().c_str());
            if (!result.executable.empty()) std::printf("executable: %s\n", result.executable.string().c_str());
            if (!result.contentManifest.empty()) std::printf("content_manifest: %s\n", result.contentManifest.string().c_str());
            if (!result.protection.empty()) std::printf("protection: %s\n", result.protection.c_str());
            for (const std::string& file : result.signedFiles) std::printf("signed: %s (%s)\n", file.c_str(), result.signingTool.c_str());
            for (const std::string& file : result.signingKept) std::printf("signed_already: %s\n", file.c_str());
            for (const fs::path& artifact : result.artifacts) std::printf("artifact: %s\n", artifact.string().c_str());
        }
        for (const BuildWarning& warning : result.warnings) std::printf("warning: %s: %s\n", warning.code.c_str(), warning.message.c_str());
        for (const std::string& note : result.notes) std::printf("note: %s\n", note.c_str());
        if (deploy && !deploy->result.installed.empty()) {
            std::printf("device: %s (%s)\n", deploy->device.id.c_str(), deploy->device.name.c_str());
            std::printf("installed: %s\n", deploy->result.installed.c_str());
            if (deploy->result.installed == "patched") std::printf("pushed_files: %zu\n", deploy->result.pushedFiles);
            if (!deploy->result.url.empty()) std::printf("url: %s\n", deploy->result.url.c_str());
        }
    }
    std::fflush(stdout);
    if (!ok) {
        std::fprintf(stderr, "build: %s\n", error.empty() ? "the build failed" : error.c_str());
        return exitCode;
    }
    return 0;
}

// ---------------------------------------------------------------- bundle

namespace {

    void printBundleUsage(const char* executableName) {
        std::printf(
            "Usage: %s bundle info <file> [--project P] [--key F] [--extract D]\n"
            "       %s bundle check <file>... [--base D] [--project P]\n"
            "       %s bundle create-key --project P [--secret F] [--content] [--rotate [--keep-signing]]\n"
            "       %s bundle remove-key <id> --project P\n"
            "Content bundles (docs/specs/content-bundles.md); `build --bundle` exports them.\n"
            "  info        a .jbundle's or a .jcatalog's envelope, the bundle's manifest summary or the catalog's\n"
            "              entries, and the signature checked against the public keys of --project\n"
            "              (EditorSettings/BundleSigning.yaml); --extract D writes the bundle's files below D. An encrypted\n"
            "              bundle or catalog opens with the project's content keys (its secret key file), a bundle with\n"
            "              a key of its own with --key F (the .jbundle.key file its export wrote)\n"
            "  check       a player's resolution over the given bundles and, with --base D, the bundles the build\n"
            "              folder D embeds: the active build of each name, every bundle's status, which bundle serves\n"
            "              each path several hold, and every break of the Lua check with its reason. It takes a\n"
            "              player with every module and C++ script class; a protected build's pack opens with the\n"
            "              content keys of --project\n"
            "  create-key  the project's signing key: its public key listed in EditorSettings/BundleSigning.yaml as\n"
            "              the signing one, its secret added to --secret F (default: JASPER_BUNDLE_SIGNING_KEY, else\n"
            "              the file this computer uses for the project, else bundle-keys/<project>.jbkey in the\n"
            "              editor's user folder), with the project's first content key (Protect Content) when it has none.\n"
            "              Back that file up: without it no installed game accepts a new bundle. --content adds a new\n"
            "              content key and makes it current instead (rotation: builds keep carrying the older ones).\n"
            "              A project with a key already needs --rotate: bundles signed (or encrypted) with a new key open\n"
            "              only in games built after it was listed. --keep-signing lists the new key without signing\n"
            "              (or encrypting) with it: ship an app update first, then switch in Build Settings > Bundles\n"
            "  remove-key  drops a listed key from the games built from now on (never the signing or the current\n"
            "              content key)\n"
            "Exits 1 when a file cannot be read, a signature does not verify (info, check) or no key could be\n"
            "made, 2 on bad arguments.\n",
            executableName, executableName, executableName, executableName);
    }

    bool bundleCliReadBytes(const fs::path& path, std::vector<uint8_t>& out) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return !in.bad();
    }

    std::string bundleCliJoined(const std::vector<std::string>& names) {
        std::string text;
        for (const std::string& name : names) text += (text.empty() ? "" : " ") + name;
        return text.empty() ? std::string("none") : text;
    }

    // a pack's signature against the project's public keys
    std::string bundleCliVerdict(const bundle::BundlePack& pack, const std::vector<bundle::Ed25519PublicKey>& keys, bool checked, bool& valid) {
        valid = false;
        const bundle::PackSignature* signature = pack.signature();
        if (!signature) return "unsigned";
        const std::string id = bundlekeys::hex(signature->keyId.data(), signature->keyId.size());
        if (!checked) {
            valid = true;
            return "signed by key " + id + ", not checked (give --project)";
        }
        for (const bundle::Ed25519PublicKey& key : keys) {
            if (bundle::keyId(key) != signature->keyId) continue;
            const Sha256::Digest& digest = pack.signedDigest();
            if (bundle::ed25519Verify(key, std::span<const uint8_t>(digest.data(), digest.size()), signature->signature)) {
                valid = true;
                return "valid (key " + id + ")";
            }
            return "bad_signature: the file was changed after key " + id + " signed it";
        }
        return "bad_signature: signed by key " + id + ", which the project does not list";
    }

    // a bundle file's manifest (a clear pack's bundle.json)
    bool bundleCliManifest(const bundle::BundlePack& pack, bundle::BundleManifest& manifest, std::string& error) {
        std::vector<uint8_t> bytes;
        if (!pack.read("bundle.json", bytes, &error)) return false;
        return bundle::BundleManifest::parse(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), manifest, error) ==
               bundle::ManifestRead::Ok;
    }

    // the manifests a build folder embeds (R11): bundles/ beside its content, loose or in content.jpak
    bool bundleCliEmbedded(const fs::path& dir, const std::vector<BundleContentKey>& keys, std::vector<bundle::BundleManifest>& out, std::string& error) {
        std::error_code ec;
        auto parseAll = [&](const std::function<bool(const std::string&, std::string&)>& readText) {
            std::string text;
            if (!readText("bundles/index.json", text)) return false;
            const nlohmann::json index = nlohmann::json::parse(text, nullptr, false);
            if (!index.is_object() || !index.contains("bundles") || !index["bundles"].is_array()) {
                error = "bundles/index.json of " + dir.string() + " is not a bundle index";
                return false;
            }
            for (const nlohmann::json& name : index["bundles"]) {
                if (!name.is_string() || !readText("bundles/" + name.get<std::string>() + ".json", text)) {
                    error = "bundles/index.json of " + dir.string() + " names a bundle whose manifest is missing";
                    return false;
                }
                bundle::BundleManifest manifest;
                if (bundle::BundleManifest::parse(text, manifest, error) != bundle::ManifestRead::Ok) return false;
                out.push_back(std::move(manifest));
            }
            return true;
        };
        for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code fileError;
            if (!it->is_regular_file(fileError)) continue;
            if (it->path().filename() == "index.json" && it->path().parent_path().filename() == "bundles") {
                const fs::path content = it->path().parent_path().parent_path();
                return parseAll([&](const std::string& relative, std::string& text) {
                    std::vector<uint8_t> bytes;
                    if (!bundleCliReadBytes(content / FileUtils::pathFromUtf8(relative), bytes)) return false;
                    text.assign(bytes.begin(), bytes.end());
                    return true;
                });
            }
            if (it->path().filename() == "content.jpak") {
                JPak pak;
                if (!pak.openFile(it->path(), &error)) {
                    // a protected build's pack (R50): opened with the project's content keys
                    bundle::BundlePack pack;
                    if (pack.openFile(it->path(), &error) != bundle::PackStatus::Ok) continue;
                    for (const BundleContentKey& key : keys)
                        if (pack.isLocked() && bundle::ownKeyId(key.key) == pack.envelope().keyId) pack.unlock(bundle::makeContentCipher(key.key));
                    if (pack.isLocked()) {
                        error = it->path().string() + " is a protected build's content pack: give --project with the secret key file that holds "
                                "its content key";
                        return false;
                    }
                    if (!pack.find("bundles/index.json")) continue;
                    return parseAll([&](const std::string& relative, std::string& text) {
                        std::vector<uint8_t> bytes;
                        if (!pack.read(relative, bytes)) return false;
                        text.assign(bytes.begin(), bytes.end());
                        return true;
                    });
                }
                if (!pak.find("bundles/index.json")) continue;
                return parseAll([&](const std::string& relative, std::string& text) {
                    std::vector<uint8_t> bytes;
                    if (!pak.read(relative, bytes)) return false;
                    text.assign(bytes.begin(), bytes.end());
                    return true;
                });
            }
        }
        error = "no bundles/index.json in " + dir.string() + ": --base takes the folder of a player build made with a signing key "
                "(an APK: unzip it first)";
        return false;
    }

}

int ShippingCommands::runBundle(int argc, char** argv, const char* executableName) {
    attachConsole();
    if (argc < 2 || std::string(argv[1]) == "-h" || std::string(argv[1]) == "--help") {
        printBundleUsage(executableName);
        return argc < 2 ? 2 : 0;
    }
    const std::string action = argv[1];
    fs::path projectPath, extract, base, secret, keyFile;
    bool contentKey = false, rotate = false, keepSigning = false;
    std::vector<fs::path> files;
    for (int i = 2; i < argc; i++) {
        const std::string arg = argv[i];
        std::string value;
        if (arg == "-h" || arg == "--help") {
            printBundleUsage(executableName);
            return 0;
        } else if (arg == "--project") {
            if (!takeValue(argc, argv, i, value, "bundle")) return 2;
            projectPath = CommandLine::projectArgPath(value);
        } else if (arg == "--extract") {
            if (!takeValue(argc, argv, i, value, "bundle")) return 2;
            extract = CommandLine::absoluteArgPath(value);
        } else if (arg == "--base") {
            if (!takeValue(argc, argv, i, value, "bundle")) return 2;
            base = CommandLine::absoluteArgPath(value);
        } else if (arg == "--secret") {
            if (!takeValue(argc, argv, i, value, "bundle")) return 2;
            secret = CommandLine::absoluteArgPath(value);
        } else if (arg == "--key") {
            if (!takeValue(argc, argv, i, value, "bundle")) return 2;
            keyFile = CommandLine::absoluteArgPath(value);
        } else if (arg == "--content") {
            contentKey = true;
        } else if (arg == "--rotate") {
            rotate = true;
        } else if (arg == "--keep-signing") {
            keepSigning = true;
        } else if (!arg.empty() && arg[0] == '-') {
            std::fprintf(stderr, "bundle: unknown argument %s (try --help)\n", arg.c_str());
            return 2;
        } else {
            files.push_back(CommandLine::absoluteArgPath(arg));
        }
    }
    const std::vector<bundle::Ed25519PublicKey> keys = projectPath.empty() ? std::vector<bundle::Ed25519PublicKey>() : bundlekeys::publicKeys(projectPath);

    if (action == "create-key") {
        if (projectPath.empty() || !files.empty()) {
            std::fprintf(stderr, "bundle create-key: --project is required, and takes no file (try --help)\n");
            return 2;
        }
        fs::path writtenTo;
        std::string error;
        // R27: a second key is a rotation, which installed games feel; it is asked for by name
        const bool exists = contentKey ? bundlekeys::hasContentKey(projectPath) : bundlekeys::hasSigningKey(projectPath);
        if (exists && !rotate) {
            std::fprintf(stderr, "bundle create-key: the project has a %s already, and a new one is a rotation: %s Give --rotate to "
                                 "create it (with --keep-signing to list it without using it yet)\n",
                         contentKey ? "content key" : "signing key", contentKey ? bundlekeys::CONTENT_ROTATION_WARNING : bundlekeys::ROTATION_WARNING);
            return 1;
        }
        if (contentKey) {
            BundleContentKeyInfo made;
            if (!bundlekeys::createContentKey(projectPath, secret, made, writtenTo, error, !keepSigning)) {
                std::fprintf(stderr, "bundle create-key: %s\n", error.c_str());
                return 1;
            }
            std::printf("content_key: %s\ncurrent: %s\npublic_keys: EditorSettings/BundleSigning.yaml\nsecret: %s\n", made.id.c_str(),
                        made.current ? "yes" : "no", writtenTo.string().c_str());
            std::printf("note: back up %s: without it installed games open no new content of this project\n", writtenTo.string().c_str());
            return 0;
        }
        BundleKeyInfo created;
        if (!bundlekeys::createKey(projectPath, secret, created, writtenTo, error, !keepSigning)) {
            std::fprintf(stderr, "bundle create-key: %s\n", error.c_str());
            return 1;
        }
        std::printf("key: %s\nfingerprint: %s\nsigning: %s\npublic_keys: EditorSettings/BundleSigning.yaml\nsecret: %s\n", created.id.c_str(),
                    created.fingerprint.c_str(), created.signing ? "yes" : "no (listed: switch in Build Settings > Bundles once the app update has shipped)",
                    writtenTo.string().c_str());
        for (const BundleContentKeyInfo& key : bundlekeys::contentKeys(projectPath))
            if (key.current) std::printf("content_key: %s\n", key.id.c_str());
        std::printf("note: back up %s: without it no installed game accepts another bundle signed by this project\n", writtenTo.string().c_str());
        return 0;
    }

    if (action == "remove-key") {
        if (projectPath.empty() || files.size() != 1) {
            std::fprintf(stderr, "bundle remove-key: one key id and --project (try --help)\n");
            return 2;
        }
        const std::string id = files.front().filename().string();
        BundleSigningFile file;
        std::string error;
        if (!bundlekeys::read(projectPath, file, error) || !bundlekeys::dropKey(file, id, error)) {
            std::fprintf(stderr, "bundle remove-key: %s\n", error.c_str());
            return 1;
        }
        const io::WriteResult written = bundlekeys::write(projectPath, file);
        if (!written.ok()) {
            std::fprintf(stderr, "bundle remove-key: %s\n", io::describeWriteError(written).c_str());
            return 1;
        }
        std::printf("removed: %s\nnote: %s\n", id.c_str(), bundlekeys::REMOVE_WARNING);
        return 0;
    }

    // R43: the keys `info` opens encrypted files with: --key's own key, the project's content keys
    std::vector<BundleContentKey> openingKeys;
    if (action == "info" || action == "check") {
        std::string error;
        if (!keyFile.empty()) {
            std::vector<uint8_t> text;
            BundleContentKey own;
            if (!bundleCliReadBytes(keyFile, text) ||
                !bundle::parseOwnKey(std::string_view(reinterpret_cast<const char*>(text.data()), text.size()), own.key)) {
                std::fprintf(stderr, "bundle info: --key %s is not a bundle key file (64 hex digits, as the export wrote it)\n", keyFile.string().c_str());
                return 2;
            }
            bundle::wipe(text);
            openingKeys.push_back(own);
        }
        if (!projectPath.empty() && bundlekeys::hasContentKey(projectPath)) {
            std::vector<BundleContentKey> project;
            if (bundlekeys::loadContentKeys(projectPath, project, error)) openingKeys.insert(openingKeys.end(), project.begin(), project.end());
            else std::printf("content_keys: %s\n", error.c_str());
        }
    }

    if (action == "info") {
        if (files.size() != 1) {
            std::fprintf(stderr, "bundle info: one file (try --help)\n");
            return 2;
        }
        const fs::path file = files.front();
        std::vector<uint8_t> head;
        {
            std::ifstream in(file, std::ios::binary);
            char magic[4] = {};
            if (!in || !in.read(magic, 4)) {
                std::fprintf(stderr, "bundle info: cannot read %s\n", file.string().c_str());
                return 1;
            }
            head.assign(magic, magic + 4);
        }
        std::printf("file: %s\n", file.string().c_str());
        if (std::memcmp(head.data(), bundle::CatalogFileLayout::MAGIC, 4) == 0) {
            std::vector<uint8_t> bytes;
            if (!bundleCliReadBytes(file, bytes)) {
                std::fprintf(stderr, "bundle info: cannot read %s\n", file.string().c_str());
                return 1;
            }
            bundle::CatalogFileInfo info;
            std::string error;
            if (!bundle::readCatalogEnvelope(bytes, info, error)) {
                std::fprintf(stderr, "bundle info: %s\n", error.c_str());
                return 1;
            }
            std::printf("kind: catalog\nversion: %u\nencrypted: %s\nsigner: %s\n", info.version, info.encrypted() ? "yes" : "no",
                        info.isSigned ? bundlekeys::hex(info.signer.data(), info.signer.size()).c_str() : "none");
            bundle::CatalogReadOptions options;
            options.publicKeys = keys;
            // encrypted: the project's current content key, else an older one (R65)
            std::shared_ptr<const bundle::PackCipher> cipher;
            bundle::CatalogReadResult read = bundle::readCatalogFile(bytes, options);
            for (size_t i = 0; info.encrypted() && !read.ok() && read.status != bundle::CatalogFileStatus::BadSignature && i < openingKeys.size(); i++) {
                cipher = bundle::makeContentCipher(openingKeys[i].key);
                options.cipher = cipher.get();
                read = bundle::readCatalogFile(bytes, options);
            }
            const bool verified = read.ok();
            std::printf("signature: %s\n", projectPath.empty() ? "not checked (give --project)" : verified ? "valid" : read.error.c_str());
            if (!verified) {
                // what it says all the same, when it is clear
                options.allowUnsigned = true;
                options.publicKeys.clear();
                std::vector<uint8_t> unsignedCopy = bytes;
                std::fill_n(unsignedCopy.data() + bundle::CatalogFileLayout::SIGNER_OFFSET,
                            bundle::CatalogFileLayout::NONCE_OFFSET - bundle::CatalogFileLayout::SIGNER_OFFSET, uint8_t(0));
                read = bundle::readCatalogFile(unsignedCopy, options);
            }
            if (read.ok()) {
                std::printf("platform: %s\nbackend: %s\nshader_language: %s\n", read.catalog.platform.c_str(), read.catalog.backend.c_str(),
                            read.catalog.shaderLanguage.c_str());
                for (const bundle::CatalogEntry& entry : read.catalog.entries) {
                    std::printf("bundle: %s stamp %lld %s %llu %llu %s\n", entry.name.c_str(), (long long)entry.stamp, entry.file.c_str(),
                                (unsigned long long)entry.downloadSize, (unsigned long long)entry.unpackedSize, entry.sha256.c_str());
                }
            }
            return (verified || projectPath.empty()) ? 0 : 1;
        }

        bundle::BundlePack pack;
        std::string error;
        if (pack.openFile(file, &error) != bundle::PackStatus::Ok) {
            std::fprintf(stderr, "bundle info: %s\n", error.empty() ? "not a bundle file" : error.c_str());
            return 1;
        }
        const bundle::PackEnvelope& envelope = pack.envelope();
        bool valid = false;
        const std::string verdict = bundleCliVerdict(pack, keys, !projectPath.empty(), valid);
        std::printf("kind: %s\nname: %s\nstamp: %llu\nplatform: %s\nshader_language: %s\nencrypted: %s\nsignature: %s\n",
                    pack.isSigned() || !envelope.name.empty() ? "bundle" : "content pack", envelope.name.c_str(),
                    (unsigned long long)envelope.buildStamp, envelope.platform.c_str(), envelope.shaderLanguage.c_str(),
                    pack.isEncrypted() ? "yes" : "no", verdict.c_str());
        std::error_code ec;
        std::printf("download_bytes: %llu\n", (unsigned long long)fs::file_size(file, ec));
        for (const BundleContentKey& key : openingKeys) {
            if (!pack.isLocked()) break;
            if (bundle::ownKeyId(key.key) == envelope.keyId) pack.unlock(bundle::makeContentCipher(key.key));
        }
        if (pack.isLocked()) {
            std::printf("manifest: locked (encrypted with a key this command was not given: --project for the project's content keys, --key "
                        "for a bundle's own)\n");
            return valid ? 0 : 1;
        }
        auto extractAll = [&]() {
            for (const bundle::PackEntry& entry : pack.entries()) {
                std::vector<uint8_t> bytes;
                if (!pack.read(entry, bytes, &error)) {
                    std::fprintf(stderr, "bundle info: %s\n", error.c_str());
                    return false;
                }
                const fs::path target = extract / FileUtils::pathFromUtf8(entry.path);
                const io::WriteResult written = io::writeFileAtomic(target, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
                if (!written.ok()) {
                    std::fprintf(stderr, "bundle info: %s\n", io::describeWriteError(written).c_str());
                    return false;
                }
            }
            std::printf("extracted: %zu files into %s\n", pack.entries().size(), extract.string().c_str());
            return true;
        };
        // a protected build's content pack (R50): no bundle manifest, its files
        if (!pack.isSigned() && envelope.name.empty() && !pack.find("bundle.json")) {
            std::printf("files: %zu\n", pack.entries().size());
            return extract.empty() || extractAll() ? 0 : 1;
        }
        bundle::BundleManifest manifest;
        if (!bundleCliManifest(pack, manifest, error)) {
            std::fprintf(stderr, "bundle info: bundle.json: %s\n", error.c_str());
            return 1;
        }
        uint64_t unpacked = 0;
        for (const auto& [path, entry] : manifest.files) unpacked += entry.size;
        std::printf("version: %s\ncontent_format: %u.%u\nmodules: %s\nscript_classes: %s\nkey: %s\n", manifest.version.c_str(),
                    (unsigned)manifest.contentMajor, (unsigned)manifest.contentMinor, bundleCliJoined(manifest.modules).c_str(),
                    bundleCliJoined(manifest.scriptClasses).c_str(), manifest.key == bundle::BundleKey::Own ? "own" : "project");
        std::printf("texture_families: %s\nfiles: %zu\nunpacked_bytes: %llu\nlua_files: %zu\nprefabs: %zu\n",
                    bundleCliJoined(manifest.textureFamilies).c_str(), manifest.files.size(), (unsigned long long)unpacked, manifest.lua.size(),
                    manifest.prefabs.size());
        if (manifest.startScene != 0) std::printf("start_scene: %u\n", manifest.startScene);
        for (const bundle::BundleScene& scene : manifest.scenes) std::printf("scene: %u %s %s\n", scene.id, scene.name.c_str(), scene.file.c_str());
        for (const auto& [name, value] : manifest.data) std::printf("data: %s = %s\n", name.c_str(), value.c_str());
        for (const auto& [ns, tables] : manifest.stringTables) std::printf("string_table: %s (%zu files)\n", ns.c_str(), tables.size());
        if (!extract.empty() && !extractAll()) return 1;
        return valid ? 0 : 1;
    }

    if (action == "check") {
        if (files.empty() && base.empty()) {
            std::fprintf(stderr, "bundle check: give the bundle files, and --base for a build's (try --help)\n");
            return 2;
        }
        std::vector<bundle::BundleCandidate> candidates;
        bool failed = false;
        for (const fs::path& file : files) {
            bundle::BundlePack pack;
            std::string error;
            if (pack.openFile(file, &error) != bundle::PackStatus::Ok) {
                std::fprintf(stderr, "bundle check: %s: %s\n", file.string().c_str(), error.c_str());
                return 1;
            }
            bool valid = false;
            const std::string verdict = bundleCliVerdict(pack, keys, !projectPath.empty(), valid);
            if (!valid) {
                // a player never takes it (R28)
                std::printf("refused: %s %s\n", file.string().c_str(), verdict.c_str());
                failed = true;
                continue;
            }
            for (const BundleContentKey& key : openingKeys)
                if (pack.isLocked() && bundle::ownKeyId(key.key) == pack.envelope().keyId) pack.unlock(bundle::makeContentCipher(key.key));
            auto manifest = std::make_shared<bundle::BundleManifest>();
            if (pack.isLocked() || !bundleCliManifest(pack, *manifest, error)) {
                std::printf("refused: %s %s\n", file.string().c_str(), pack.isLocked() ? "locked: encrypted with a key this command was not given" : error.c_str());
                failed = true;
                continue;
            }
            bundle::BundleCandidate candidate;
            candidate.manifest = manifest;
            candidate.source = bundle::BundleSource::File;
            candidate.path = file.string();
            candidates.push_back(std::move(candidate));
        }
        if (!base.empty()) {
            std::vector<bundle::BundleManifest> embedded;
            std::string error;
            if (!bundleCliEmbedded(base, openingKeys, embedded, error)) {
                std::fprintf(stderr, "bundle check: %s\n", error.c_str());
                return 1;
            }
            for (bundle::BundleManifest& manifest : embedded) {
                bundle::BundleCandidate candidate;
                candidate.manifest = std::make_shared<bundle::BundleManifest>(std::move(manifest));
                candidate.source = bundle::BundleSource::Embedded;
                candidates.push_back(std::move(candidate));
            }
        }
        // a player of this editor with every module and class: what differs between the bundles shows
        bundle::PlayerCapabilities capabilities;
        unsigned major = 0, minor = 0;
        if (std::sscanf(::jasperengine::cook::contentFormatVersion().c_str(), "%u.%u", &major, &minor) == 2) capabilities.contentMajor = static_cast<uint16_t>(major);
        capabilities.modules = player::allModules();
        for (const bundle::BundleCandidate& candidate : candidates)
            for (const std::string& family : candidate.manifest->textureFamilies)
                if (std::find(capabilities.textureFamilies.begin(), capabilities.textureFamilies.end(), family) == capabilities.textureFamilies.end())
                    capabilities.textureFamilies.push_back(family);
        capabilities.hasScriptClass = [](const std::string&) { return true; };
        const bundle::BundleTable table = bundle::BundleTable::build(candidates, capabilities);

        auto where = [&](int index) {
            const bundle::BundleCandidate& candidate = table.candidates()[size_t(index)];
            return candidate.source == bundle::BundleSource::Embedded ? std::string("embedded") : candidate.path;
        };
        for (size_t i = 0; i < table.candidates().size(); i++) {
            const bundle::BundleManifest& manifest = table.manifest(int(i));
            const bundle::CandidateStatus& status = table.statuses()[i];
            std::printf("bundle: %s %llu %s %s%s%s\n", manifest.name.c_str(), (unsigned long long)manifest.buildStamp, where(int(i)).c_str(),
                        bundle::statusName(status.status), status.reason.empty() ? "" : ": ", status.reason.c_str());
            for (const bundle::PrivateModule& module : status.privateModules)
                std::printf("break: %s takes its own copy of %s: %s\n", manifest.name.c_str(), module.key.c_str(), module.reason.c_str());
            if (status.status == bundle::BundleStatus::NeedsUpdate && !status.module.empty())
                std::printf("break: %s is refused on %s: missing %s\n", manifest.name.c_str(), status.module.c_str(), bundleCliJoined(status.missing).c_str());
        }
        std::set<std::string> names;
        for (size_t i = 0; i < table.candidates().size(); i++) names.insert(table.manifest(int(i)).name);
        for (const std::string& name : names) {
            const int active = table.activeOf(name);
            if (active >= 0)
                std::printf("active: %s %llu %s\n", name.c_str(), (unsigned long long)table.manifest(active).buildStamp, where(active).c_str());
            else
                std::printf("active: %s none\n", name.c_str());
        }
        // R16: the paths several active bundles hold, and whose copy serves them
        std::map<std::string, std::vector<int>> holders;
        for (size_t i = 0; i < table.candidates().size(); i++) {
            if (table.statuses()[i].status != bundle::BundleStatus::Active) continue;
            for (const auto& [path, file] : table.manifest(int(i)).files) holders[path].push_back(int(i));
        }
        for (const auto& [path, held] : holders) {
            if (held.size() < 2) continue;
            const bundle::ServedFile served = table.find(path);
            std::string others;
            for (int index : held)
                if (index != served.bundle) others += (others.empty() ? "" : ", ") + table.manifest(index).name;
            std::printf("shared: %s served by %s (%llu), also in %s\n", path.c_str(), served ? table.manifest(served.bundle).name.c_str() : "none",
                        served ? (unsigned long long)table.manifest(served.bundle).buildStamp : 0ull, others.c_str());
        }
        return failed ? 1 : 0;
    }

    std::fprintf(stderr, "bundle: unknown action %s (info, check, create-key, remove-key; try --help)\n", action.c_str());
    return 2;
}

// ---------------------------------------------------------------- players

int ShippingCommands::runPlayers(int argc, char** argv, const char* executableName) {
    attachConsole();
    std::string action;
    std::vector<std::string> operands;
    fs::path playersDir;
    bool json = false;
    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i];
        std::string value;
        if (arg == "-h" || arg == "--help") {
            std::printf("Usage: %s players list | install <archive.zip> | download <id> | remove <id> [--players-dir D] [--json]\n"
                        "The prebuilt player runtimes builds use (one per <platform>-<arch>-<backend>-<flavour>), and the prebuilt\n"
                        "engine libraries compiled builds link: enginelib-<id> (an engine library archive installs as one).\n",
                        executableName);
            return 0;
        } else if (arg == "--players-dir") {
            if (!takeValue(argc, argv, i, value, "players")) return 2;
            playersDir = CommandLine::absoluteArgPath(value);
        } else if (arg == "--json") {
            json = true;
        } else if (action.empty()) {
            action = arg;
        } else {
            operands.push_back(arg);
        }
    }
    if (action == "list") {
        const std::vector<PlayerInfo> players = PlayerRuntimes::list(playersDir);
        const std::vector<EngineLibraryInfo> libraries = EngineLibrary::list();
        if (json) {
            ordered_json list = ordered_json::array();
            for (const PlayerInfo& p : players)
                list.push_back({{"id", p.id}, {"engine_version", p.engineVersion}, {"dir", p.dir.string()}, {"size_mb", double(p.sizeBytes) / (1024.0 * 1024.0)}});
            ordered_json libraryList = ordered_json::array();
            for (const EngineLibraryInfo& l : libraries)
                libraryList.push_back({{"id", EngineLibrary::qualifiedId(l.id)}, {"engine_version", l.engineVersion}, {"dir", l.dir.string()},
                                       {"size_mb", double(l.sizeBytes) / (1024.0 * 1024.0)}});
            std::printf("%s\n", ordered_json{{"editor_version", PlayerRuntimes::editorVersion()}, {"install_root", PlayerRuntimes::installRoot(playersDir).string()},
                                              {"players", list}, {"engine_libraries_root", EngineLibrary::installRoot().string()},
                                              {"engine_libraries", libraryList}}.dump(2).c_str());
        } else {
            std::printf("editor_version: %s\ninstall_root: %s\n", PlayerRuntimes::editorVersion().c_str(), PlayerRuntimes::installRoot(playersDir).string().c_str());
            for (const PlayerInfo& p : players)
                std::printf("player: %s %s %.1f MB %s\n", p.id.c_str(), p.engineVersion.c_str(), double(p.sizeBytes) / (1024.0 * 1024.0), p.dir.string().c_str());
            for (const EngineLibraryInfo& l : libraries)
                std::printf("engine_library: %s %s %.1f MB %s\n", EngineLibrary::qualifiedId(l.id).c_str(), l.engineVersion.c_str(),
                            double(l.sizeBytes) / (1024.0 * 1024.0), l.dir.string().c_str());
        }
        return 0;
    }
    if ((action == "install" || action == "download" || action == "remove") && operands.size() != 1) {
        std::fprintf(stderr, "players %s: needs one %s\n", action.c_str(), action == "install" ? "archive" : "runtime id");
        return 2;
    }
    std::string installed, error;
    std::vector<std::string> warnings;
    bool ok = false;
    // S102 R12: enginelib-<id> names a prebuilt engine library
    const std::string library = operands.empty() ? std::string() : EngineLibrary::unqualifiedId(operands[0]);
    if (action == "install") {
        const fs::path archive = CommandLine::absoluteArgPath(operands[0]);
        ZipReader zip;
        std::vector<uint8_t> probe;
        std::string notLibrary;
        if (zip.open(archive, notLibrary) && zip.read("enginelib-info.json", probe, notLibrary)) {
            ok = EngineLibrary::install(archive, {}, installed, warnings, error);
            installed = EngineLibrary::qualifiedId(installed);
        } else {
            ok = PlayerRuntimes::install(archive, playersDir, installed, warnings, error);
        }
    } else if (action == "download") {
        ok = library.empty() ? PlayerRuntimes::download(operands[0], playersDir, nullptr, installed, warnings, error)
                             : EngineLibrary::download(library, {}, nullptr, installed, warnings, error);
        if (ok && !library.empty()) installed = EngineLibrary::qualifiedId(installed);
    } else if (action == "remove") {
        ok = library.empty() ? PlayerRuntimes::remove(operands[0], playersDir, error) : EngineLibrary::remove(library, {}, error);
        installed = operands[0];
    } else {
        std::fprintf(stderr, "players: list, install, download or remove (try --help)\n");
        return 2;
    }
    for (const std::string& warning : warnings) std::printf("warning: %s\n", warning.c_str());
    if (!ok) {
        std::fprintf(stderr, "players %s: %s\n", action.c_str(), error.c_str());
        return 1;
    }
    std::printf("%s: %s\n", action == "remove" ? "removed" : "installed", installed.c_str());
    return 0;
}

// ---------------------------------------------------------------- publish

int ShippingCommands::runPublish(int argc, char** argv, const char* executableName) {
    attachConsole();
    std::string action, release, branch, user = envOr("STEAM_BUILD_USER"), executable;
    std::vector<std::string> targets, operands;
    fs::path projectDir = CommandLine::invocationDirectory();
    bool preview = false, force = false, json = false;
    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i];
        std::string value;
        if (arg == "-h" || arg == "--help") {
            std::printf(
                "Usage: %s publish <action> [--project P] ...\n"
                "  init [--force]                          write publishing.json (the targets, Steam, the Deck)\n"
                "  prepare --release R [--target t]...      validate, copy, split symbols, release.json\n"
                "  verify <release>                        the checks again; nothing changed since prepare\n"
                "  steam-vdf <release> [--preview] [--branch b]   the SteamPipe scripts\n"
                "  steam-upload <release> [--user u] [--branch b] steamcmd +run_app_build (STEAM_BUILD_USER)\n"
                "  deck-deploy <release> --target t        copy to the Deck over ssh, keep one previous build\n"
                "  deck-rollback                           restore the previous build on the Deck\n"
                "  deck-smoke [--executable e]             run it there (--quit-after 600 --fail-on-error)\n"
                "A <release> is a name under the releases directory or a path.\n",
                executableName);
            return 0;
        } else if (arg == "--project") {
            if (!takeValue(argc, argv, i, value, "publish")) return 2;
            projectDir = CommandLine::projectArgPath(value);
        } else if (arg == "--release") {
            if (!takeValue(argc, argv, i, release, "publish")) return 2;
        } else if (arg == "--target") {
            if (!takeValue(argc, argv, i, value, "publish")) return 2;
            targets.push_back(value);
        } else if (arg == "--branch") {
            if (!takeValue(argc, argv, i, branch, "publish")) return 2;
        } else if (arg == "--user") {
            if (!takeValue(argc, argv, i, user, "publish")) return 2;
        } else if (arg == "--executable") {
            if (!takeValue(argc, argv, i, executable, "publish")) return 2;
        } else if (arg == "--preview") {
            preview = true;
        } else if (arg == "--force") {
            force = true;
        } else if (arg == "--json") {
            json = true;
        } else if (action.empty()) {
            action = arg;
        } else {
            operands.push_back(arg);
        }
    }
    const fs::path configPath = publish::PublishingConfig::pathOf(projectDir);
    std::string error;
    publish::PublishTools tools;
    tools.log = [](const std::string& line) { std::fprintf(stderr, "%s\n", line.c_str()); };

    if (action == "init") {
        std::error_code ec;
        if (fs::exists(configPath, ec) && !force) {
            std::fprintf(stderr, "publish init: %s exists (--force replaces it)\n", configPath.string().c_str());
            return 1;
        }
        const publish::PublishingConfig config = publish::defaultPublishingConfig({{"linux", "build/linux"}});
        if (!config.save(configPath, error)) {
            std::fprintf(stderr, "publish init: %s\n", error.c_str());
            return 1;
        }
        std::printf("publishing: %s\n", configPath.string().c_str());
        return 0;
    }

    publish::PublishingConfig config;
    const bool needsConfig = action == "prepare" || action == "deck-deploy" || action == "deck-rollback" || action == "deck-smoke";
    if (!publish::PublishingConfig::load(configPath, config, error)) {
        if (needsConfig) {
            std::fprintf(stderr, "publish %s: %s\n", action.c_str(), error.c_str());
            return 1;
        }
    }
    // a release name under the releases directory, or a path
    auto releaseDir = [&](const std::string& value) {
        std::error_code ec;
        const fs::path asPath = CommandLine::absoluteArgPath(value);
        if (fs::is_regular_file(asPath / "release.json", ec)) return asPath;
        const fs::path root = editor::FileUtils::pathFromUtf8(config.releasesDir).is_absolute() ? editor::FileUtils::pathFromUtf8(config.releasesDir) : projectDir / editor::FileUtils::pathFromUtf8(config.releasesDir);
        return root / value;
    };
    const std::string releaseArg = !operands.empty() ? operands.front() : release;

    if (action == "prepare") {
        if (release.empty() && !operands.empty()) release = operands.front();
        publish::PrepareRequest request;
        request.projectDir = projectDir;
        request.projectName = projectDir.filename().string();
        request.config = config;
        request.release = release;
        request.targets = targets;
        publish::PrepareResult result;
        std::vector<std::string> problems;
        const bool ok = publish::prepareRelease(request, tools, result, problems);
        for (const std::string& warning : result.warnings) std::printf("warning: %s\n", warning.c_str());
        if (!ok) {
            for (const std::string& problem : problems) std::fprintf(stderr, "publish prepare: %s\n", problem.c_str());
            return 1;
        }
        std::printf("release: %s\n", result.releaseDir.string().c_str());
        return 0;
    }
    if (action == "verify") {
        if (releaseArg.empty()) {
            std::fprintf(stderr, "publish verify: which release?\n");
            return 2;
        }
        std::vector<std::string> problems;
        publish::ReleaseInfo info;
        const bool ok = publish::verifyRelease(releaseDir(releaseArg), problems, &info);
        if (json) {
            ordered_json report = {{"ok", ok}, {"release", info.release}, {"problems", problems}};
            ordered_json list = ordered_json::object();
            for (const auto& [name, target] : info.targets)
                list[name] = {{"platform", target.platform}, {"arch", target.arch}, {"player_id", target.playerId}, {"files", target.files.size()},
                              {"glibc_floor", target.glibcFloor}};
            report["targets"] = list;
            std::printf("%s\n", report.dump(2).c_str());
        } else {
            for (const auto& [name, target] : info.targets) {
                std::printf("target: %s %s-%s %zu files\n", name.c_str(), target.platform.c_str(), target.arch.c_str(), target.files.size());
                if (!target.glibcFloor.empty()) std::printf("glibc_floor: %s GLIBC_%s\n", name.c_str(), target.glibcFloor.c_str());
            }
            for (const std::string& problem : problems) std::fprintf(stderr, "publish verify: %s\n", problem.c_str());
            if (ok) std::printf("verified: %s\n", info.release.c_str());
        }
        return ok ? 0 : 1;
    }
    if (action == "steam-vdf") {
        fs::path app;
        std::vector<fs::path> depots;
        if (releaseArg.empty() || !publish::writeSteamScripts(releaseDir(releaseArg), preview, branch, app, depots, error)) {
            std::fprintf(stderr, "publish steam-vdf: %s\n", releaseArg.empty() ? "which release?" : error.c_str());
            return releaseArg.empty() ? 2 : 1;
        }
        std::printf("app_build: %s\n", app.string().c_str());
        for (const fs::path& depot : depots) std::printf("depot_build: %s\n", depot.string().c_str());
        return 0;
    }
    if (action == "steam-upload") {
        if (releaseArg.empty()) {
            std::fprintf(stderr, "publish steam-upload: which release?\n");
            return 2;
        }
        const platform::ToolLocation steamcmd = platform::ExternalTools::steamcmd();
        if (!publish::steamUpload(releaseDir(releaseArg), user, branch, steamcmd.path, tools, error)) {
            std::fprintf(stderr, "publish steam-upload: %s\n", error.c_str());
            return 1;
        }
        std::printf("uploaded: %s\n", releaseArg.c_str());
        return 0;
    }
    if (action == "deck-deploy" || action == "deck-rollback" || action == "deck-smoke") {
        std::string output;
        bool ok = false;
        int code = 0;
        if (action == "deck-deploy") {
            std::string target = targets.empty() ? "" : targets.front();
            if (target.empty())
                for (const auto& [name, t] : config.targets)
                    if (t.deviceProfile == "steamdeck") target = name;
            if (releaseArg.empty() || target.empty()) {
                std::fprintf(stderr, "publish deck-deploy: <release> --target <t> (a linux x64 target)\n");
                return 2;
            }
            ok = publish::deckDeploy(releaseDir(releaseArg), target, config.deck, tools, output, error);
        } else if (action == "deck-rollback") {
            ok = publish::deckRollback(config.deck, tools, output, error);
        } else {
            if (executable.empty())
                for (const auto& [name, t] : config.targets)
                    if (t.deviceProfile == "steamdeck" || (executable.empty() && t.platform == "linux")) executable = t.executable;
            ok = publish::deckSmoke(config.deck, executable, tools, code, output, error);
        }
        std::printf("%s", output.c_str());
        if (!ok) {
            std::fprintf(stderr, "publish %s: %s\n", action.c_str(), error.c_str());
            return 1;
        }
        if (action == "deck-smoke") {
            std::printf("exit_code: %d\n", code);
            return code == 0 ? 0 : 1;
        }
        return 0;
    }
    std::fprintf(stderr, "publish: unknown action '%s' (try --help)\n", action.c_str());
    return 2;
}

int ShippingCommands::runReflect(int argc, char** argv, const char* executableName) {
    std::string output;
    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i];
        if (arg == "--emit-runtime-fields" && i + 1 < argc) {
            output = CommandLine::absoluteArgPath(argv[++i]).string();
        } else if (arg == "-h" || arg == "--help") {
            std::printf("Usage: %s reflect --emit-runtime-fields <file>\n"
                        "Writes the cooked scenes' runtime field tables (engine/core/serialization/RuntimeFields.gen.inc)\n"
                        "from the editor's reflection tables.\n", executableName);
            return 0;
        } else {
            std::fprintf(stderr, "reflect: unknown argument %s (try --help)\n", arg.c_str());
            return 2;
        }
    }
    if (output.empty()) {
        std::fprintf(stderr, "reflect: --emit-runtime-fields <file> is required\n");
        return 2;
    }
    std::vector<std::string> errors;
    const std::string text = cook::emitRuntimeFields(errors);
    for (const std::string& error : errors) std::fprintf(stderr, "reflect: %s\n", error.c_str());
    if (!errors.empty()) return 1;
    const io::WriteResult written = io::writeFileAtomic(output, text);
    if (!written.ok()) {
        std::fprintf(stderr, "reflect: %s\n", io::describeWriteError(written).c_str());
        return 1;
    }
    std::printf("runtime_fields: %s\nbytes: %zu\n", output.c_str(), text.size());
    return 0;
}
