// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Player builds (docs/specs/S30-shipping.md D1, R5-R7, R12-R15): the method a project needs,
// then either the prebuilt steps (the content steps every build runs, the cooked scenes,
// game.json, the player runtime staged next to them, notices, the content manifest, the
// platform's finalizer) or the Compile build of today's Desktop and Web exports. Everything is
// written to <dest>.staging-<pid> and swapped in at the end.

#include "util/CppIdentifier.h"
#include "Exporter.h"
#include "io/watch/FileWatcher.h"
#include "test/GameTests.h"

#include "EditorHost.h"
#include "Generator.h"
#include "bundle/BundleExport.h"
#include "bundle/BundleKeys.h"
#include "cook/GameConfig.h"
#include "Out.h"
#include "cook/JPakWriter.h"
#include "bundle/ContentProtection.h"
#include "io/JPak.h"
#include "render/shadow/ShadowTiers.h"
#include "io/AtomicFile.h"
#include "platform/AndroidPackager.h"
#include "platform/IosProject.h"
#include "platform/MacBundle.h"
#include "platform/WebServe.h"
#include "platform/WindowsResources.h"
#include "platform/WindowsSigning.h"
#include "player/ContentManifest.h"
#include "player/PlayerConfig.h"
#include "player/PlayerModules.h"
#include "players/PlayerRuntimes.h"
#include "publish/Notices.h"
#include "publish/PayloadValidator.h"
#include "serialization/CookedScene.h"
#include "shader/ShaderVariantCompiler.h"
#include "util/FileUtils.h"
#include "util/ApplePrivacy.h"
#include "util/NativePlugins.h"
#include "util/NativeNeeds.h"
#include "util/Sha256.h"
#include "EditorVersion.h"
#include "asset/ExcludedFolders.h"
#include "export/BinarySymbols.h"

#include <algorithm>
#include <fstream>
#include <set>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    bool renameRetry(const fs::path& from, const fs::path& to) {
        std::error_code error;
        return io::renameWithRetry(from, to, error);
    }

    bool writeText(const fs::path& path, const std::string& text, std::string& error) {
        const io::WriteResult written = io::writeFileAtomic(path, text);
        if (!written.ok()) {
            error = io::describeWriteError(written);
            return false;
        }
        return true;
    }

    bool readText(const fs::path& path, std::string& out) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        out.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return true;
    }

    // a tree copied over another (files replaced, the rest kept)
    bool copyInto(const fs::path& from, const fs::path& to, std::string& error) {
        std::error_code ec;
        if (!fs::exists(from, ec)) return true;
        fs::create_directories(to, ec);
        fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::overwrite_existing | fs::copy_options::copy_symlinks, ec);
        if (ec) {
            error = "cannot copy " + from.string() + " to " + to.string() + ": " + ec.message();
            return false;
        }
        return true;
    }

    // the content-relative paths of every regular file below `root`
    std::vector<std::string> filesBelow(const fs::path& root) {
        std::vector<std::string> out;
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (it->is_regular_file(ec)) out.push_back(fs::relative(it->path(), root, ec).generic_string());
        }
        std::sort(out.begin(), out.end());
        return out;
    }

}

editor::ExportResult editor::Exporter::getResult() const {
    std::lock_guard<std::mutex> lock(progressMutex);
    return result;
}

void editor::Exporter::warn(const std::string& code, const std::string& message) {
    {
        std::lock_guard<std::mutex> lock(progressMutex);
        result.warnings.push_back({code, message});
    }
    Out::warning("%s: %s", code.c_str(), message.c_str());
}

void editor::Exporter::warnPrivacy(const std::string& platform, const std::vector<std::string>& warnings) {
    for (const std::string& warning : warnings) {
        const size_t colon = warning.find(": ");
        const bool coded = warning.compare(0, 2, "W-") == 0 && colon != std::string::npos;
        warn(coded ? warning.substr(0, colon) : "W-PRIVACY-PLUGIN", platform + " privacy manifest: " + (coded ? warning.substr(colon + 2) : warning));
    }
}

bool editor::Exporter::iosDeclaresTrackingUsage() const {
    const IOSProjectSettings& ios = settings->getIOSProjectSettings();
    std::vector<std::string> keys;
    for (const auto& [key, value] : ios.plistEntries) keys.push_back(key);
    return ApplePrivacy::declaresTrackingUsage(keys, ios.plistXml);
}

std::string editor::Exporter::playerIdFor(const ExportConfig& cfg, bool development) {
    std::string backend = normalizeBackend(cfg.graphicBackend);
    if (backend.empty()) backend = platformBackends(cfg.platform).front();
    return PlayerRuntimes::runtimeId(buildPlatformName(cfg.platform), platformArch(cfg.platform), backend, development);
}

namespace {

    // a source as a reason names it: project-relative inside the project, else as it is
    std::string projectRelativeName(const Project* project, const fs::path& path) {
        const fs::path root = project->getProjectPath();
        if (!root.empty()) {
            const fs::path relative = path.lexically_normal().lexically_relative(root.lexically_normal());
            if (!relative.empty() && *relative.begin() != "..") return relative.generic_string();
        }
        return path.lexically_normal().generic_string();
    }

}

editor::BuildMethodChoice editor::Exporter::chooseBuildMethod(Project* proj, const ExportConfig& cfg, const PlayerInfo* playerInfo) {
    BuildMethodChoice choice;
    const std::string appName = proj->getName().empty() ? "jasperengine-project" : toIdentifier(proj->getName());
    // (a) C++ scripts: what a script directory compiles (Generator::writeSourceFiles)
    std::vector<std::string> sources;
    for (const fs::path& scriptDir : proj->getScriptDirs()) {
        const fs::path root = scriptDir.is_absolute() ? scriptDir : proj->getProjectPath() / scriptDir;
        std::error_code ec;
        if (!fs::is_directory(root, ec)) continue;
        for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            const std::string name = it->path().filename().string();
            // an earlier export left in the project holds the engine's sources: none of them is the game's
            if (it->is_directory(ec) && (watch::isExcludedName(name) || ExcludedFolders::isExcluded(it->path()) ||
                                         !exportfiles::exportFolderMarker(it->path(), appName).empty())) {
                it.disable_recursion_pending();
                continue;
            }
            if (it->is_regular_file(ec) && isCppSourceFile(it->path()) && !isCppHeaderFile(it->path()))
                sources.push_back(projectRelativeName(proj, it->path()));
        }
    }
    // and the C++ scripts the scenes and the prefabs scripts instantiate use (what the Compile
    // path compiles: Exporter::copyCppScripts), wherever they are
    for (const SceneScriptSource& script : proj->getBuildCppScripts()) {
        if (script.path.empty()) continue;
        const fs::path source = script.path.is_absolute() ? script.path : proj->getProjectPath() / script.path;
        const std::string name = projectRelativeName(proj, source);
        if (std::find(sources.begin(), sources.end(), name) == sources.end()) sources.push_back(name);
    }
    std::sort(sources.begin(), sources.end());
    if (!sources.empty()) {
        std::string list;
        for (size_t i = 0; i < sources.size() && i < 3; i++) list += (i ? ", " : "") + sources[i];
        if (sources.size() > 3) list += ", +" + std::to_string(sources.size() - 3) + " more";
        choice.reasons.push_back("C++ scripts (" + list + ")");
    }
    // (b) the user's build file
    std::error_code ec;
    if (fs::exists(proj->getProjectPath() / "ProjectBuild.cmake", ec)) choice.reasons.push_back("ProjectBuild.cmake");
    // (c) a player built when components had fixed array capacities (MAX_SUBMESHES, ...): it
    // would cut what the project's meshes, sprites and tilemaps hold. Players since hold any
    if (playerInfo && !playerInfo->capacities.empty())
        choice.reasons.push_back("player " + playerInfo->id + " holds fixed array capacities (built before " +
                                 "they were removed): use a player of this editor's version");
    // (d) native plugins and settings the player cannot carry (NativeNeeds: the rest is carried)
    const NativeNeeds native = nativeNeedsFor(*proj, cfg.platform, playerInfo);
    choice.reasons.insert(choice.reasons.end(), native.compileReasons.begin(), native.compileReasons.end());
    choice.carried = native.carried;
    choice.nativeWarnings = native.mockWarnings;
    // (e) forced
    if (cfg.method == BuildMethod::Compile) choice.reasons.push_back("Compile chosen in Build Settings");
    choice.method = choice.reasons.empty() ? BuildMethod::Prebuilt : BuildMethod::Compile;
    // S103 R2: an Android Compile build is made in the editor, on the template route when any
    // reason needs Gradle, else on the fast route (the native library, then the player template)
    if (cfg.platform == BuildPlatform::Android && choice.method == BuildMethod::Compile) {
        choice.androidTemplateReasons = native.androidTemplateReasons;
        choice.androidRoute = choice.androidTemplateReasons.empty() ? AndroidRoute::Repack : AndroidRoute::Template;
    }
    return choice;
}

std::string editor::Exporter::applicationIdOf(const Project& project, BuildPlatform platform, const std::string& appName) {
    if (platform == BuildPlatform::Android) {
        const std::string id = project.getApplicationIdentifier(project.getAndroidProjectSettings().packageName);
        return id.empty() ? "com.jasperengine." + appName : id;
    }
    if (platform == BuildPlatform::IOS) {
        const IOSProjectSettings& ios = project.getIOSProjectSettings();
        return ios.bundleIdentifier.empty() ? "com.jasperengine." + appName : ios.bundleIdentifier;
    }
    return "";
}

std::string editor::Exporter::applicationId() const {
    return applicationIdOf(*settings, config.platform, getAppName());
}

bool editor::Exporter::resolvePlayer() {
    // the full player, else any installed variant of it (the method only needs one);
    // selectPlayerVariant picks the build's once its modules are known
    const std::string id = playerIdFor(config, config.developmentBuild);
    const std::string content = ::jasperengine::cook::buildContentFormatVersion(buildProfile != nullptr);
    std::string error;
    std::optional<PlayerInfo> found = PlayerRuntimes::find(id, config.playersDir, config.allowPlayerMismatch, error, content, buildProfile != nullptr);
    if (!found) {
        std::vector<PlayerInfo> variants = PlayerRuntimes::findVariants(id, config.playersDir, config.allowPlayerMismatch, content, buildProfile != nullptr);
        if (!variants.empty()) found = variants.front();
    }
    {
        std::lock_guard<std::mutex> lock(progressMutex);
        result.playerId = id;
    }
    if (!found) {
        player.reset();
        return false;
    }
    player = std::make_shared<PlayerInfo>(*found);
    if (config.allowPlayerMismatch && player->engineVersion != PlayerRuntimes::editorVersion())
        warn("W-PLAYER-MISMATCH", "player " + id + " is for editor " + player->engineVersion + ", this is " + PlayerRuntimes::editorVersion() +
                                  " (--allow-player-mismatch; publish verify refuses the build)");
    else if (config.allowPlayerMismatch && !::jasperengine::cook::readsContentFormat(player->contentFormatVersion, content))
        warn("W-PLAYER-MISMATCH", "player " + id + " reads content format " + player->contentFormatVersion + ", this build writes " +
                                  content + ": it skips what is newer (--allow-player-mismatch; publish verify refuses the build)");
    return true;
}

void editor::Exporter::runPlayerBuild() {
    // the build's terrain targets (loadAndCookAllScenes) end with it, as runExport's do
    struct TerrainExportEnd {
        Project* project;
        ~TerrainExportEnd() {
            if (project) project->endTerrainExport();
        }
    } terrainExportEnd{project};
    {
        std::lock_guard<std::mutex> lock(progressMutex);
        result = ExportResult();
        result.outputDir = config.destinationDir;
        if (buildProfile) result.buildProfile = buildProfile->name;
    }
    if (buildProfile) Out::info("Build Profile: %s", buildProfile->name.c_str());
    for (const BuildWarning& warning : profileWarnings) warn(warning.code, warning.message);
    // content-bundles R50: decided again for each build (prepareProtection)
    protection.reset();
    if (project) config.developmentBuild = config.developmentBuild || settings->isDevelopmentBuild();
    const std::string backend = normalizeBackend(config.graphicBackend);
    const std::vector<std::string> backends = platformBackends(config.platform);
    if (!config.graphicBackend.empty() && (backend.empty() || std::find(backends.begin(), backends.end(), backend) == backends.end())) {
        std::string list;
        for (const std::string& b : backends) list += (list.empty() ? "" : ", ") + b;
        setError("graphics API " + config.graphicBackend + " has no " + buildPlatformName(config.platform) + " player (use " + list + ")");
        return;
    }
    config.graphicBackend = backend.empty() ? backends.front() : backend;

    // content-bundles R8: bundle files, no player
    if (!config.bundle.empty()) {
        runBundleExport();
        return;
    }

    resolvePlayer();
    BuildMethodChoice choice = chooseBuildMethod(project, config, player.get());
    // Auto without the player runtime: a build this computer can compile is made from source
    // (an engine checkout, or a release editor before its runtimes are downloaded), else the
    // missing runtime is the error below
    if (choice.method == BuildMethod::Prebuilt && !player && config.method == BuildMethod::Auto) {
        const bool canCompile = config.platform == BuildPlatform::Web ? detectEmsdk(config.emsdkPath).found
                                : config.platform == hostBuildPlatform() && Generator::checkBuildTools().empty();
        if (canCompile) {
            choice.method = BuildMethod::Compile;
            choice.reasons.push_back("no " + playerIdFor(config, config.developmentBuild) + " player runtime installed");
        }
    }
    {
        std::lock_guard<std::mutex> lock(progressMutex);
        result.compileReasons = choice.reasons;
        result.methodUsed = choice.method;
        if (choice.method == BuildMethod::Prebuilt) result.carried = choice.carried;
        // Auto prefers the prebuilt player: compiling instead is a downgrade of build time
        if (config.method == BuildMethod::Auto && choice.method == BuildMethod::Compile) {
            std::string reasons;
            for (const std::string& reason : choice.reasons) reasons += (reasons.empty() ? "" : "; ") + reason;
            result.fallbacks.push_back({"method", "prebuilt", "compiled", reasons});
        }
    }
    for (const std::string& warning : choice.nativeWarnings) warn("W-NATIVE-MOCK", warning);
    Out::info("Build method: %s%s", choice.method == BuildMethod::Prebuilt ? "prebuilt player" : "compile from source",
              choice.reasons.empty() ? "" : (": " + choice.reasons.front()).c_str());

    if (config.method == BuildMethod::Prebuilt && !choice.reasons.empty()) {
        std::string reasons;
        for (const std::string& reason : choice.reasons) reasons += "\n  - " + reason;
        setError("this project cannot use a prebuilt player:" + reasons);
        return;
    }

    // S103: Android native code is compiled in the editor, whatever needs it
    if (choice.method == BuildMethod::Compile && config.platform == BuildPlatform::Android) {
        runAndroidCompile(choice);
        return;
    }
    if (choice.method == BuildMethod::Compile) {
        const bool hostDesktop = config.platform == hostBuildPlatform();
        if (!hostDesktop && config.platform != BuildPlatform::Web) {
            setError(std::string("needs to compile native code (") + choice.reasons.front() + "): a " + buildPlatformName(config.platform) +
                     " build with native code is made from the source project (File > Build Settings > Export source, then " +
                     (config.platform == BuildPlatform::IOS ? "Xcode"
                      // Objective-C and Swift plugins build in the Xcode project
                      : config.platform == BuildPlatform::MacOS ? "Xcode on a Mac" : "CMake") + ")");
            return;
        }
        if (config.platform != BuildPlatform::Web) {
            const std::string toolchain = Generator::checkBuildTools();
            if (!toolchain.empty()) {
                setError("needs a C++ toolchain (" + choice.reasons.front() + "): " + toolchain);
                return;
            }
        } else if (!detectEmsdk(config.emsdkPath).found) {
            setError("needs a C++ toolchain (" + choice.reasons.front() + "): the web build of native code needs emsdk (EMSDK or emcc on PATH)");
            return;
        }
        config.mode = config.platform == BuildPlatform::Web ? ExportMode::Web : ExportMode::Desktop;
        // R59: the keys and the stamp the generated key routine is made for (copyGenerated)
        if (!prepareProtection(BuildMethod::Compile)) return;
        // (the old resources.pak would hold the assets beside the protected pack)
        if (protection) config.packNativeResources = false;
        config.selectedBackends = {shaderBackendOf(config.platform, config.graphicBackend)};
        config.webMultithreaded = config.webMultithreaded || settings->getThreadingSettings().webMultithreaded;
        holdFinish = true;
        runExport();
        holdFinish = false;
        // its output is staged (beginOutputStaging): published at the end, or dropped
        struct StagingGuard {
            Exporter* exporter;
            ~StagingGuard() { exporter->abandonOutputStaging(); }
        } stagingGuard{this};
        if (getProgress().failed) return;
        // a Compile build ships the same notices and manifest, so publish treats both alike
        std::string error;
        std::vector<std::string> staged;
        const std::vector<std::string> compiled = compiledModules();
        reportModules(compiled);
        if (!publish::stageCompileNotices(config.destinationDir, compiled, staged, error)) {
            setError("Notices: " + error);
            return;
        }
        for (const std::string& name : staged) {
            const size_t suffix = name.rfind("-LICENSE");
            if (suffix != std::string::npos && suffix + 8 == name.size()) compileNotices.push_back(name.substr(0, suffix));
        }
        contentDir = config.destinationDir;
        stagingDir = config.destinationDir;
        // the executable shipped stripped; its symbols (the build tree's symbols/) kept per build
        const fs::path executable = config.destinationDir / (getAppName() + (config.platform == BuildPlatform::Windows ? ".exe" : ""));
        if (config.mode == ExportMode::Desktop && !keepBuildSymbols(executable)) return;
        if (config.mode == ExportMode::Desktop &&
            !checkReleaseSymbols(releaseBinariesUnder(config.destinationDir), true,
                                 "the link did not split its symbols off into .jasperengine/symbols (JASPERENGINE_SPLIT_SYMBOLS needs objcopy and "
                                 "strip: install binutils, or use the pinned Linux toolchain), or make a Development Build"))
            return;
        // (a web build's protected content was packed before its link, into the preloaded data)
        if (protection && config.mode == ExportMode::Web) {
            std::lock_guard<std::mutex> lock(progressMutex);
            result.contentManifest.clear();
        } else if (protection ? !protectCompiledContent(contentDir / "content.jpak", false) : !writeContentManifest(false)) {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(progressMutex);
            result.methodUsed = BuildMethod::Compile;
            result.contentManifest = config.destinationDir / "content-manifest.json";
            std::error_code exists;
            if (config.mode == ExportMode::Desktop && fs::is_regular_file(executable, exists)) result.executable = executable;
        }
        if (!finishOutputStaging()) return;
        std::lock_guard<std::mutex> lock(progressMutex);
        // only now: a caller reading the result once the build is finished finds all of it
        progress.finished = true;
        return;
    }

    if (!player) {
        std::string error;
        PlayerRuntimes::find(playerIdFor(config, config.developmentBuild), config.playersDir, config.allowPlayerMismatch, error,
                             ::jasperengine::cook::buildContentFormatVersion(buildProfile != nullptr), buildProfile != nullptr);
        // what would build it without the runtime
        if (config.platform == BuildPlatform::Web && config.method == BuildMethod::Auto)
            error += "; or install the Emscripten SDK (EMSDK, or Preferences > External Tools) to compile it";
        else if (config.platform == hostBuildPlatform() && config.method == BuildMethod::Auto)
            error += "; or install a C++ toolchain to compile it (" + Generator::checkBuildTools() + ")";
        setError(error);
        return;
    }
    if (!runPrebuilt()) {
        discardStaging();
        return;
    }
    if (config.contentOnly) {
        // Patch And Run: the content is cooked; the package and the output folder stay as they are
        setProgressRaw("Content cooked", 1.0f);
        {
            std::lock_guard<std::mutex> lock(progressMutex);
            progress.finished = true;
        }
        Out::info("Content cooked for Patch And Run: %s", contentDir.string().c_str());
        return;
    }
    measureBuildEngine(config.destinationDir);
    if (!writeBuildReport(config.destinationDir, "prebuilt")) return;
    setProgressRaw("Build complete", 1.0f);
    {
        std::lock_guard<std::mutex> lock(progressMutex);
        progress.finished = true;
    }
    Out::info("Build completed: %s", config.destinationDir.string().c_str());
}

fs::path editor::Exporter::shaderlibSourceDir() const {
    std::error_code ec;
    if (fs::is_directory(config.targetDir / "shaderlib", ec)) return config.targetDir / "shaderlib";
    return FileUtils::getEngineDir() / "shaderlib";
}

fs::path editor::Exporter::engineSourceDir() const {
    // a Compile export copied the engine next to it; a prebuilt build has none: the editor's own
    std::error_code ec;
    if (fs::is_directory(config.targetDir / "core", ec)) return config.targetDir;
    return FileUtils::getEngineDir();
}

void editor::Exporter::discardStaging() {
    if (stagingDir.empty() || stagingDir == config.destinationDir) return;
    std::error_code ec;
    fs::remove_all(stagingDir, ec);
}

bool editor::Exporter::selectPlayerVariant() {
    if (!moduleUsageKnown) {
        setError("the modules the project needs are not known (its scenes did not load)");
        return false;
    }
    const std::vector<std::string> needed = moduleUsage.list();
    const std::string baseId = playerIdFor(config, config.developmentBuild);
    const std::vector<PlayerInfo> installed = PlayerRuntimes::findVariants(baseId, config.playersDir, config.allowPlayerMismatch,
                                                                           ::jasperengine::cook::buildContentFormatVersion(buildProfile != nullptr), buildProfile != nullptr);
    const PlayerInfo* best = PlayerRuntimes::smallestWith(installed, needed);
    // (a development build is always the full player: its variants are release ones)
    const PlayerVariant& fitting = config.developmentBuild ? PlayerRuntimes::variants().front() : PlayerRuntimes::variantFor(needed);
    const std::string fittingId = fitting.suffix.empty() ? baseId : baseId + "-" + fitting.suffix;
    if (!best) {
        std::string names;
        for (const std::string& module : needed) names += (names.empty() ? "" : " ") + module;
        setError("no installed " + baseId + " player runtime has the modules this project needs (" + names + "): install " + fittingId +
                 (PlayerRuntimes::isReleaseEditor() ? " (Build Settings > Download)" : " (tools/build.sh players)"));
        return false;
    }
    // only when a variant of fewer modules than the chosen one holds the project and is missing
    // (of two that hold it with as many modules, the installed one is as good)
    const size_t bestModules = std::count_if(player::allModules().begin(), player::allModules().end(), [&](const std::string& module) {
        return std::find(best->features.begin(), best->features.end(), module) != best->features.end();
    });
    const bool fittingInstalled = std::any_of(installed.begin(), installed.end(), [&](const PlayerInfo& info) { return info.id == fittingId; });
    if (!fittingInstalled && fitting.modules.size() < bestModules && best->shippedBytes > 0) {
        warn("W-PLAYER-VARIANT", "the smaller player " + fittingId + " fits this project (modules: " + [&]() {
                 std::string list;
                 for (const std::string& module : fitting.modules) list += (list.empty() ? "" : " ") + module;
                 return list;
             }() + ") but is not installed: the build uses " + best->id + ". Install it (Build Settings > Download, `jasperengine-editor players download " +
             fittingId + "`) for a smaller game.");
    }
    player = std::make_shared<PlayerInfo>(*best);
    // (with --players-dir, find looked nowhere else)
    if (config.playersDir.empty()) {
        if (const std::string outside = PlayerRuntimes::outsideEnvDir(*player); !outside.empty()) warn("W-PLAYERS-DIR", outside);
    }
    {
        std::lock_guard<std::mutex> lock(progressMutex);
        if (!fittingInstalled && fitting.modules.size() < bestModules && best->shippedBytes > 0)
            result.fallbacks.push_back({"player", fittingId, best->id, "the smaller player that fits is not installed"});
        result.playerId = player->id;
    }
    std::vector<std::string> shipped;
    for (const std::string& module : player::allModules())
        if (std::find(player->features.begin(), player->features.end(), module) != player->features.end()) shipped.push_back(module);
    reportModules(shipped);
    return true;
}

void editor::Exporter::reportModules(const std::vector<std::string>& shipped) {
    std::vector<std::string> leftOut;
    for (const std::string& module : player::allModules())
        if (std::find(shipped.begin(), shipped.end(), module) == shipped.end()) leftOut.push_back(module);
    std::string kept, out;
    for (const std::string& module : shipped) {
        const std::string why = moduleUsage.firstEvidence(module);
        kept += (kept.empty() ? "" : ", ") + module + (why.empty() ? std::string() : " (" + why + ")");
    }
    for (const std::string& module : leftOut) out += (out.empty() ? "" : ", ") + module;
    Out::info("Engine modules: %s; left out: %s", kept.empty() ? "none" : kept.c_str(), out.empty() ? "none" : out.c_str());
    std::lock_guard<std::mutex> lock(progressMutex);
    result.modules = shipped;
    result.modulesLeftOut = leftOut;
    result.moduleEvidence = moduleUsage.evidence;
}

bool editor::Exporter::runPrebuilt() {
    progressScale = 1.0f;
    if (config.destinationDir.empty()) {
        setError("Destination directory not specified");
        return false;
    }
    config.destinationDir = fs::absolute(config.destinationDir).lexically_normal();
    // Code Signing's tools and password, before anything is cooked (nothing when it is off)
    if (config.platform == BuildPlatform::Windows && !config.contentOnly) {
        if (const std::string blocker = windowsSigningBlocker(); !blocker.empty()) {
            setError(blocker);
            return false;
        }
    }
    // the content steps write into the build cache (its project/ is rewritten every build)
    config.targetDir = project->getProjectInternalPath() / "export" / ("player-" + std::string(buildPlatformName(config.platform)));
    std::error_code ec;
    fs::create_directories(config.targetDir, ec);
    fs::remove_all(getExportProjectRoot(), ec);
    fs::remove_all(config.targetDir / "shaders", ec);
    fs::remove_all(config.targetDir / "licenses", ec);
    if (ec) {
        setError("Failed to clear the build cache: " + ec.message());
        return false;
    }
    config.shaderOutputFormat = ShaderOutputFormat::Binary;
    config.selectedBackends = {shaderBackendOf(config.platform, config.graphicBackend)};

    // R7: the old build stays as it is until the new one is complete
    stagingDir = config.destinationDir.parent_path() / (config.destinationDir.filename().string() + ".staging-" + std::to_string(io::currentProcessId()));
    fs::remove_all(stagingDir, ec);
    fs::create_directories(stagingDir, ec);
    if (ec) {
        setError("Failed to create " + stagingDir.string() + ": " + ec.message());
        return false;
    }
    // where the content lives inside the staged build
    const std::string app = getAppName();
    switch (config.platform) {
        case BuildPlatform::MacOS: contentDir = stagingDir / (app + ".app") / "Contents" / "Resources"; break;
        case BuildPlatform::IOS: contentDir = stagingDir / app / "Content"; break;
        case BuildPlatform::Android:
        case BuildPlatform::Web: contentDir = config.targetDir / "content"; break;
        default: contentDir = stagingDir; break;
    }
    // a patch cooks into the build cache whatever the platform (nothing is staged)
    if (config.contentOnly) contentDir = config.targetDir / "content";
    {
        std::lock_guard<std::mutex> lock(progressMutex);
        result.appId = applicationId();
    }
    fs::remove_all(config.targetDir / "content", ec);
    fs::create_directories(contentDir, ec);

    auto cancelled = [this]() {
        if (!isCancelled()) return false;
        setError("Build cancelled");
        return true;
    };

    // as runExport: the cooked scenes describe the FBX imports that ship, so none may change
    // mid-export, and every import lands on this thread before the cook (S98 REQ-32); a fresh
    // clone has none yet
    struct FbxImportPause {
        Project* project;
        explicit FbxImportPause(Project* project): project(project) { project->setFbxImportsPaused(true); }
        ~FbxImportPause() { project->setFbxImportsPaused(false); }
    } fbxImportPause(project);
    project->importFbxModels();
    if (cancelled()) return false;

    // content-bundles R50 to R59: a release build of a project with Protect Content (keys loaded now,
    // before anything is cooked)
    if (!prepareProtection(BuildMethod::Prebuilt)) return false;

    // content-bundles R11: a project with a signing key ships base and its Include In Build bundles
    std::vector<CookedBundle> embedded;
    uint64_t bundleStamp = 0;
    bundleCook.reset();
    if (bundlekeys::hasSigningKey(project->getProjectPath()) && !prepareEmbeddedBundles(embedded, bundleStamp)) return false;

    if (!cookContent(true)) return false;
    if (cancelled()) return false;
    // R55: every analysis read the source; the build ships bytecode (the embedded bundles' manifests
    // below hash what ships)
    if (protection) {
        std::string error;
        if (!compileLuaTree(contentDir / "lua", protection->stripLuaLineNumbers, error)) {
            setError("Protect Content: a script does not compile: " + error);
            return false;
        }
    }
    if (!writeGameConfig()) return false;
    if (!embedded.empty() && !writeEmbeddedBundles(embedded, bundleStamp)) return false;
    if (!config.contentOnly && !stagePlayer()) return false;
    if (cancelled()) return false;
    if (!stageNotices()) return false;
    // what ships, measured before the pack hides it (S53 R21)
    buildReport = BuildReport();
    measureBuildContent(contentDir);
    // R13: the content budgets, before the pack
    if (!checkSizeBudgets(true, config.destinationDir, "prebuilt")) return false;
    // R50: a protected build's manifest goes into its pack with everything else
    if (protection && !writeContentManifest(true)) return false;
    if (!packContent()) return false;
    if (cancelled()) return false;
    // a desktop build's content root holds the executable, which its finalizer names, patches and
    // signs: the manifest lists it as it ships, so it is written after them (a protected build's is
    // in its pack already)
    const bool manifestAfterFinalizer = !protection && !config.contentOnly &&
                                        (config.platform == BuildPlatform::Linux || config.platform == BuildPlatform::Windows);
    if (!protection && !manifestAfterFinalizer && !writeContentManifest(true)) return false;
    if (cancelled()) return false;
    {
        std::lock_guard<std::mutex> lock(progressMutex);
        result.contentDir = contentDir;
    }
    if (config.contentOnly) {
        discardStaging();
        stagingDir.clear();
        return true;
    }

    bool finalized = false;
    switch (config.platform) {
        case BuildPlatform::Linux: finalized = finalizeLinux(); break;
        case BuildPlatform::Windows: finalized = finalizeWindows(); break;
        case BuildPlatform::MacOS: finalized = finalizeMacOS(); break;
        case BuildPlatform::Web: finalized = finalizeWeb(); break;
        case BuildPlatform::Android: finalized = finalizeAndroid(); break;
        case BuildPlatform::IOS: finalized = finalizeIOS(); break;
    }
    if (!finalized) return false;
    if (cancelled()) return false;
    // after the last change of its executables (finalizeWindows' resources)
    if (config.platform == BuildPlatform::Windows && !signWindowsBuild(stagingDir)) return false;
    if (manifestAfterFinalizer && !writeContentManifest(true, 0.96f)) return false;

    // R30: what the build made is what a release may hold
    setProgressRaw("Checking the build...", 0.97f);
    // (an Android package's libraries were checked before it was made, finalizeAndroid)
    if (isDesktopPlatform(config.platform) &&
        !checkReleaseSymbols(releaseBinariesUnder(stagingDir), true,
                             "the player runtime " + player->id + " carries them: install the release's runtime again (players install), "
                             "or make a Development Build"))
        return false;
    publish::ValidationTarget target;
    target.platform = config.platform;
    target.arch = platformArch(config.platform);
    target.backend = config.graphicBackend;
    target.executable = fs::relative(getResult().executable, stagingDir, ec).generic_string();
    target.flavour = config.developmentBuild || config.buildType == "Debug" ? "development" : "release";
    std::vector<std::string> findings;
    target.protection = protection.get();
    publish::validatePayload(stagingDir, target, findings);
    for (const std::string& finding : findings) {
        // an unsigned macOS build is the W-MAC-UNSIGNED warning here; publish refuses it
        if (finding.find("unsigned") != std::string::npos && config.platform == BuildPlatform::MacOS) continue;
        setError("The built player does not pass the payload check: " + finding);
        return false;
    }
    return swapStagingIntoPlace();
}

bool editor::Exporter::cookContent(bool selectPlayer) {
    auto cancelled = [this]() {
        if (!isCancelled()) return false;
        setError("Build cancelled");
        return true;
    };
    if (!loadAndCookAllScenes()) return false;
    if (!checkMissingAssets()) return false;
    if (selectPlayer && !selectPlayerVariant()) return false;
    resolveShaderKeys();
    if (cancelled()) return false;
    if (!planAssetStripping()) return false;
    if (cancelled()) return false;
    if (!copyLua()) return false;
    if (!checkHtmlUIReferences()) return false;
    checkSoundEventClips();
    if (cancelled()) return false;
    if (!prepareTitleArt()) return false;
    if (cancelled()) return false;
    if (!cookTextures()) return false;
    if (cancelled()) return false;
    if (!cookModels()) return false;
    if (cancelled()) return false;
    if (!copyAssets()) return false;
    if (!writeVisualEffects()) return false;
    if (!writeTitleArtRuntime()) return false;
    if (!writeAudioImports()) return false;
    if (!writeLocalization()) return false;
    if (!writeDialogueSettings()) return false;
    if (!writeAssetMap()) return false;
    if (!writeDataAssetIndex()) return false;
    if (!copyCustomShaderSources()) return false;
    if (cancelled()) return false;
    if (!buildAndSaveShaders()) return false;
    if (!writeEffectLicense()) return false;
    if (cancelled()) return false;

    // R6 steps 2-8
    return cookScenes();
}

bool editor::Exporter::cookScenes() {
    setProgressRaw("Cooking scenes...", 0.75f);
    for (const cook::CookedFileBytes& file : cookedFiles) {
        const fs::path target = contentDir / editor::FileUtils::pathFromUtf8(file.relativePath);
        const io::WriteResult written = io::writeFileAtomic(target, std::string_view(reinterpret_cast<const char*>(file.bytes.data()), file.bytes.size()));
        if (!written.ok()) {
            setError("Failed to write " + target.string() + ": " + io::describeWriteError(written));
            return false;
        }
    }
    Out::info("Cooked %zu scenes, prefabs and default-sky faces", cookedFiles.size());
    // the content trees the steps before made (assets, lua, the shaders under assets/shaders);
    // a bundle's content alone carries no licences: the player that mounts it has them
    const bool bundleOnly = bundleCook && bundleCook->bundleOnly;
    std::string error;
    if (!copyInto(getExportProjectRoot() / "assets", contentDir / "assets", error) ||
        !copyInto(getExportProjectRoot() / "lua", contentDir / "lua", error) ||
        !copyInto(config.targetDir / "shaders", contentDir / "assets" / "shaders", error) ||
        (!bundleOnly && !copyInto(config.targetDir / "licenses", contentDir / "licenses", error))) {
        setError(error);
        return false;
    }
    // a build of one platform ships the texture families it loads only (S14 R9)
    for (const std::string family : {"desktop", "mobile", "android_etc2", "web"}) {
        const bool keep = (family == std::string("desktop") && isDesktopPlatform(config.platform)) ||
                          (family == std::string("web") && config.platform == BuildPlatform::Web) ||
                          ((family == std::string("mobile") || family == std::string("android_etc2")) &&
                           (config.platform == BuildPlatform::Android || config.platform == BuildPlatform::IOS)) ;
        if (!keep) {
            std::error_code ec;
            fs::remove_all(contentDir / "assets" / "je-cooked" / family, ec);
        }
    }
    // Include Tests (project-test-runner R50): a Development build carries tests/ for --run-tests
    if (project && !bundleOnly) {
        std::string warning;
        // under assets/: a player reads asset://tests/ on every platform (from the content pack too)
        const bool includeTests = project->isIncludeTests() || gametests::includeTestsForced();
        if (!gametests::exportTests(project->getProjectPath(), config.developmentBuild, includeTests, contentDir / "assets", warning, error)) {
            setError(error);
            return false;
        }
        if (!warning.empty()) Out::warning("%s", warning.c_str());
    }
    return true;
}

uint32_t editor::Exporter::profileStartScene() const {
    if (profileListedScenes.empty()) return 0;
    if (!buildProfile->startScene.empty()) {
        const Guid wanted = Guid::parse(buildProfile->startScene);
        for (const SceneProject& scene : project->getScenes())
            if (!scene.filepath.empty() && project->getAssetDatabase().getAssetGuid(scene.filepath) == wanted) return scene.id;
    }
    return profileListedScenes.front();
}

bool editor::Exporter::writeGameConfig() {
    setProgressRaw("Writing game.json...", 0.78f);
    player::PlayerConfig game;
    fillGameConfig(game);
    // the project icon, at the content root: the window and taskbar icon of every platform
    if (!game.icon.empty()) {
        fs::path icon = settings->getWindowIcon();
        if (icon.is_relative()) icon = project->getProjectPath() / icon;
        if (!copyOrFail(icon, contentDir / "icon.png")) return false;
    }
    std::string error;
    if (!writeText(contentDir / "game.json", game.toJson().dump(2) + "\n", error)) {
        setError("game.json: " + error);
        return false;
    }
    return true;
}

void editor::Exporter::fillGameConfig(player::PlayerConfig& game) {
    cook::GameConfigTarget target;
    // a source export builds for the platforms its project opens on; a build, for one
    if (config.mode != ExportMode::SourceCode) target.platform = config.platform;
    // the selected scene of the editor (in Prefab Mode, the scene behind it), else the project's
    // (a Build Profile's Scene List: its start scene, else the first it lists, R4)
    const uint32_t profileStart = profileStartScene();
    target.startScene = profileStart != 0 ? profileStart : config.startSceneId;
    target.fallbackName = getAppName();
    target.prefabs = cookedPrefabs;
    // a Build Profile's settings snapshot and the scenes it ships (R4)
    target.settings = settings;
    if (!shippedScenes.empty()) target.scenes = &shippedScenes;
    game = cook::makeGameConfig(*project, target);
    // the String Tables writeLocalization shipped (game-ui-localization.md D5)
    game.localization = localizationShipped ? "l10n/manifest.json" : "";
    // a shader fork ships at its project-relative path (copyCustomShaderSources): one named relative
    // to the assets directory, as the editor finds it too (Project::findShaderFile), is read below it
    const std::string assetsDir = project->getAssetRoots().assetsDir;
    if (ShaderVariantCompiler::isSafeRelativePath(assetsDir)) game.shaderForkAssetsDir = assetsDir;
    // R17: the profile and its Scripting Define Symbols (absent without one)
    if (buildProfile) {
        game.buildProfile = buildProfile->name;
        game.defines = buildProfile->defines;
    }

    // the project icon, which writeGameConfig copies to the content root
    fs::path icon = settings->getWindowIcon();
    if (!icon.empty() && icon.is_relative()) icon = project->getProjectPath() / icon;
    std::error_code ec;
    if (!icon.empty() && fs::is_regular_file(icon, ec) && icon.extension() == ".png") game.icon = "icon.png";
}

bool editor::Exporter::stagePlayer() {
    setProgressRaw("Staging the player...", 0.8f);
    std::string error;
    // what is staged as it is (a desktop executable, the web runtime, a macOS bundle template)
    if (!copyInto(player->dir / "files", stagingDir, error)) {
        setError("Player " + player->id + ": " + error);
        return false;
    }
    if (config.platform == BuildPlatform::MacOS) {
        // the template bundle takes the game's name; the content goes into its Resources
        std::error_code ec;
        const fs::path templateApp = stagingDir / "JasperEnginePlayer.app";
        const fs::path app = stagingDir / (getAppName() + ".app");
        if (fs::exists(templateApp, ec)) {
            if (fs::exists(app, ec)) {
                if (!copyInto(templateApp, app, error)) {
                    setError(error);
                    return false;
                }
                fs::remove_all(templateApp, ec);
            } else {
                fs::rename(templateApp, app, ec);
            }
        }
        if (ec) {
            setError("Failed to stage the macOS bundle: " + ec.message());
            return false;
        }
    }
    return true;
}

bool editor::Exporter::stageNotices() {
    setProgressRaw("Staging notices...", 0.82f);
    // the player runtime's own (CI wrote them for its libraries), plus the shaders' notices the
    // content steps wrote (writeEffectLicense)
    std::string error;
    if (!copyInto(player->dir / "licenses", contentDir / "licenses", error)) {
        setError("Notices: " + error);
        return false;
    }
    std::error_code ec;
    if (fs::is_regular_file(player->dir / "THIRD-PARTY-NOTICES.txt", ec))
        fs::copy_file(player->dir / "THIRD-PARTY-NOTICES.txt", contentDir / "THIRD-PARTY-NOTICES.txt", fs::copy_options::overwrite_existing, ec);
    if (ec) {
        setError("Notices: " + ec.message());
        return false;
    }
    for (const std::string& library : player->notices) {
        if (!fs::is_regular_file(contentDir / "licenses" / (library + "-LICENSE"), ec)) {
            setError("Notices: the player lists " + library + " but its runtime has no licenses/" + library + "-LICENSE");
            return false;
        }
    }
    return true;
}

bool editor::Exporter::packContent() {
    // R50: a protected build always stores its content in one pack
    const bool pack = config.packNativeResources || config.platform == BuildPlatform::Web || protection;
    if (!pack) return true;
    setProgressRaw("Packing content...", 0.85f);
    // a desktop pack sits next to the executable; the notices stay loose (they are read by people)
    const fs::path packPath = config.platform == BuildPlatform::Web ? stagingDir / "content.jpak" : contentDir / "content.jpak";
    std::vector<std::string> exclude = {"content.jpak"};
    // (a protected build's manifest is inside its pack, R50)
    if (!protection) exclude.push_back("content-manifest.json");
    for (const std::string& file : filesBelow(contentDir)) {
        if (file.rfind("licenses/", 0) == 0 || file == "THIRD-PARTY-NOTICES.txt") exclude.push_back(file);
        // what the platform needs loose: the executable and its libraries, the icon of the desktop file
        if (contentDir == stagingDir && fs::path(file).parent_path().empty() && file != "game.json" && file != "icon.png" &&
            file != "content-manifest.json")
            exclude.push_back(file);
    }
    std::string error;
    if (protection) {
        uint64_t packed = 0;
        if (!writeProtectedPack(contentDir, packPath, exclude, player ? player->id : std::string(), true, packed, error)) {
            setError("Content pack: " + error);
            return false;
        }
        std::error_code ec;
        for (const std::string& file : filesBelow(contentDir)) {
            if (std::find(exclude.begin(), exclude.end(), file) != exclude.end()) continue;
            fs::remove(contentDir / editor::FileUtils::pathFromUtf8(file), ec);
        }
        for (const char* dir : {"assets", "lua", "scenes", "prefabs", "bundles"}) fs::remove_all(contentDir / dir, ec);
        std::lock_guard<std::mutex> lock(progressMutex);
        // inside the pack, where nobody reads it without the key
        result.contentManifest.clear();
        return true;
    }
    cook::JPakStats stats;
    if (!cook::writeJPak(contentDir, packPath, exclude, stats, error)) {
        setError("Content pack: " + error);
        return false;
    }
    // the packed files go: the player reads them from the pack
    std::error_code ec;
    for (const std::string& file : filesBelow(contentDir)) {
        if (std::find(exclude.begin(), exclude.end(), file) != exclude.end()) continue;
        fs::remove(contentDir / editor::FileUtils::pathFromUtf8(file), ec);
    }
    for (const char* dir : {"assets", "lua", "scenes", "prefabs", "bundles"}) fs::remove_all(contentDir / dir, ec);
    Out::info("Content pack: %u files, %llu bytes", stats.entries, (unsigned long long)stats.bytes);
    return true;
}

// content-bundles R50, R55: a protected Compile build's content beside its executable
bool editor::Exporter::protectCompiledContent(const fs::path& packPath, bool packRootFiles) {
    if (!protection) return true;
    setProgressRaw("Protecting the content...", 0.93f);
    std::string error;
    if (!compileLuaTree(contentDir / "lua", protection->stripLuaLineNumbers, error)) {
        setError("Protect Content: a script does not compile: " + error);
        return false;
    }
    // the manifest goes into the pack with the rest (R50)
    if (!writeContentManifest(false)) return false;
    std::vector<std::string> exclude = {"content.jpak"};
    for (const std::string& file : filesBelow(contentDir)) {
        if (file.rfind("licenses/", 0) == 0 || file == "THIRD-PARTY-NOTICES.txt") exclude.push_back(file);
        // the executable, its libraries and the platform's files beside it stay loose
        if (!packRootFiles && fs::path(file).parent_path().empty() && file != "game.json" && file != "icon.png" && file != "content-manifest.json")
            exclude.push_back(file);
    }
    uint64_t packed = 0;
    // no key block: the routine generated into the game's sources rebuilds the keys (R59)
    if (!writeProtectedPack(contentDir, packPath, exclude, std::string(), false, packed, error)) {
        setError("Content pack: " + error);
        return false;
    }
    std::error_code ec;
    for (const std::string& file : filesBelow(contentDir)) {
        if (std::find(exclude.begin(), exclude.end(), file) != exclude.end()) continue;
        fs::remove(contentDir / editor::FileUtils::pathFromUtf8(file), ec);
    }
    for (const char* dir : {"assets", "lua", "scenes", "prefabs", "bundles"}) fs::remove_all(contentDir / dir, ec);
    std::lock_guard<std::mutex> lock(progressMutex);
    result.contentManifest.clear();
    return true;
}

bool editor::Exporter::keepBuildSymbols(const fs::path& executable) {
    // a release build's link split them off (JASPERENGINE_SPLIT_SYMBOLS); a Debug build keeps
    // its own in the binary. An Android Compile build's native build copied them per ABI
    buildSymbolsDir.clear();
    const fs::path built = androidLibraries.empty() ? buildTreeDir() / "symbols" : androidSymbolsDir();
    std::error_code ec;
    if (!fs::is_directory(built, ec) || !fs::is_regular_file(executable, ec)) return true;
    // under the executable's hash: a later build cannot replace the symbols a release of this one
    // needs; the five newest are kept
    std::string hex, error;
    if (!sha256File(executable, hex, &error)) {
        setError("Symbols: " + error);
        return false;
    }
    const fs::path root = project->getProjectInternalPath() / "symbols";
    const fs::path dir = root / hex.substr(0, 16);
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    fs::copy(built, dir, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    if (ec) {
        setError("Symbols: cannot copy " + built.string() + " to " + dir.string() + ": " + ec.message());
        return false;
    }
    std::vector<std::pair<fs::file_time_type, fs::path>> kept;
    for (const auto& entry : fs::directory_iterator(root, ec))
        if (entry.is_directory(ec)) kept.emplace_back(fs::last_write_time(entry.path(), ec), entry.path());
    std::sort(kept.begin(), kept.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (size_t i = 5; i < kept.size(); i++)
        if (kept[i].second != dir) fs::remove_all(kept[i].second, ec);
    buildSymbolsDir = fs::absolute(dir, ec);
    return true;
}

bool editor::Exporter::checkReleaseSymbols(const std::vector<fs::path>& binaries, bool executablesOnly, const std::string& fix) {
    if (config.developmentBuild || config.buildType == "Debug") {
        std::lock_guard<std::mutex> lock(progressMutex);
        result.symbolCheck = "not checked: Development Build";
        return true;
    }
    size_t checked = 0;
    for (const fs::path& binary : binaries) {
        const BinarySymbolReport report = checkReleaseBinary(binary);
        if (executablesOnly && !report.format.empty() && !report.executable) continue;
        checked++;
        if (report.problems.empty()) continue;
        std::string found;
        for (const std::string& problem : report.problems) found += (found.empty() ? "" : "; ") + problem;
        setError("A release build ships without symbols (R60), and " + editor::FileUtils::pathToGenericUtf8(binary.filename()) + " " + found +
                 ": " + fix);
        return false;
    }
    std::lock_guard<std::mutex> lock(progressMutex);
    // (an Android Compile build checks each ABI's libraries in turn)
    result.symbolCheckedBinaries += checked;
    result.symbolCheck = std::to_string(result.symbolCheckedBinaries) + (result.symbolCheckedBinaries == 1 ? " binary" : " binaries") +
                         " without symbols";
    return true;
}

bool editor::Exporter::writeContentManifest(bool prebuilt, float progress) {
    setProgressRaw("Writing the content manifest...", progress);
    player::ContentManifest manifest;
    manifest.engineVersion = JASPERENGINE_EDITOR_VERSION;
    // what this build's content needs: a build without a Build Profile stays playable by older runtimes
    manifest.contentFormatVersion = ::jasperengine::cook::buildContentFormatVersion(buildProfile != nullptr);
    manifest.method = prebuilt ? "prebuilt" : "compile";
    manifest.backend = config.graphicBackend.empty() ? getCMakeGraphicBackend(*config.selectedBackends.begin()) : normalizeBackend(config.graphicBackend);
    manifest.allowPlayerMismatch = config.allowPlayerMismatch;
    // the start scene game.json names (writeGameConfig): the first scene when the project's start
    // scene is none of its scenes (a project.yaml without startScene)
    manifest.startScene = config.startSceneId != 0 ? config.startSceneId : project->getStartSceneId();
    {
        const std::vector<SceneProject>& scenes = project->getScenes();
        const bool known = std::any_of(scenes.begin(), scenes.end(), [&](const SceneProject& scene) { return scene.id == manifest.startScene && scene.inBuild; });
        const auto first = std::find_if(scenes.begin(), scenes.end(), [](const SceneProject& scene) { return scene.inBuild; });
        if (!known && first != scenes.end()) manifest.startScene = first->id;
    }
    if (const uint32_t start = profileStartScene()) manifest.startScene = start;
    if (buildProfile) manifest.buildProfile = buildProfile->name;
    // the modules the content needs (S34 R3): a player without one of them refuses to start
    manifest.modules = prebuilt ? moduleUsage.list() : compiledModules();
    manifest.hasModules = true;
    if (prebuilt && player) {
        manifest.notices = player->notices;
        manifest.playerId = player->id;
        auto exe = player->executables.find(player->executable);
        if (exe != player->executables.end()) manifest.playerSha256 = exe->second;
    }
    // S98 REQ-10: a Development Build names what it left out, so a load of one says why
    if (config.developmentBuild) {
        const std::string assetsRoot = project->getAssetRoots().assetsDir;
        for (const BuildReportStripped& item : buildReport.stripped) {
            const bool inAssets = assetsRoot.empty() || item.path.rfind(assetsRoot + "/", 0) == 0;
            manifest.stripped[inAssets && !assetsRoot.empty() ? item.path.substr(assetsRoot.size() + 1) : item.path] = item.reason;
        }
    }
    if (!prebuilt) {
        manifest.notices = compileNotices;
        manifest.symbols = buildSymbolsDir.empty() ? std::string() : buildSymbolsDir.generic_string();
    }
    for (const cook::CookedFileBytes& file : cookedFiles) {
        if (file.relativePath.rfind("scenes/", 0) == 0) manifest.scenes.push_back(file.relativePath);
        else if (file.relativePath.rfind("prefabs/", 0) == 0) manifest.prefabs.push_back(file.relativePath);
    }
    // the shaders the build made for its backend
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(config.targetDir / "shaders", ec))
        if (entry.path().extension() == ".sdat") manifest.shaders.push_back(entry.path().filename().string());
    std::sort(manifest.shaders.begin(), manifest.shaders.end());

    const fs::path packFile = config.platform == BuildPlatform::Web ? stagingDir / "content.jpak" : contentDir / "content.jpak";
    if (prebuilt && fs::is_regular_file(packFile, ec)) {
        player::ManifestPack pack;
        pack.file = "content.jpak";
        std::string error;
        uint64_t size = 0;
        if (!sha256File(packFile, pack.sha256, &error, &size)) {
            setError(error);
            return false;
        }
        JPak reader;
        if (reader.openFile(packFile, &error)) pack.entries = reader.entries().size();
        manifest.packs.push_back(pack);
        // what the pack holds is checked there (an FNV per entry), not as loose files
        manifest.scenes.clear();
        manifest.prefabs.clear();
        manifest.shaders.clear();
    }
    // (a web player reads its pack only: the notices beside the page are not its to check; a
    // protected build's manifest lists what goes into its pack, R50)
    const bool looseFiles = protection || !(prebuilt && config.platform == BuildPlatform::Web);
    for (const std::string& file : looseFiles ? filesBelow(contentDir) : std::vector<std::string>{}) {
        if (file == "content-manifest.json" || file == "content.jpak") continue;
        player::ManifestFile entry;
        std::string error;
        if (!sha256File(contentDir / editor::FileUtils::pathFromUtf8(file), entry.sha256, &error, &entry.size)) {
            setError(error);
            return false;
        }
        manifest.files[file] = entry;
    }
    const fs::path target = (config.platform == BuildPlatform::Web && prebuilt && !protection) ? stagingDir / "content-manifest.json"
                                                                                              : contentDir / "content-manifest.json";
    std::string error;
    if (!writeText(target, manifest.toJson().dump(2) + "\n", error)) {
        setError("content-manifest.json: " + error);
        return false;
    }
    std::lock_guard<std::mutex> lock(progressMutex);
    result.contentManifest = target;
    return true;
}

bool editor::Exporter::swapStagingIntoPlace() {
    setProgressRaw("Publishing the build...", 0.99f);
    std::error_code ec;
    const fs::path previous = config.destinationDir.parent_path() / (config.destinationDir.filename().string() + ".previous");
    fs::remove_all(previous, ec);
    if (fs::exists(config.destinationDir, ec) && !renameRetry(config.destinationDir, previous)) {
        setError("Cannot move the previous build aside (" + config.destinationDir.string() + "): close what uses it");
        return false;
    }
    if (!renameRetry(stagingDir, config.destinationDir)) {
        if (fs::exists(previous, ec)) renameRetry(previous, config.destinationDir);
        setError("Cannot publish the build into " + config.destinationDir.string());
        return false;
    }
    fs::remove_all(previous, ec);
    // the paths of the report move with the build
    std::lock_guard<std::mutex> lock(progressMutex);
    auto moved = [&](const fs::path& path) {
        if (path.empty()) return path;
        const fs::path relative = path.lexically_relative(stagingDir);
        return (relative.empty() || *relative.begin() == "..") ? path : config.destinationDir / relative;
    };
    result.contentManifest = moved(result.contentManifest);
    result.contentDir = moved(result.contentDir);
    result.executable = moved(result.executable);
    for (fs::path& artifact : result.artifacts) artifact = moved(artifact);
    stagingDir = config.destinationDir;
    return true;
}

// ---------------------------------------------------------------- desktop finalizers (R12)

bool editor::Exporter::finalizeLinux() {
    setProgressRaw("Finishing the Linux build...", 0.9f);
    const std::string app = getAppName();
    std::error_code ec;
    const fs::path staged = stagingDir / "jasperengine-player";
    if (!fs::is_regular_file(staged, ec)) {
        setError("player " + player->id + " has no files/jasperengine-player");
        return false;
    }
    fs::rename(staged, stagingDir / app, ec);
    if (ec) {
        setError("Failed to name the executable " + app + ": " + ec.message());
        return false;
    }
    fs::permissions(stagingDir / app, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read |
                                          fs::perms::others_exec, fs::perm_options::replace, ec);
    const std::string title = settings->getWindowSettings().title.empty() ? project->getName() : settings->getWindowSettings().title;
    std::string desktop = "[Desktop Entry]\nType=Application\nName=" + title + "\nExec=" + app + "\nStartupWMClass=" + app + "\n";
    if (fs::is_regular_file(stagingDir / "icon.png", ec)) desktop += "Icon=icon\n";
    desktop += "Categories=Game;\nTerminal=false\n";
    std::string error;
    if (!writeText(stagingDir / (app + ".desktop"), desktop, error)) {
        setError(error);
        return false;
    }
    std::lock_guard<std::mutex> lock(progressMutex);
    result.executable = stagingDir / app;
    result.artifacts = {stagingDir / app, stagingDir / (app + ".desktop")};
    return true;
}

bool editor::Exporter::finalizeWindows() {
    setProgressRaw("Finishing the Windows build...", 0.9f);
    const std::string app = getAppName() + ".exe";
    std::error_code ec;
    const fs::path staged = stagingDir / "jasperengine-player.exe";
    if (!fs::is_regular_file(staged, ec)) {
        setError("player " + player->id + " has no files/jasperengine-player.exe");
        return false;
    }
    fs::rename(staged, stagingDir / app, ec);
    if (ec) {
        setError("Failed to name the executable " + app + ": " + ec.message());
        return false;
    }
    // the icon and version resources: patched on a Windows host; elsewhere the engine's icon
    // stays in the file (the window and taskbar take icon.png at runtime)
    std::string error;
    platform::WindowsVersionInfo info;
    const WindowsProjectSettings& windows = settings->getWindowsProjectSettings();
    info.productName = windows.productName.empty() ? project->getName() : windows.productName;
    info.companyName = windows.companyName;
    info.fileVersion = windows.fileVersion;
    info.productVersion = windows.productVersion;
    fs::path icon = settings->getWindowIcon();
    if (!icon.empty() && icon.is_relative()) icon = project->getProjectPath() / icon;
    if (platform::canPatchExecutableResources()) {
        if (!platform::patchExecutableResources(stagingDir / app, icon, info, error)) {
            setError("Windows resources: " + error);
            return false;
        }
    } else {
        warn("W-ICON-NONWINDOWS", app + " keeps the engine's icon and version resources (they are patched on a Windows host only); the "
                                  "window and taskbar icon come from icon.png at runtime");
    }
    std::lock_guard<std::mutex> lock(progressMutex);
    result.executable = stagingDir / app;
    result.artifacts = {stagingDir / app};
    return true;
}

std::string editor::Exporter::windowsSigningBlocker() const {
    const WindowsCodeSigning& signing = settings->getWindowsProjectSettings().signing;
    if (!signing.enabled) return "";
    platform::SigningRequest request;
    request.settings = signing;
    request.projectDir = project->getProjectPath();
    request.passwordGiven = config.signingPasswordGiven;
    request.password = config.signingPassword;
    const std::string blocker = platform::signingBlocker(request);
    return blocker.empty() ? "" : "Code Signing: " + blocker;
}

bool editor::Exporter::signWindowsBuild(const fs::path& root) {
    const WindowsCodeSigning& signing = settings->getWindowsProjectSettings().signing;
    if (!signing.enabled) return true;
    setProgressRaw("Signing the Windows build...", 0.95f);
    platform::SigningRequest request;
    request.settings = signing;
    request.projectDir = project->getProjectPath();
    request.workDir = project->getProjectInternalPath() / "export" / "signing";
    request.passwordGiven = config.signingPasswordGiven;
    request.password = config.signingPassword;
    platform::SigningOutcome outcome;
    std::string error;
    const bool ok = platform::signWindowsFiles(request, root, platform::signTargets(root), outcome, error);
    // the password lives no longer than the signing
    std::fill(config.signingPassword.begin(), config.signingPassword.end(), '\0');
    config.signingPassword.clear();
    if (!ok) {
        setError("Code Signing: " + error);
        return false;
    }
    Out::info("Code Signing: %zu file(s) signed with %s%s", outcome.files.size(), outcome.tool.c_str(),
              outcome.kept.empty() ? "" : (", " + std::to_string(outcome.kept.size()) + " signed already").c_str());
    buildReport.signing = {signing.method, outcome.tool, platform::timestampUrlOf(signing), outcome.files, outcome.kept};
    {
        std::lock_guard<std::mutex> lock(progressMutex);
        result.signingTool = outcome.tool;
        result.signedFiles = outcome.files;
        result.signingKept = outcome.kept;
    }
    // (both methods write their manifest after this: it lists the signed files' hashes)
    return true;
}

bool editor::Exporter::finalizeMacOS() {
    setProgressRaw("Finishing the macOS build...", 0.9f);
    const std::string app = getAppName();
    const fs::path bundle = stagingDir / (app + ".app");
    platform::MacBundleSettings macBundle;
    const MacOSProjectSettings& mac = settings->getMacOSProjectSettings();
    macBundle.bundleName = mac.applicationName.empty() ? project->getName() : mac.applicationName;
    macBundle.executable = app;
    macBundle.bundleIdentifier = mac.bundleIdentifier.empty() ? "com.jasperengine." + app : mac.bundleIdentifier;
    macBundle.version = mac.versionName.empty() ? "1.0" : mac.versionName;
    macBundle.build = mac.buildNumber.empty() ? "1" : mac.buildNumber;
    macBundle.highDpi = mac.highDpi;
    fs::path icon = mac.icon.empty() ? settings->getWindowIcon() : mac.icon;
    if (!icon.empty() && icon.is_relative()) icon = project->getProjectPath() / icon;
    macBundle.iconPng = icon;
    // the privacy manifest and Info.plist entries (macos.plist_entries) the source export has too
    const ApplePrivacy::Composed privacy = ApplePrivacy::compose(project->getProjectPath(), settings->getApplePrivacy(), "macos");
    warnPrivacy("macOS", privacy.warnings);
    macBundle.privacyManifest = ApplePrivacy::toXml(privacy.manifest);
    // then App Transport Security, as the source export writes them (Player > Allow Insecure HTTP), and the
    // microphone's usage string with the hardened runtime's audio-input entitlement only for a game that
    // declares microphone use (Player > Microphone Usage Description)
    macBundle.customizePlist = [entries = mac.plistEntries, insecure = settings->getApplicationSettings().allowInsecureHttp,
                                usage = microphoneUsage()](std::string& plist) {
        applyMicrophoneUsage(plist, usage);
        applyNativePlistEntries(plist, entries, "");
        writeAppTransportSecurity(plist, insecure);
    };
    if (!microphoneUsage().empty()) macBundle.entitlements = platform::microphoneEntitlements();
    std::string error;
    std::vector<BuildWarning> warnings;
    if (!platform::finishMacBundle(bundle, macBundle, warnings, error)) {
        setError("macOS bundle: " + error);
        return false;
    }
    for (const BuildWarning& warning : warnings) warn(warning.code, warning.message);
    std::lock_guard<std::mutex> lock(progressMutex);
    result.executable = bundle / "Contents" / "MacOS" / app;
    result.artifacts = {bundle};
    return true;
}

// ---------------------------------------------------------------- web (R15)

std::string editor::Exporter::composeWebPage(std::string page, const std::string& title, const std::string& headInclude, bool resize,
                                             bool hideUi, bool favicon, int canvasWidth, int canvasHeight, bool threads,
                                             const std::string& nativeScripts) {
    auto replaceAll = [&page](const std::string& marker, const std::string& value) {
        for (size_t at = page.find(marker); at != std::string::npos; at = page.find(marker, at + value.size())) page.replace(at, marker.size(), value);
    };
    // what the Compile build's apply.cmake adds to the head: the native bridge's stub first
    std::string extra = std::string(webNativeStub()) + "\n" + headInclude + "\n";
    if (favicon) extra += "<link rel=\"icon\" href=\"favicon.png\">\n";
    if (resize)
        extra += "<style>html, body { margin: 0; width: 100%; min-height: 100%; } #canvas { width: 100% !important; height: 100vh !important; "
                 "height: 100dvh !important; display: block; border: 0; padding: 0; }</style>\n";
    if (hideUi) extra += "<style>#loading { display: none !important; }</style>\n";
    extra += nativeScripts;
    if (page.find("{{JASPERENGINE_HEAD_INCLUDE}}") == std::string::npos) {
        const size_t head = page.find("</head>");
        if (head != std::string::npos) page.insert(head, extra);
    } else {
        replaceAll("{{JASPERENGINE_HEAD_INCLUDE}}", extra);
    }
    replaceAll("{{JASPERENGINE_TITLE}}", escapeXml(title));
    replaceAll("{{JASPERENGINE_THREADS}}", threads ? "true" : "false");
    replaceAll("{{JASPERENGINE_CANVAS_WIDTH}}", std::to_string(canvasWidth));
    replaceAll("{{JASPERENGINE_CANVAS_HEIGHT}}", std::to_string(canvasHeight));
    std::string loader = "<script src=\"player-loader.js\" data-st=\"jasperengine-player-st.js\"";
    if (threads) loader += " data-mt=\"jasperengine-player-mt.js\" data-worker=\"coi-serviceworker.js\"";
    loader += " data-pack=\"content.jpak\" data-manifest=\"content-manifest.json\"></script>";
    replaceAll("{{JASPERENGINE_LOADER}}", loader);
    return page;
}

bool editor::Exporter::finalizeWeb() {
    setProgressRaw("Finishing the web build...", 0.9f);
    std::error_code ec;
    const bool threads = settings->getThreadingSettings().webMultithreaded || config.webMultithreaded;
    // the pthreads player and its isolation worker ship only when the project asks for them
    if (!threads) {
        for (const char* file : {"jasperengine-player-mt.js", "jasperengine-player-mt.wasm", "jasperengine-player-mt.worker.js", "coi-serviceworker.js"})
            fs::remove(stagingDir / file, ec);
    } else if (!fs::is_regular_file(stagingDir / "jasperengine-player-mt.js", ec)) {
        setError("player " + player->id + " has no multithreaded build (jasperengine-player-mt.js): Project Settings > Player > "
                 "Threading > Web: Multithreaded needs it");
        return false;
    }
    for (const char* file : {"jasperengine-player-st.js", "jasperengine-player-st.wasm", "player-loader.js", "index.html"}) {
        if (!fs::is_regular_file(stagingDir / file, ec)) {
            setError("player " + player->id + " has no files/" + std::string(file));
            return false;
        }
    }
    // the page: the runtime's player.html (staged as index.html), wrapped in the project's own
    // shell as the Compile build wraps Emscripten's ({{JASPERENGINE_DEFAULT_HTML}})
    std::string page;
    if (!readText(stagingDir / "index.html", page)) {
        setError("Cannot read the player's index.html");
        return false;
    }
    const WebProjectSettings& web = settings->getWebProjectSettings();
    if (!web.customHtmlShell.empty()) {
        const fs::path shell = web.customHtmlShell.is_absolute() ? web.customHtmlShell : project->getProjectPath() / web.customHtmlShell;
        std::string text;
        if (!readText(shell, text)) {
            setError("Cannot read the custom web HTML shell " + shell.string());
            return false;
        }
        const size_t marker = text.find("{{JASPERENGINE_DEFAULT_HTML}}");
        if (marker == std::string::npos) {
            setError("Custom web HTML shell must contain {{JASPERENGINE_DEFAULT_HTML}}");
            return false;
        }
        page = text.replace(marker, std::string("{{JASPERENGINE_DEFAULT_HTML}}").size(), page);
    }
    // the native plugins (plugins/native/web/*.js, web.script_urls), as the Compile build has them:
    // copied to plugins/ next to the page
    // (the flat web/ folder's, then each drop-in plugin folder's as <Name>/x.js, S103 R22)
    std::vector<std::string> nativeFiles = webNativePluginFiles(NativePlugins::root(project->getProjectPath()) / "web");
    const size_t flatCount = nativeFiles.size();
    for (const std::string& file : webNativeFolderFiles(NativePlugins::root(project->getProjectPath()))) nativeFiles.push_back(file);
    if (!nativeFiles.empty()) {
        for (size_t i = 0; i < nativeFiles.size(); i++) {
            const std::string& file = nativeFiles[i];
            const bool flat = i < flatCount;
            const size_t slash = file.find('/');
            const fs::path from = flat ? NativePlugins::root(project->getProjectPath()) / "web" / FileUtils::pathFromUtf8(file)
                                       : NativePlugins::root(project->getProjectPath()) / FileUtils::pathFromUtf8(file.substr(0, slash)) / "web" /
                                             FileUtils::pathFromUtf8(file.substr(slash + 1));
            fs::create_directories((stagingDir / "plugins" / FileUtils::pathFromUtf8(file)).parent_path(), ec);
            fs::copy_file(from, stagingDir / "plugins" / FileUtils::pathFromUtf8(file), fs::copy_options::overwrite_existing, ec);
            if (ec) {
                setError("Cannot copy the web native plugin " + file + ": " + ec.message());
                return false;
            }
        }
    }
    // a development page reports its log to the editor that serves it (R11); a release page carries no reporter
    const std::string headInclude = config.developmentBuild || config.buildType == "Debug" ? web.headInclude + "\n" + platform::webDevelopmentReporter()
                                                                                         : web.headInclude;
    page = composeWebPage(page, settings->getApplicationName(web.applicationName), headInclude, web.resizeCanvasToWindow,
                          web.hideEmscriptenUI, true,
                          settings->getCanvasWidth(), settings->getCanvasHeight(), threads, webNativeScripts(web.scriptUrls, nativeFiles));
    // content-bundles R50: a protected build's manifest is inside its pack, fetched with it
    if (protection) {
        const std::string attribute = " data-manifest=\"content-manifest.json\"";
        const size_t at = page.find(attribute);
        if (at != std::string::npos) page.erase(at, attribute.size());
    }
    if (page.find("player-loader.js") == std::string::npos) {
        setError("The web page does not load player-loader.js (a custom shell keeps {{JASPERENGINE_DEFAULT_HTML}} or {{JASPERENGINE_LOADER}})");
        return false;
    }
    std::string error;
    if (!writeText(stagingDir / "index.html", page, error)) {
        setError(error);
        return false;
    }
    if (threads) {
        // hosts that read a _headers file (Netlify, Cloudflare Pages) send the isolation headers
        if (!writeText(stagingDir / "_headers", "/*\n  Cross-Origin-Opener-Policy: same-origin\n  Cross-Origin-Embedder-Policy: require-corp\n", error)) {
            setError(error);
            return false;
        }
    }
    // the notices next to the page
    if (!copyInto(contentDir / "licenses", stagingDir / "licenses", error)) {
        setError(error);
        return false;
    }
    if (fs::is_regular_file(contentDir / "THIRD-PARTY-NOTICES.txt", ec) &&
            !copyOrFail(contentDir / "THIRD-PARTY-NOTICES.txt", stagingDir / "THIRD-PARTY-NOTICES.txt")) {
        return false;
    }
    if (!writeWebFavicon(stagingDir / "favicon.png")) return false;
    std::lock_guard<std::mutex> lock(progressMutex);
    result.executable = stagingDir / "index.html";
    result.artifacts = {stagingDir / "index.html", stagingDir / "content.jpak"};
    return true;
}

// ---------------------------------------------------------------- Android (R13), iOS (R14)

bool editor::Exporter::finalizeAndroid() {
    // R60: every library the package takes from the runtime, before it is made (an Android Compile
    // build's own were checked as its native build stripped them)
    if (androidLibraries.empty()) {
        std::vector<fs::path> libraries;
        std::error_code ec;
        for (const auto& abi : fs::directory_iterator(player->dir / "android" / "lib", ec))
            for (const auto& library : fs::directory_iterator(abi.path(), ec))
                if (library.path().extension() == ".so") libraries.push_back(library.path());
        std::sort(libraries.begin(), libraries.end());
        if (!checkReleaseSymbols(libraries, false, "the player runtime " + player->id +
                                                       " carries them: install the release's runtime again (players install), or make a Development Build"))
            return false;
    }
    setProgressRaw("Packaging for Android...", 0.9f);
    platform::AndroidPackage package;
    const AndroidProjectSettings& android = settings->getAndroidProjectSettings();
    package.settings = android;
    // Player > Microphone Usage Description: RECORD_AUDIO only for a game that declares microphone use
    warnUndeclaredRecordAudio();
    package.presentation = settings->getPresentationSettings();
    package.label = settings->getApplicationName(android.applicationName);
    if (package.label.empty()) package.label = project->getName();
    package.applicationId = applicationId();
    package.versionCode = std::max(1u, settings->getApplicationVersionCode(android.versionCode));
    package.versionName = settings->getApplicationVersion(android.versionName);
    if (package.versionName.empty()) package.versionName = "1.0";
    package.astc = !settings->getTextureSettings().androidEtc2Fallback;
    package.allowInsecureHttp = settings->getApplicationSettings().allowInsecureHttp;
    package.runtimeDir = player->dir / "android";
    package.contentDir = contentDir;
    package.projectPath = project->getProjectPath();
    package.format = config.androidFormat;
    package.debug = config.buildType == "Debug" || config.developmentBuild;
    // what a Gradle project of the game declares (#1133): the code the build ships is in the export
    // folder (cookContent copied it there)
    const fs::path exportRoot = getExportProjectRoot();
    package.permissions = androidManifestPermissions(*project, android, package.debug, exportRoot,
                                                     {exportRoot / "lua", exportRoot / "assets", exportRoot / "scripts"});
    package.keystore = android.keystorePath.empty() || android.keystorePath.is_absolute() ? android.keystorePath
                                                                                         : project->getProjectPath() / android.keystorePath;
    package.keystoreAlias = android.keystoreAlias;
    package.keystorePassword = config.keystorePassword;
    package.keyPassword = config.keyPassword;
    // an Android Compile build (S103 R6): the player template with the editor-built libraries,
    // the content at the assets root its library reads, a release bundle's debug metadata
    if (!androidLibraries.empty()) {
        package.nativeLibraries = androidLibraries;
        package.contentFolder.clear();
        package.bundleMetadata = androidDebugMetadata;
    }
    // an App Bundle (Google Play serves each device its ABI), one APK per selected ABI, or the
    // universal APK of every selected ABI (Project Settings > Android > Package Format)
    std::vector<std::vector<std::string>> packages;
    if (!config.androidRunAbi.empty()) {
        // Build And Run: one APK of the device's ABI, whatever the Package Format (R3)
        package.format = AndroidFormat::Apk;
        packages.push_back({config.androidRunAbi});
    } else if (config.androidFormat == AndroidFormat::ApkPerAbi) {
        for (const std::string& abi : platform::selectedAndroidAbis(android)) packages.push_back({abi});
        if (packages.empty()) {
            setError("no Android architecture is selected (Project Settings > Android > Architectures)");
            return false;
        }
    } else {
        packages.push_back({});
    }
    std::vector<fs::path> outputs;
    std::string error;
    std::vector<BuildWarning> warnings;
    for (const std::vector<std::string>& abis : packages) {
        package.abis = abis;
        const std::string suffix = abis.empty() ? "" : "-" + abis.front();
        package.workDir = config.targetDir / ("android" + suffix);
        package.output = stagingDir / (getAppName() + suffix + (package.format == AndroidFormat::Aab ? ".aab" : ".apk"));
        if (!platform::buildAndroidPackage(package, commandRunner, [this]() { return isCancelled(); }, warnings, error)) {
            setError(error);
            return false;
        }
        outputs.push_back(package.output);
    }
    for (BuildWarning& warning : platform::bundleSymbolsSizeWarnings(outputs)) warnings.push_back(std::move(warning));
    // one warning per kind, though each package of a per-ABI build gives its own
    std::set<std::string> warned;
    for (const BuildWarning& warning : warnings)
        if (warned.insert(warning.code + "\n" + warning.message).second) warn(warning.code, warning.message);
    std::lock_guard<std::mutex> lock(progressMutex);
    result.executable = outputs.front();
    result.artifacts = outputs;
    result.debuggable = package.debug && platform::androidRuntimeHasDebuggableMarker(package.runtimeDir);
    return true;
}

bool editor::Exporter::finalizeIOS() {
    setProgressRaw("Writing the Xcode project...", 0.9f);
    platform::IosProjectSettings xcode;
    const IOSProjectSettings& ios = settings->getIOSProjectSettings();
    xcode.appName = getAppName();
    xcode.displayName = ios.applicationName.empty() ? project->getName() : ios.applicationName;
    xcode.bundleIdentifier = applicationId();
    xcode.version = ios.versionName.empty() ? "1.0" : ios.versionName;
    xcode.build = ios.buildNumber.empty() ? "1" : ios.buildNumber;
    xcode.teamId = ios.teamId;
    xcode.exportMethod = ios.exportMethod;
    xcode.hideStatusBar = ios.hideStatusBar;
    xcode.presentation = settings->getPresentationSettings();
    fs::path icon = ios.icon.empty() ? settings->getWindowIcon() : ios.icon;
    if (!icon.empty() && icon.is_relative()) icon = project->getProjectPath() / icon;
    xcode.iconPng = icon;
    xcode.runtimeDir = player->dir / "ios";
    xcode.projectDir = stagingDir / getAppName();
    xcode.simulator = config.iosSimulator;
    std::string error;
    std::vector<std::string> notes;
    std::vector<fs::path> artifacts;
    std::vector<BuildWarning> warnings;
    if (!platform::stageIosProject(xcode, error)) {
        setError(error);
        return false;
    }
    // the game's Objective-C/Swift plugins, SDKs, packages, Info.plist entries, entitlements and
    // privacy manifest: the template is an Xcode project, so they are carried, not dropped
    if (!addNativeToIosPlayer(xcode.projectDir)) return false;
    if (!platform::buildIosProject(xcode, commandRunner, [this]() { return isCancelled(); }, artifacts, notes, warnings, error)) {
        setError(error);
        return false;
    }
    for (const BuildWarning& warning : warnings) warn(warning.code, warning.message);
    // a note names the project where the build ends up, not the staging folder it is swapped from
    const std::string staged = stagingDir.string(), published = config.destinationDir.string();
    for (std::string& note : notes) {
        for (size_t at = note.find(staged); at != std::string::npos; at = note.find(staged, at + published.size()))
            note.replace(at, staged.size(), published);
        Out::info("%s", note.c_str());
    }
    std::lock_guard<std::mutex> lock(progressMutex);
    result.notes = notes;
    result.artifacts = artifacts;
    result.executable = artifacts.empty() ? xcode.projectDir : artifacts.front();
    return true;
}
