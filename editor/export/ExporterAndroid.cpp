// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// An Android build with native code, made in the editor (docs/specs/S103-android-compile-in-editor.md
// R2-R6): the Compile build's generation steps (runExport), then per ABI the game's native library
// with the pinned NDK and CMake, on S102's engine library archive of that ABI or in the shared
// compile tree, stripped as the Android Gradle plugin strips it; then the player template of the
// build's flavour repacked (S30 R13) with those libraries and the game's content. No Gradle runs.

#include "Exporter.h"

#include "App.h"
#include "EditorVersion.h"
#include "Generator.h"
#include "Out.h"
#include "export/AndroidNativeBuild.h"
#include "export/EngineLibrary.h"
#include "io/AtomicFile.h"
#include "platform/AndroidPackager.h"
#include "platform/PinnedDownload.h"
#include "player/PlayerModules.h"
#include "players/PlayerRuntimes.h"
#include "publish/Notices.h"
#include "publish/PayloadValidator.h"
#include "toolchains/Toolchains.h"
#include "util/FileUtils.h"
#include "util/ZipArchive.h"

#include <algorithm>
#include <fstream>
#include <optional>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    // a tree's files copied over another, keeping what is there (the content roots merge as the
    // Gradle template's sync merges them: assets, lua and the cooked content at one root)
    bool androidMergeTree(const fs::path& from, const fs::path& to, const std::vector<std::string>& skip, std::string& error) {
        std::error_code ec;
        if (!fs::exists(from, ec)) return true;
        for (auto it = fs::recursive_directory_iterator(from, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            const std::string relative = it->path().lexically_relative(from).generic_string();
            if (std::any_of(skip.begin(), skip.end(), [&relative](const std::string& s) { return relative == s || relative.rfind(s + "/", 0) == 0; })) {
                if (it->is_directory(ec)) it.disable_recursion_pending();
                continue;
            }
            const fs::path target = to / it->path().lexically_relative(from);
            if (it->is_directory(ec)) {
                fs::create_directories(target, ec);
            } else if (it->is_regular_file(ec)) {
                fs::create_directories(target.parent_path(), ec);
                fs::copy_file(it->path(), target, fs::copy_options::overwrite_existing, ec);
            }
            if (ec) {
                error = "cannot copy " + it->path().string() + " to " + target.string() + ": " + ec.message();
                return false;
            }
        }
        if (ec) {
            error = "cannot read " + from.string() + ": " + ec.message();
            return false;
        }
        return true;
    }

    // a pinned AAR's prefab/ folder, extracted once into the tools cache
    bool androidAarPrefab(const androidnative::PinnedAar& aar, const std::function<bool()>& cancelled, fs::path& prefab, std::string& error) {
        const fs::path tools = App::getUserCacheBaseDir() / "jasperengine" / "tools";
        const std::string coordinate = aar.coordinate;
        const std::string file = coordinate.substr(coordinate.find(':') + 1);
        std::string flat = file;
        std::replace(flat.begin(), flat.end(), ':', '-');
        prefab = tools / "prefab" / (flat + "-" + std::string(aar.sha256).substr(0, 12)) / "prefab";
        std::error_code ec;
        if (fs::is_regular_file(prefab / "prefab.json", ec)) return true;
        platform::PinnedDownload download;
        download.what = coordinate;
        download.url = androidnative::mavenAarUrl(coordinate);
        download.sha256 = aar.sha256;
        download.target = tools / (flat + ".aar");
        if (!platform::fetchPinned(download, cancelled, error)) return false;
        ZipReader zip;
        if (!zip.open(download.target, error)) return false;
        // unpacked beside, then renamed into place whole
        const fs::path temp = prefab.parent_path().string() + ".unpacking-" + std::to_string(io::currentProcessId());
        fs::remove_all(temp, ec);
        for (const ZipEntryInfo& entry : zip.entries()) {
            if (entry.directory || entry.name.rfind("prefab/", 0) != 0 || entry.name.find("..") != std::string::npos) continue;
            std::vector<uint8_t> bytes;
            if (!zip.read(entry.name, bytes, error)) return false;
            const io::WriteResult written =
                io::writeFileAtomic(temp / FileUtils::pathFromUtf8(entry.name), std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
            if (!written.ok()) {
                error = "cannot unpack " + coordinate + ": " + io::describeWriteError(written);
                fs::remove_all(temp, ec);
                return false;
            }
        }
        fs::remove_all(prefab.parent_path(), ec);
        if (!io::renameWithRetry(temp, prefab.parent_path(), ec)) {
            error = "cannot unpack " + coordinate + " into " + prefab.parent_path().string() + ": " + ec.message();
            fs::remove_all(temp, ec);
            return false;
        }
        return true;
    }

}

std::string editor::Exporter::androidNdkRevision() const {
    return androidTools ? androidTools->ndkRevision : std::string();
}

void editor::Exporter::runAndroidCompile(const BuildMethodChoice& choice) {
    {
        std::lock_guard<std::mutex> lock(progressMutex);
        result.androidRoute = choice.androidRoute;
    }
    if (config.contentOnly) {
        // Patch And Run sends content to the prebuilt player's development folder, which only it reads
        setError("Patch And Run needs the prebuilt player, and this project compiles (" + choice.reasons.front() + "): use Build And Run");
        return;
    }
    // the managed tools (S103 R1, D4): the pinned NDK and CMake, never another from PATH
    toolchains::ProbeContext context;
    context.androidTargetSdk = settings->getAndroidProjectSettings().targetSdk;
    // (the template route builds its template with the pinned Gradle too)
    const toolchains::AndroidToolset toolset = toolchains::android(context, choice.androidRoute == AndroidRoute::Template);
    if (!toolset.ok()) {
        const std::optional<toolchains::Block> block = toolchains::blockFor(toolset.problems);
        std::string message = "needs the Android tools to compile native code (" + choice.reasons.front() + ")";
        if (block) {
            message += ":\n" + block->message;
            if (!block->next.empty()) message += "\nInstall them: " + block->next;
        }
        setError(message);
        return;
    }
    if (!toolset.pinned) warn("W-TOOLCHAIN-UNPINNED", "the Android SDK chosen in Preferences > External Tools is not the editor's pinned one");
    androidTools = std::make_shared<androidnative::NativeTools>(androidnative::nativeTools(toolset));
    if (!androidTools->ok()) {
        std::string missing;
        for (const std::string& file : androidTools->missing) missing += "\n  - " + file;
        setError("the Android NDK or CMake is incomplete (reinstall them: jasperengine-editor toolchains install android):" + missing);
        return;
    }
    // the repack's template: the player runtime of the build's flavour (R6)
    // (the template route repacks the project's own template, R11: it needs no player runtime)
    if (!player && choice.androidRoute != AndroidRoute::Template) {
        const std::string id = playerIdFor(config, config.developmentBuild);
        setError("an Android build with native code repacks the " + id + " player runtime's template: download it in Build Settings "
                 "(or `jasperengine-editor players download " + id + "`)");
        return;
    }
    androidAbis = config.androidRunAbi.empty() ? platform::selectedAndroidAbis(settings->getAndroidProjectSettings())
                                               : std::vector<std::string>{config.androidRunAbi};
    if (androidAbis.empty()) {
        setError("no Android architecture is selected (Project Settings > Android > Architectures)");
        return;
    }
    androidLibraries.clear();
    androidDebugMetadata.clear();
    config.selectedBackends = {shaderBackendOf(config.platform, config.graphicBackend)};

    // content-bundles R59, R61: the keys, the stamp and the certificates the generated key routine
    // (copyGenerated, compiled into the game's library) is made for
    if (!prepareProtection(BuildMethod::Compile)) return;

    androidCompile = true;
    holdFinish = true;
    runExport();
    holdFinish = false;
    androidCompile = false;
    if (getProgress().failed) return;
    // both routes stage the content the same way; the fast route repacks the player template, the
    // template route the project's (R11, repackAndroidTemplate)
    const bool packaged = stageAndroidCompileContent() &&
                          (choice.androidRoute == AndroidRoute::Template ? repackAndroidTemplate(choice) : packageAndroidCompile());
    if (!packaged) {
        discardStaging();
        return;
    }
    measureBuildEngine(config.destinationDir);
    if (!writeBuildReport(config.destinationDir, "compile")) return;
    setProgressRaw("Build complete", 1.0f);
    {
        std::lock_guard<std::mutex> lock(progressMutex);
        progress.finished = true;
    }
    Out::info("Build completed: %s", config.destinationDir.string().c_str());
}

bool editor::Exporter::androidPrefabPackages(const std::string& abi, std::map<std::string, fs::path>& packageDirs) {
    // R4: in the shared tree, the AARs the template pins (an engine library archive brings its own
    // copies, which its prebuilt configure imports)
    std::vector<androidnative::PrefabPackage> packages;
    for (const androidnative::PinnedAar& aar : androidnative::pinnedAars()) {
        fs::path prefab;
        std::string error;
        if (!androidAarPrefab(aar, [this]() { return isCancelled(); }, prefab, error)) {
            setError(isCancelled() ? "Build cancelled" : "GameActivity and Swappy for the native library: " + error);
            return false;
        }
        androidnative::PrefabPackage package;
        if (!androidnative::readPrefabPackage(prefab, package, error)) {
            setError(error);
            return false;
        }
        packages.push_back(package);
    }
    const fs::path out = config.targetDir / "prefab-config" / abi;
    std::error_code ec;
    fs::remove_all(out, ec);
    for (const androidnative::PrefabPackage& package : packages) {
        std::string error;
        if (!androidnative::writePrefabConfig(package, abi, out, packageDirs, error)) {
            setError(error);
            return false;
        }
    }
    return true;
}

bool editor::Exporter::buildAndroidAbi(const std::string& abi, const fs::path& engineLibrary, std::vector<std::string>& refusal) {
    const androidnative::NativeTools& tools = *androidTools;
    androidnative::Configure configure;
    configure.abi = abi;
    configure.minSdk = settings->getAndroidProjectSettings().minSdk;
    configure.sourceDir = config.targetDir;
    configure.buildDir = config.targetDir / ("build-android-" + abi + (engineLibrary.empty() ? "" : "-prebuilt"));
    configure.development = config.developmentBuild;
    configure.graphicBackend = config.graphicBackend;
    configure.sharedArgs = androidnative::readCMakeArgs(config.targetDir / "workspaces" / "androidstudio" / "cmake-args.txt");
    configure.prebuiltEngine = engineLibrary;
    if (engineLibrary.empty() && !androidPrefabPackages(abi, configure.packageDirs)) return false;

    // CMake cannot change toolchains in place: a tree of another kit is started again
    std::error_code ec;
    const std::string kit = androidnative::kitId(tools, configure);
    const fs::path marker = configure.buildDir / ".jasperengine_export_kit";
    {
        std::ifstream in(marker, std::ios::binary);
        const std::string previous((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (fs::exists(configure.buildDir, ec) && previous != kit) {
            Out::info("Android %s: the build settings changed, its build folder starts again", abi.c_str());
            fs::remove_all(configure.buildDir, ec);
        }
    }
    setProgressRaw("Configuring the native library (" + abi + ")...", 0.55f);
    refusal.clear();
    buildErrors.clear();
    const bool prebuilt = !engineLibrary.empty();
    const bool configured = commandRunner.run(androidnative::configureArguments(tools, configure), config.targetDir, [&](const std::string& line) {
        // (a refusal's wrapped lines follow it)
        if (prebuilt && (EngineLibrary::isRefusal(line) || !refusal.empty())) refusal.push_back(line);
        Out::build("%s", line.c_str());
        buildErrors.add(line);
        setDetail(line);
    });
    if (!configured) {
        if (isCancelled()) setError("Build cancelled");
        // an archive's refusal is the caller's fallback; any other failure is the build's
        else if (refusal.empty()) failBuild("Configuring the Android native library (" + abi + ") failed");
        return false;
    }
    if (!writeOrFail(marker, kit)) return false;

    setProgressRaw("Compiling the native library (" + abi + ")...", 0.6f);
    buildErrors.clear();
    const std::vector<std::string> build = {tools.cmake.string(), "--build", configure.buildDir.string(), "--target", "jasperengine-android",
                                            "--parallel", std::to_string(effectiveBuildJobs())};
    const bool built = commandRunner.run(build, configure.buildDir, [this](const std::string& line) {
        Out::build("%s", line.c_str());
        buildErrors.add(line);
        float fraction = 0.0f;
        std::lock_guard<std::mutex> lock(progressMutex);
        progress.detailLine = line;
        if (Generator::parseBuildProgress(line, fraction)) progress.overallProgress = 0.6f + 0.25f * fraction;
    });
    if (!built) {
        if (isCancelled()) setError("Build cancelled");
        else failBuild("Compiling the Android native library (" + abi + ") failed");
        return false;
    }

    // R5: stripped into the package as AGP strips, the unstripped copy kept as the build's symbols
    const fs::path library = androidnative::builtLibrary(configure.buildDir);
    const fs::path packaged = configure.buildDir / "package";
    fs::remove_all(packaged, ec);
    fs::create_directories(packaged, ec);
    const fs::path cxx = androidnative::cxxShared(tools, abi);
    for (const fs::path& input : {library, cxx}) {
        if (!fs::is_regular_file(input, ec)) {
            setError("the Android native build made no " + input.string());
            return false;
        }
        const fs::path output = packaged / input.filename();
        if (!commandRunner.run(androidnative::stripArguments(tools, input, output), configure.buildDir)) {
            setError(isCancelled() ? "Build cancelled" : "llvm-strip failed on " + input.string());
            return false;
        }
        androidLibraries[abi].push_back(output);
    }
    if (!checkReleaseSymbols(androidLibraries[abi], false,
                             "llvm-strip --strip-unneeded left them, or the link exported more than platform/android/exports.map keeps; "
                             "or make a Development Build"))
        return false;
    const fs::path symbols = androidSymbolsDir() / abi;
    fs::create_directories(symbols, ec);
    fs::copy_file(library, symbols / library.filename(), fs::copy_options::overwrite_existing, ec);
    if (ec) {
        setError("Symbols: cannot copy " + library.string() + ": " + ec.message());
        return false;
    }
    // a release App Bundle carries the debug metadata Google Play symbolicates with, at Project Settings > Android >
    // Debug Symbols' level (the full symbols are kept above whatever it is)
    const std::string level = settings->getAndroidProjectSettings().debugSymbols;
    if (androidnative::bundlesDebugMetadata(level, config.developmentBuild, config.androidFormat == AndroidFormat::Aab, !config.androidRunAbi.empty())) {
        const fs::path metadata = configure.buildDir / androidnative::debugMetadataFile(androidnative::LIBRARY, level);
        if (!commandRunner.run(androidnative::debugMetadataArguments(tools, library, metadata, level), configure.buildDir)) {
            setError(isCancelled() ? "Build cancelled" : "llvm-objcopy failed on " + library.string());
            return false;
        }
        androidDebugMetadata[androidnative::debugMetadataPath(abi, androidnative::LIBRARY, level)] = metadata;
    }
    return true;
}

bool editor::Exporter::selectAndroidEngineLibraries() {
    // S102 R5 per ABI (one archive per ABI, R2), before the compile tree is generated: a variant's
    // archive compiles with its module switches (prebuiltModules)
    prebuiltEngine = false;
    prebuiltEngineDir.clear();
    prebuiltModules.clear();
    androidEngineLibraries.clear();
    EngineLibraryRequest request = engineLibraryRequestFor(project, BuildPlatform::Android, config.graphicBackend, config.developmentBuild);
    request.buildType = config.buildType;
    request.modules = compiledModules();
    request.mode = config.engineLibrary;
    const EngineLibraryEnvironment environment = EngineLibraryEnvironment::current(config.engineLibsDir);
    setProgress("Choosing the engine libraries...", 0.2f);
    for (const std::string& abi : androidAbis) {
        request.arch = EngineLibrary::androidArch(abi);
        EngineLibrarySelection selection = EngineLibrary::select(request, environment);
        AndroidAbiEngineLibrary chosen;
        chosen.abi = abi;
        if (config.engineLibrary == EngineLibraryMode::Prebuilt && selection.use != EngineLibraryUse::Prebuilt) {
            std::string reasons;
            for (const std::string& reason : selection.reasons) reasons += "\n  - " + reason;
            setError("this project cannot use a prebuilt engine library for " + abi + ":" + reasons);
            return false;
        }
        if (selection.use == EngineLibraryUse::Blocked) {
            setError(selection.block.message + "\n" + selection.block.fixLabel +
                     (selection.block.fixCommand.empty() ? std::string() : " (" + selection.block.fixCommand + ")") +
                     "\nOr compile the engine instead: Build Settings > Engine Library > Compile Locally (--engine-library local).");
            return false;
        }
        if (selection.use == EngineLibraryUse::Prebuilt && !selection.installed()) {
            // R4: installed from the libs dir, or downloaded, the first time (the build's cancel stops it)
            std::string installedId, error;
            std::vector<std::string> warnings;
            bool installed = false;
            if (!selection.archive.empty()) {
                setProgress("Installing the engine library " + selection.id + "...", 0.2f);
                installed = EngineLibrary::install(selection.archive, {}, installedId, warnings, error,
                                                   environment.releaseEditor ? &environment.hashes : nullptr);
            } else {
                setProgress("Downloading the engine library " + selection.id + "...", 0.2f);
                installed = EngineLibrary::download(selection.id, {}, &cancelRequested, installedId, warnings, error);
            }
            for (const std::string& warning : warnings) warn("W-ENGINE-LIBRARY", warning);
            if (isCancelled()) {
                setError("Build cancelled");
                return false;
            }
            if (installed) {
                if (const std::optional<EngineLibraryInfo> found = EngineLibrary::find(selection.id, environment)) selection.dir = found->dir;
                else error = "installed " + selection.id + ", but this editor does not take it (another version)";
            }
            if (selection.dir.empty()) {
                if (config.engineLibrary == EngineLibraryMode::Prebuilt) {
                    setError("the prebuilt engine library " + selection.id + " could not be installed: " + error);
                    return false;
                }
                selection.use = EngineLibraryUse::Local;
                selection.reasons = {"the engine library " + selection.id + " could not be installed: " + error};
            }
        }
        chosen.prebuilt = selection.use == EngineLibraryUse::Prebuilt;
        chosen.id = selection.id;
        chosen.dir = selection.dir;
        chosen.reason = chosen.prebuilt || selection.reasons.empty() ? std::string() : selection.reasons.front();
        if (chosen.prebuilt && !prebuiltEngine) {
            // the generated tree then writes the archive's option set (every title art sub-option)
            prebuiltEngine = true;
            prebuiltEngineDir = chosen.dir;
        }
        if (chosen.prebuilt && prebuiltModules.empty()) {
            // in the engine's order, as compiledModules() gives them
            for (const std::string& module : player::allModules())
                if (std::find(selection.modules.begin(), selection.modules.end(), module) != selection.modules.end()) prebuiltModules.push_back(module);
        }
        androidEngineLibraries.push_back(chosen);
    }
    return true;
}

void editor::Exporter::recordAndroidEngineLibraries() {
    std::string state, id;
    std::vector<std::string> reasons;
    androidEngineLibraryResult(androidEngineLibraries, state, id, reasons);
    std::lock_guard<std::mutex> lock(progressMutex);
    result.engineLibrary = state;
    result.engineLibraryId = id;
    result.engineLibraryReasons = reasons;
    result.androidAbis = androidAbis;
    if (state == "local" && config.engineLibrary == EngineLibraryMode::Auto) {
        std::string joined;
        for (const std::string& reason : reasons) joined += (joined.empty() ? "" : "; ") + reason;
        result.fallbacks.push_back({"engine_library", "prebuilt", "local", joined});
    }
}

bool editor::Exporter::buildAndroidLibraries() {
    std::error_code ec;
    fs::remove_all(androidSymbolsDir(), ec);
    for (AndroidAbiEngineLibrary& chosen : androidEngineLibraries) {
        if (isCancelled()) {
            setError("Build cancelled");
            return false;
        }
        std::vector<std::string> refusal;
        if (chosen.prebuilt) {
            Out::info("Android %s: linking the prebuilt engine library %s", chosen.abi.c_str(), chosen.id.c_str());
            if (buildAndroidAbi(chosen.abi, chosen.dir, refusal)) continue;
            if (getProgress().failed || refusal.empty()) return false;
            // R7: the archive is not this engine tree's: the shared tree builds it, unless prebuilt was forced
            const std::string reason = EngineLibrary::fingerprintMismatch(refusal);
            if (config.engineLibrary == EngineLibraryMode::Prebuilt) {
                setError("the prebuilt engine library " + chosen.id + " was refused: " + reason);
                return false;
            }
            Out::warning("Engine library %s: %s; building the engine in the shared compile tree", chosen.id.c_str(), reason.c_str());
            {
                // the refused configure's errors are not the build's
                std::lock_guard<std::mutex> lock(progressMutex);
                progress.abandonedLogId = Out::lastLogId();
            }
            chosen.prebuilt = false;
            chosen.reason = reason;
        }
        Out::info("Android %s: compiling the engine locally (%s)", chosen.abi.c_str(), chosen.reason.c_str());
        if (!buildAndroidAbi(chosen.abi, {}, refusal)) return false;
    }
    recordAndroidEngineLibraries();
    return true;
}

bool editor::Exporter::stageAndroidCompileContent() {
    // R7 of S30: the old build stays as it is until the new one is complete
    config.destinationDir = fs::absolute(config.destinationDir).lexically_normal();
    stagingDir = config.destinationDir.parent_path() / (config.destinationDir.filename().string() + ".staging-" + std::to_string(io::currentProcessId()));
    std::error_code ec;
    fs::remove_all(stagingDir, ec);
    fs::create_directories(stagingDir, ec);
    // the content at the assets root, as the Gradle template syncs it: the assets (without the
    // texture families of other platforms), the Lua tree and the cooked content
    setProgressRaw("Staging the content...", 0.86f);
    contentDir = config.targetDir / "android-content";
    fs::remove_all(contentDir, ec);
    fs::create_directories(contentDir, ec);
    std::string error;
    // content-bundles R50: a protected build packs its content in a content root's layout instead
    if (protection) {
        if (!stageProtectedLayout(contentDir, {"je-cooked/desktop", "je-cooked/web"})) return false;
    } else if (!androidMergeTree(getExportProjectRoot() / "assets", contentDir, {"je-cooked/desktop", "je-cooked/web"}, error) ||
               !androidMergeTree(getExportProjectRoot() / "lua", contentDir, {}, error) ||
               !androidMergeTree(getExportProjectRoot() / "content", contentDir, {}, error)) {
        setError(error);
        return false;
    }
    // the notices of what it compiled, read by people from the package as a prebuilt game's
    std::vector<std::string> staged;
    const std::vector<std::string> compiled = compiledModules();
    reportModules(compiled);
    if (!publish::stageCompileNotices(contentDir, compiled, staged, error)) {
        setError("Notices: " + error);
        return false;
    }
    // Android stages its own assets root instead of using the desktop/web copyLicenses step.
    if (!copyOrFail(config.targetDir / cortaoLicensePath(), contentDir / cortaoLicensePath())) return false;
    compileNotices.clear();
    for (const std::string& name : staged) {
        const size_t suffix = name.rfind("-LICENSE");
        if (suffix != std::string::npos && suffix + 8 == name.size()) compileNotices.push_back(name.substr(0, suffix));
    }
    // the symbols under the first library's hash (publish prepare finds them through the manifest)
    if (!androidLibraries.empty() && !keepBuildSymbols(androidLibraries.begin()->second.front())) return false;
    // R50: one encrypted pack at the assets root, where the game's library looks (its manifest inside)
    if (protection ? !protectCompiledContent(contentDir / "content.jpak", true) : !writeContentManifest(false)) return false;
    if (isCancelled()) {
        setError("Build cancelled");
        return false;
    }
    return true;
}

bool editor::Exporter::stageProtectedLayout(const fs::path& dir, const std::vector<std::string>& skip) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::string error;
    if (!androidMergeTree(getExportProjectRoot() / "assets", dir / "assets", skip, error) ||
        !androidMergeTree(getExportProjectRoot() / "lua", dir / "lua", {}, error) ||
        !androidMergeTree(getExportProjectRoot() / "content", dir, {}, error)) {
        setError(error);
        return false;
    }
    return true;
}

bool editor::Exporter::packageAndroidCompile() {
    if (!finalizeAndroid()) return false;
    std::error_code ec;

    setProgressRaw("Checking the build...", 0.97f);
    publish::ValidationTarget target;
    target.platform = config.platform;
    target.arch = platformArch(config.platform);
    target.backend = config.graphicBackend;
    target.executable = fs::relative(getResult().executable, stagingDir, ec).generic_string();
    target.flavour = config.developmentBuild ? "development" : "release";
    std::vector<std::string> findings;
    target.protection = protection.get();
    publish::validatePayload(stagingDir, target, findings);
    if (!findings.empty()) {
        setError("The built package does not pass the payload check: " + findings.front());
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(progressMutex);
        result.methodUsed = BuildMethod::Compile;
        result.androidRoute = AndroidRoute::Repack;
        result.contentDir = contentDir;
    }
    return swapStagingIntoPlace();
}
