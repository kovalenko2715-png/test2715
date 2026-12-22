// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The template route of an Android Compile build (docs/specs/S103-android-compile-in-editor.md
// R7-R12): the project template Gradle builds once per Android dependency set, repacked with the
// native libraries runAndroidCompile built (androidLibraries) and the staged content (contentDir).
// The template's Gradle side is engine/platform/android/template/jasper-template.gradle; the rest is
// platform/AndroidSdkTemplate (fingerprint, cache, Gradle) and AndroidPackager (the repack).

#include "Exporter.h"

#include "Out.h"
#include "export/AndroidNativeBuild.h"
#include "platform/AndroidPackager.h"
#include "platform/AndroidSdkTemplate.h"
#include "platform/AndroidTools.h"
#include "publish/PayloadValidator.h"
#include "util/FileUtils.h"

#include <chrono>
#include <cstdlib>
#include <set>

using namespace jasperengine;
using namespace jasperengine::editor;

bool Exporter::repackAndroidTemplate(const BuildMethodChoice& choice) {
    namespace at = platform::androidtemplate;
    setProgressRaw("Preparing the Android template...", 0.87f);
    const AndroidProjectSettings& own = settings->getAndroidProjectSettings();
    const fs::path engineDir = FileUtils::getEngineDir();
    // R7's inputs, and R1's tools (runAndroidCompile checked them, Gradle among them)
    std::string error;
    at::ToolVersions versions;
    at::GradleTools tools;
    at::Inputs inputs;
    const bool development = config.buildType == "Debug" || config.developmentBuild;
    if (!at::templateTools(engineDir, own.targetSdk, versions, &tools, error) || !at::projectInputs(*project, *settings, development, versions, inputs, error, true)) {
        setError(error);
        return false;
    }

    at::EnsureRequest request;
    request.build.inputs = inputs;
    request.build.engineDir = engineDir;
    // the engine's libraries in the template build: this build's (valid shared libraries, which AGP packages as they
    // are); they only hold the slots the repack fills, so they are no input
    request.build.libsDir = config.targetDir / "android-template-libs";
    std::error_code ec;
    fs::remove_all(request.build.libsDir, ec);
    for (const auto& [abi, libraries] : androidLibraries) {
        fs::create_directories(request.build.libsDir / abi, ec);
        for (const fs::path& library : libraries) fs::copy_file(library, request.build.libsDir / abi / library.filename(), ec);
    }
    if (ec || androidLibraries.empty()) {
        setError("the Android template build's libraries: " + (ec ? ec.message() : std::string("the native build made none")));
        return false;
    }
    request.build.tools = tools;
    request.root = at::cacheRoot(project->getProjectInternalPath());
    request.rebuild = config.rebuildAndroidTemplate;
    const PresentationSettings presentation = settings->getPresentationSettings();
    const std::string label = at::movedSettingValue(*settings, at::SETTING_LABEL);
    request.movedValue = [this](const std::string& setting) { return at::movedSettingValue(*settings, setting); };
    request.build.label = label;
    request.build.presentation = presentation;
    request.bundletool = platform::AndroidTools::bundletoolJar([this]() { return isCancelled(); }, error);
    if (request.bundletool.empty()) {
        setError(error == "cancelled" ? "Build cancelled" : error);
        return false;
    }

    at::EnsureResult ensured;
    if (!config.androidFullGradle) {
        setProgressRaw("Android template...", 0.88f);
        // R17: what the template route adds to the fast route on a cached template (the fingerprint, the template's check)
        const auto checkStarted = std::chrono::steady_clock::now();
        if (!at::ensureTemplate(request, commandRunner, [](const std::string& line) { Out::build("%s", line.c_str()); }, ensured, error)) {
            setError(error);
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(progressMutex);
            result.androidTemplate = std::string(ensured.built ? "built " : "cached ") + ensured.fingerprint;
        }
        if (ensured.built) {
            std::string changed;
            for (size_t i = 0; i < ensured.changed.size() && i < 5; i++) changed += (i ? ", " : "") + ensured.changed[i];
            Out::info("Android template %s built in %.1f s (%s%s)", ensured.fingerprint.substr(0, 12).c_str(), ensured.gradleSeconds,
                      ensured.rebuildReason.c_str(), changed.empty() ? "" : (": " + changed).c_str());
        } else {
            Out::info("Android template %s: up to date, repacked without Gradle (fingerprint and check: %.2f s)",
                      ensured.fingerprint.substr(0, 12).c_str(), std::chrono::duration<double>(std::chrono::steady_clock::now() - checkStarted).count());
        }
    }
    for (const std::string& reason : choice.androidTemplateReasons) Out::info("Android template input: %s", reason.c_str());

    // R11: the repack, one package per format/ABI choice as finalizeAndroid makes them
    setProgressRaw("Packaging for Android...", 0.9f);
    platform::AndroidPackage package;
    package.settings = inputs.settings;
    package.presentation = presentation;
    package.label = label;
    package.applicationId = inputs.applicationId;
    package.versionCode = std::max(1u, settings->getApplicationVersionCode(own.versionCode));
    package.versionName = settings->getApplicationVersion(own.versionName);
    if (package.versionName.empty()) package.versionName = "1.0";
    package.astc = inputs.astc;
    package.contentDir = contentDir;
    package.contentFolder.clear();
    package.nativeLibraries = androidLibraries;
    package.bundleMetadata = androidDebugMetadata;
    // a release bundle's native debug metadata of every library the build packages, as AGP extracts it (the engine's
    // comes with the native build; the C++ runtime's is made here, from the NDK's copy before the strip)
    if (!androidDebugMetadata.empty()) {
        // (at the level the engine's was made at: Project Settings > Android > Debug Symbols)
        const std::string& level = own.debugSymbols;
        for (const std::string& abi : androidAbis) {
            const fs::path out = config.targetDir / "android-debug-metadata" / abi / androidnative::debugMetadataFile(androidnative::CXX_SHARED, level);
            fs::create_directories(out.parent_path(), ec);
            if (!commandRunner.run(androidnative::debugMetadataArguments(*androidTools, androidnative::cxxShared(*androidTools, abi), out, level),
                                   config.targetDir)) {
                setError(isCancelled() ? "Build cancelled" : "llvm-objcopy failed on the " + abi + " libc++_shared.so");
                return false;
            }
            package.bundleMetadata[androidnative::debugMetadataPath(abi, androidnative::CXX_SHARED, level)] = out;
        }
    }
    package.projectPath = project->getProjectPath();
    package.format = config.androidFormat;
    package.debug = development;
    package.keystore = own.keystorePath.empty() || own.keystorePath.is_absolute() ? own.keystorePath : project->getProjectPath() / own.keystorePath;
    package.keystoreAlias = own.keystoreAlias;
    package.keystorePassword = config.keystorePassword;
    package.keyPassword = config.keyPassword;
    package.bundletool = request.bundletool;
    std::vector<std::vector<std::string>> packages;
    if (!config.androidRunAbi.empty()) {
        package.format = AndroidFormat::Apk;
        packages.push_back({config.androidRunAbi});
    } else if (config.androidFormat == AndroidFormat::ApkPerAbi) {
        for (const std::string& abi : androidAbis) packages.push_back({abi});
    } else {
        packages.push_back(androidAbis);
    }
    const auto repackStarted = std::chrono::steady_clock::now();
    std::vector<fs::path> outputs;
    std::vector<BuildWarning> warnings;
    for (const std::vector<std::string>& abis : packages) {
        package.abis = abis;
        const std::string suffix = config.androidFormat == AndroidFormat::ApkPerAbi || !config.androidRunAbi.empty() ? "-" + abis.front() : "";
        package.workDir = config.targetDir / ("android" + suffix);
        package.output = stagingDir / (getAppName() + suffix + (package.format == AndroidFormat::Aab ? ".aab" : ".apk"));
        if (!config.androidFullGradle) {
            if (!platform::buildAndroidPackageFromTemplate(package, ensured.dir, commandRunner, [this]() { return isCancelled(); }, warnings, error)) {
                setError(error);
                return false;
            }
            outputs.push_back(package.output);
            continue;
        }
        // S103 AC7: a full Gradle build of the template's project instead, signed as the repack is, of the libraries as the
        // native build made them before the strip (AGP strips them, as R5 does)
        const fs::path unstripped = config.targetDir / ("android-unstripped" + suffix);
        fs::remove_all(unstripped, ec);
        for (const std::string& abi : abis) {
            fs::create_directories(unstripped / abi, ec);
            fs::copy_file(androidSymbolsDir() / abi / androidnative::LIBRARY, unstripped / abi / androidnative::LIBRARY, ec);
            if (!ec) fs::copy_file(androidnative::cxxShared(*androidTools, abi), unstripped / abi / "libc++_shared.so", ec);
            if (ec) {
                setError("the full Gradle build's libraries: " + ec.message());
                return false;
            }
        }
        at::GradleBuild full = request.build;
        full.full = true;
        full.workDir = config.targetDir / ("android-gradle" + suffix);
        full.libsDir = unstripped;
        full.contentDir = contentDir;
        full.format = package.format == AndroidFormat::Aab ? "aab" : "apk";
        full.abis = abis;
        full.versionCode = package.versionCode;
        full.versionName = package.versionName;
        if (!at::writeGradleProject(full, error) ||
            !at::runGradle(full, commandRunner, [](const std::string& line) { Out::build("%s", line.c_str()); }, error)) {
            setError(error);
            return false;
        }
        const fs::path made = at::fullBuildOutput(full);
        if (made.empty()) {
            setError("the full Gradle build made no " + full.format);
            return false;
        }
        if (!platform::signAndroidPackage(package, made, commandRunner, warnings, error)) {
            setError(error);
            return false;
        }
        outputs.push_back(package.output);
    }
    if (!config.androidFullGradle)
        Out::info("Android template repack: %.2f s", std::chrono::duration<double>(std::chrono::steady_clock::now() - repackStarted).count());
    for (BuildWarning& warning : platform::bundleSymbolsSizeWarnings(outputs)) warnings.push_back(std::move(warning));
    std::set<std::string> warned;
    for (const BuildWarning& warning : warnings)
        if (warned.insert(warning.code + "\n" + warning.message).second) warn(warning.code, warning.message);

    // as the fast route: the payload check, then the staged build in place
    setProgressRaw("Checking the build...", 0.97f);
    publish::ValidationTarget target;
    target.platform = config.platform;
    target.arch = platformArch(config.platform);
    target.backend = config.graphicBackend;
    target.executable = fs::relative(outputs.front(), stagingDir, ec).generic_string();
    target.flavour = development ? "development" : "release";
    std::vector<std::string> findings;
    target.protection = protection.get();
    publish::validatePayload(stagingDir, target, findings);
    if (!findings.empty()) {
        setError("The built package does not pass the payload check: " + findings.front());
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(progressMutex);
        result.executable = outputs.front();
        result.artifacts = outputs;
        result.debuggable = package.debug;
        result.methodUsed = BuildMethod::Compile;
        result.androidRoute = AndroidRoute::Template;
        result.contentDir = contentDir;
    }
    return swapStagingIntoPlace();
}
