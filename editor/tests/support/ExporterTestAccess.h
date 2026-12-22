// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// TEST-ONLY seam (Exporter.h befriends it): one definition for every test that reaches the
// exporter's internals

#include "Exporter.h"

#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <system_error>
#include <vector>

namespace jasperengine::editor {

    struct ExporterTestAccess {
        static void walkTree(Exporter& exporter, const std::filesystem::path& root, const Exporter::TreeVisitor& visit, std::error_code& ec) {
            exporter.walkTree(root, visit, ec);
        }
        static std::filesystem::path treeListFailure(const Exporter& exporter) { return exporter.treeListFailure; }
        // the export's wait for the model cooks its reloads need (#1138)
        static void waitForModelCooks(Exporter& exporter, const std::function<int()>& waiting) { exporter.waitForModelCooks(waiting); }
        using TreeStep = Exporter::TreeStep;

        // what preparing an export of `mode` for `platform` makes of `project` (prepareBuildProfile): the Android Min SDK
        // the build reads, and the warnings it found (a player build's, which it reports when it starts, and the result's)
        static unsigned int preparedAndroidMinSdk(Exporter& exporter, Project* project, ExportMode mode, BuildPlatform platform,
                                                  std::vector<BuildWarning>& warnings) {
            exporter.project = project;
            exporter.config.mode = mode;
            exporter.config.platform = platform;
            exporter.resetResult();
            exporter.prepareBuildProfile();
            warnings = exporter.profileWarnings;
            warnings.insert(warnings.end(), exporter.result.warnings.begin(), exporter.result.warnings.end());
            return exporter.settings->getAndroidProjectSettings().minSdk;
        }

        // a source export's Android Studio project written into targetDir (its workspaces/ and
        // platform/ copied there first); the export's error on failure
        static bool writeAndroidProjectSettings(Exporter& exporter, Project* project, const std::filesystem::path& targetDir, std::string& error,
                                                bool development = false) {
            exporter.project = project;
            // the settings an export reads (startExport sets them: the project, or a Build Profile's snapshot)
            exporter.settings = project;
            exporter.config.mode = ExportMode::SourceCode;
            exporter.config.targetDir = targetDir;
            exporter.config.developmentBuild = development;
            const bool ok = exporter.writeAndroidProjectSettings();
            error = exporter.getProgress().errorMessage;
            return ok;
        }

        // a prebuilt macOS build's bundle finished in stagingDir (a placeholder player staged there first, as the
        // runtime's is): bundle is the .app; the export's error on failure
        static bool finalizeMacOS(Exporter& exporter, Project* project, const std::filesystem::path& stagingDir, std::filesystem::path& bundle,
                                  std::string& error) {
            exporter.project = project;
            exporter.settings = project;
            exporter.stagingDir = stagingDir;
            bundle = stagingDir / (exporter.getAppName() + ".app");
            std::filesystem::create_directories(bundle / "Contents" / "MacOS");
            std::ofstream(bundle / "Contents" / "MacOS" / "jasperengine-player") << "player";
            const bool ok = exporter.finalizeMacOS();
            error = exporter.getProgress().errorMessage;
            return ok;
        }

        // the modules `project`'s settings allow (the most a game of it can need)
        static std::vector<std::string> settingsModules(const Project& project) { return Exporter::settingsModules(project, project); }

        // the notes of a finished release (or Development) Compile build whose report is written into outputDir, the
        // engine library as `engineLibrary` ("prebuilt" or "local") of the archive `id` holding `archiveModules`, for a
        // game whose content needs `gameModules`
        static std::vector<std::string> buildReportNotes(Exporter& exporter, Project* project, const std::filesystem::path& outputDir,
                                                         const std::string& engineLibrary, const std::string& id,
                                                         const std::vector<std::string>& archiveModules, const std::vector<std::string>& gameModules,
                                                         bool development) {
            exporter.project = project;
            exporter.settings = project;
            exporter.config.developmentBuild = development;
            exporter.config.buildType = "Release";
            exporter.result.engineLibrary = engineLibrary;
            exporter.result.engineLibraryId = id;
            exporter.prebuiltModules = archiveModules;
            exporter.moduleUsage.modules = std::set<std::string>(gameModules.begin(), gameModules.end());
            exporter.moduleUsageKnown = true;
            std::filesystem::create_directories(outputDir);
            exporter.writeBuildReport(outputDir, "compile");
            return exporter.getResult().notes;
        }

        // a source export's Xcode workspace written into targetDir (its workspaces/xcode copied there
        // first); the export's error on failure
        static bool writeAppleProjectSettings(Exporter& exporter, Project* project, const std::filesystem::path& targetDir, std::string& error,
                                              bool development = false) {
            exporter.project = project;
            exporter.settings = project;
            exporter.config.mode = ExportMode::SourceCode;
            exporter.config.targetDir = targetDir;
            exporter.config.developmentBuild = development;
            const bool ok = exporter.writeAppleProjectSettings();
            error = exporter.getProgress().errorMessage;
            return ok;
        }

        // the shader step of an export of `project` into targetDir: an Android Compile build's
        // (androidCompile), else a Desktop Compile build's, with `backends`, `keys` and the export's
        // default shader format; the export's error on failure
        static bool buildShaders(Exporter& exporter, Project* project, const std::filesystem::path& targetDir, const std::set<ShaderBackend>& backends,
                                 const std::set<ShaderKey>& keys, bool androidCompile, std::string& error,
                                 const std::shared_ptr<const BundleCook>& cook = {}, const std::vector<CookedBundle>* embedded = nullptr) {
            exporter.project = project;
            exporter.settings = project;
            exporter.config.mode = androidCompile ? ExportMode::Player : ExportMode::Desktop;
            exporter.config.targetDir = targetDir;
            exporter.config.selectedBackends = backends;
            exporter.config.selectedShaderKeys = keys;
            exporter.config.shaderOutputFormat = ExportConfig().shaderOutputFormat;
            exporter.androidCompile = androidCompile;
            exporter.bundleCook = cook;
            bool ok = exporter.buildAndSaveShaders();
            if (ok && embedded) {
                exporter.contentDir = exporter.getExportProjectRoot() / "content";
                ok = exporter.writeEmbeddedBundles(*embedded, 1);
            }
            exporter.androidCompile = false;
            error = exporter.getProgress().errorMessage;
            return ok;
        }

        // a prebuilt iOS player's staged Xcode project (projectDir: the runtime's template copied there)
        // given the game's native plugins and settings; the export's error on failure
        static bool addNativeToIosPlayer(Exporter& exporter, Project* project, const std::filesystem::path& projectDir, std::string& error) {
            exporter.project = project;
            exporter.settings = project;
            exporter.config.mode = ExportMode::Player;
            const bool ok = exporter.addNativeToIosPlayer(projectDir);
            error = exporter.getProgress().errorMessage;
            return ok;
        }

        // the shader keys an export of `project` builds (no --shader list, no Build Settings overrides)
        static std::set<ShaderKey> resolveShaderKeys(Exporter& exporter, Project* project) {
            exporter.project = project;
            exporter.settings = project;
            exporter.resolveShaderKeys();
            return exporter.config.selectedShaderKeys;
        }

        // a Desktop export's asset copy into targetDir/project/assets; the export's error on failure
        static bool copyAssets(Exporter& exporter, Project* project, const std::filesystem::path& targetDir, std::string& error,
                               const std::shared_ptr<const BundleCook>& cook = {}) {
            exporter.project = project;
            exporter.settings = project;
            exporter.config.mode = ExportMode::Desktop;
            exporter.config.assetsDir = project->getAssetsPath();
            exporter.config.targetDir = targetDir;
            exporter.bundleCook = cook;
            const bool ok = (!cook || exporter.planAssetStripping()) && exporter.copyAssets();
            error = exporter.getProgress().errorMessage;
            return ok;
        }

        // a source export's AppIcon set (appIconSetDir, the template's copy) with the project's icons
        static bool writeAppleAppIcon(Exporter& exporter, Project* project, const std::filesystem::path& appIconSetDir, std::string& error) {
            exporter.project = project;
            exporter.settings = project;
            const bool ok = exporter.writeAppleAppIcon(appIconSetDir);
            error = exporter.getProgress().errorMessage;
            return ok;
        }

        // VFX AC44: the Visual Effect shaders' notice of a build of `shaderKeys` into targetDir
        // (its shaderlib/ there); the export's error on failure
        static bool writeVfxLicense(Exporter& exporter, const std::set<ShaderKey>& shaderKeys, const std::filesystem::path& targetDir, std::string& error) {
            exporter.config.selectedShaderKeys = shaderKeys;
            exporter.config.targetDir = targetDir;
            const bool ok = exporter.writeVfxLicense();
            error = exporter.getProgress().errorMessage;
            return ok;
        }
        static const char* vfxLicensePath() { return Exporter::vfxLicensePath(); }

        // The notice step without optional shaders. Only Desktop also copies to a loose game folder.
        static bool exportLicenses(Exporter& exporter, Project& project, const std::filesystem::path& targetDir,
                                   const std::filesystem::path& destinationDir, std::string& error, ExportMode mode, bool androidCompile = false) {
            exporter.project = &project;
            exporter.settings = &project;
            exporter.config.mode = mode;
            exporter.androidCompile = androidCompile;
            exporter.config.targetDir = targetDir;
            exporter.config.destinationDir = destinationDir;
            const bool ok = exporter.writeEffectLicense() && (mode != ExportMode::Desktop || exporter.copyLicenses());
            error = exporter.getProgress().errorMessage;
            return ok;
        }

        // the shared compile tree (S33 R8) of a Desktop build of `project` compiling `modules` (S102 D7)
        static std::filesystem::path sharedBuildCacheDir(Exporter& exporter, Project* project, const std::vector<std::string>& modules) {
            exporter.project = project;
            exporter.settings = project;
            exporter.config.mode = ExportMode::Desktop;
            exporter.prebuiltModules = modules;
            return exporter.getSharedBuildCacheDir();
        }

        // a source export's iOS Xcode project (S102 R9) of `project` for those shader backends under that engine
        // library choice, with the archives of `libsDir`: whether the export goes on
        static bool applyIosEngineLibrary(Exporter& exporter, Project* project, EngineLibraryMode mode,
                                          const std::set<ShaderBackend>& backends, const std::filesystem::path& libsDir,
                                          const std::filesystem::path& xcodeDir) {
            exporter.project = project;
            exporter.settings = project;
            exporter.config.mode = ExportMode::SourceCode;
            exporter.config.engineLibrary = mode;
            exporter.config.selectedBackends = backends;
            exporter.config.engineLibsDir = libsDir;
            std::string pbx;
            return exporter.applyIosEngineLibrary(pbx, xcodeDir);
        }

        // a Desktop build linking the prebuilt engine library `id` whose configure refused it (S102 R7) for `reason`,
        // under that engine library choice
        static void refusePrebuiltEngine(Exporter& exporter, EngineLibraryMode mode, const std::string& id, const std::string& reason) {
            exporter.config.mode = ExportMode::Desktop;
            exporter.config.engineLibrary = mode;
            exporter.prebuiltEngine = true;
            exporter.result.engineLibrary = "prebuilt";
            exporter.result.engineLibraryId = id;
            exporter.fallBackFromPrebuiltEngine(reason);
        }

        // a Compile build's split symbols kept for publish prepare (S30 R23) from targetDir, the build linked on a
        // prebuilt engine library or in the shared tree; an Android Compile build names its ABIs' packaged libraries
        // (androidLibraries), else `executable` is the desktop one: whether the export goes on, the kept folder ("" none)
        static bool keepBuildSymbols(Exporter& exporter, Project* project, const std::filesystem::path& targetDir, bool prebuiltEngine,
                                     const std::map<std::string, std::vector<std::filesystem::path>>& androidLibraries,
                                     const std::filesystem::path& executable, std::filesystem::path& kept, std::string& error) {
            exporter.project = project;
            exporter.settings = project;
            exporter.config.platform = androidLibraries.empty() ? hostBuildPlatform() : BuildPlatform::Android;
            exporter.config.targetDir = targetDir;
            exporter.prebuiltEngine = prebuiltEngine;
            exporter.androidLibraries = androidLibraries;
            const bool ok = exporter.keepBuildSymbols(executable);
            kept = exporter.buildSymbolsDir;
            error = exporter.getProgress().errorMessage;
            return ok;
        }

        // a desktop build's check of its binaries (docs/specs/content-bundles.md R60, R62): whether the
        // export goes on, its error, and what its result says the check found
        static bool checkReleaseSymbols(Exporter& exporter, const std::vector<std::filesystem::path>& binaries, bool developmentBuild,
                                        std::string& error, std::string& found) {
            exporter.config.developmentBuild = developmentBuild;
            const bool ok = exporter.checkReleaseSymbols(binaries, true, "make a Development Build");
            error = exporter.getProgress().errorMessage;
            found = exporter.getResult().symbolCheck;
            return ok;
        }
    };

}
