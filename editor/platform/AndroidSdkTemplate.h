// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The template route of an Android build with Android SDKs (docs/specs/S103-android-compile-in-editor.md R7-R12, R17,
// D5): Maven dependencies, Gradle plugins, AARs, Java and Kotlin plugins and manifest merge rules are built by a pinned
// Gradle, run headless, once per dependency set. That run makes a project-specific player template (our player plus the
// SDKs, compiled and dexed, the manifest and the resources merged), cached in
// <project>/.jasperengine/android-templates/<fingerprint>/; every build then repacks it without Gradle, with the build's
// native libraries, content, icons, label and version (AndroidPackager buildAndroidPackageFromTemplate).
//
//   - R7: the fingerprint is the sha256 of android-deps.json, a canonical JSON of every input that acts inside Gradle
//     (each a value, or the sha256 of its file). Nothing else is an input.
//   - R8: the Gradle project is the Export-as-project one (engine/workspaces/androidstudio, NativeExportAndroid), with
//     the stub engine libraries as jniLibs, no game content, sentinels for the per-build manifest values, and
//     engine/platform/android/template/jasper-template.gradle, whose jasperTemplate task collects the outputs.
//   - R10: the per-build values the repack applies are behind sentinels; one an SDK's merge rule replaced moves into the
//     fingerprint (Inputs::moved), so no SDK rule is ever silently overridden.
//   - R12: three templates are kept; each is verified against template.json before use; a failed or cancelled build
//     leaves the previous one in place.

#include "Project.h"

#include "json.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <utility>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class CommandRunner;
}

namespace jasperengine::editor::platform::androidtemplate {

    namespace fs = std::filesystem;

    // The template's sentinels (R10): what the template build writes where the repack writes the build's value
    inline constexpr const char* SENTINEL_LABEL = "JE_SENTINEL_LABEL";
    inline constexpr const char* SENTINEL_FULLSCREEN = "JE_SENTINEL_FULLSCREEN";
    inline constexpr const char* SENTINEL_KEEP_SCREEN_ON = "JE_SENTINEL_KEEP_SCREEN_ON";
    inline constexpr const char* SENTINEL_THEME = "@style/JasperSentinelTheme";
    // the per-build settings behind them, as Inputs::moved and Build Settings name them
    inline constexpr const char* SETTING_LABEL = "label";
    inline constexpr const char* SETTING_FULLSCREEN = "fullscreen";
    inline constexpr const char* SETTING_KEEP_SCREEN_ON = "keep_screen_on";
    inline constexpr const char* SETTING_ORIENTATION = "orientation";
    // the launcher icon names of a template (each present, as the project's icons or a placeholder: AndroidIcons)
    inline constexpr const char* ICON_NAME = "ic_launcher_game";
    const std::vector<std::string>& iconResourceNames();

    // The template format; a template of another one is rebuilt
    inline constexpr int TEMPLATE_FORMAT = 1;
    // how many templates a project keeps (R12)
    inline constexpr size_t KEEP_TEMPLATES = 3;

    // The pinned tools a template is built with (S103 R1): part of the fingerprint
    struct ToolVersions {
        std::string jdk;
        std::string gradle;
        std::string agp;
        std::string buildTools;
        std::string platform;                          // android-<targetSdk>
        bool pinned = true;                            // false: a user's own tool (Preferences > External Tools)
    };

    // Where the template build's tools are
    struct GradleTools {
        fs::path sdk;
        fs::path jdk;
        fs::path gradleUserHome;
    };

    // R7's inputs
    struct Inputs {
        fs::path projectPath;
        // the effective native settings (S103 R22: NativePluginMerge::compute's android, the project's own united with
        // the plugin folders'; gradlePlugins included)
        AndroidProjectSettings settings;
        // the merged Android result of the plugin folders (NativePluginMerge::androidFingerprintInputs, R23): their
        // entries, plugin.yaml and Android files' sha256 values and substituted values
        std::vector<std::pair<std::string, std::string>> pluginInputs;
        // the plugin folders with a Gradle module of their own (NativePluginMerge::Effective::androidModules)
        std::vector<std::string> pluginModules;
        // the Gradle plugin config files (NativePluginMerge::Effective::androidConfigFiles): file name -> its android
        // folder below plugins/native
        std::map<std::string, std::string> configFiles;
        // the package's application id, as the build names it (the debug package suffix included)
        std::string applicationId;
        // the <uses-permission> names the template's manifest declares (the ticked ones, what the code and settings
        // need, and the extra ones)
        std::vector<std::string> permissions;
        bool astc = true;                              // <supports-gl-texture> ASTC (no ETC2 fallback)
        bool allowInsecureHttp = false;                // Player > Allow Insecure HTTP: the network security config
        bool development = false;                      // the build type: D8 and debuggable, or R8
        ToolVersions tools;
        std::string playerVersion;                     // the editor's version
        std::string playerSourcesSha256;               // the player template's own Java, resources and Gradle files
        // R10: the repack-applied settings whose sentinel an SDK rule replaced in this project, with this build's
        // values (they then act inside Gradle)
        std::map<std::string, std::string> moved;
    };

    // ---- a project's inputs (the build and Build Settings read them alike)

    // The tools a template is built with (S103 R1: the toolchains' probes; AGP and Gradle as the editor's Gradle project
    // pins them). False with error when a tool is missing or the editor's Gradle project names no version.
    bool templateTools(const fs::path& engineDir, unsigned int targetSdk, ToolVersions& versions, GradleTools* where, std::string& error);

    // R7's inputs of a build of `project` (`settings`: its Project Settings, a Build Profile's snapshot or the project):
    // the effective native settings (NativePluginMerge), the package's id as the build names it, the permissions (every
    // one a Gradle project of the game declares: Exporter::androidManifestPermissions over the project's Lua, HTML UI and
    // C++ scripts, each addition logged with `report`) and features. False with the merge's refusal (a conflict, a
    // missing plugin value) in error.
    bool projectInputs(const Project& project, const Project& settings, bool development, const ToolVersions& tools, Inputs& inputs,
                       std::string& error, bool report = false);

    // A repack-applied setting's value as the build writes it (R10: once a sentinel moved it into the fingerprint)
    std::string movedSettingValue(const Project& settings, const std::string& setting);

    // What Build Settings shows (S103 R14): the current fingerprint, and whether the newest cached template is it
    struct TemplateState {
        std::string fingerprint;
        bool cached = false;                 // a template of this fingerprint is in the cache
        bool hasTemplate = false;            // any template is
        std::vector<std::string> changed;    // the inputs that differ from the newest template's
        std::map<std::string, std::string> moved;   // the settings an SDK's merge rule moved into it, and the rule
        std::string error;                   // the inputs could not be read (the build would fail on it)
    };
    TemplateState templateState(const Project& project, bool development);

    // ---- R7: the dependency-set fingerprint

    // android-deps.json; false with error when a file cannot be read
    bool depsDocument(const Inputs& inputs, nlohmann::json& document, std::string& error);
    // the canonical text: keys sorted, no whitespace, UTF-8 as is
    std::string canonicalJson(const nlohmann::json& document);
    // the sha256 of the canonical text (64 lowercase hex digits)
    std::string fingerprintOf(const nlohmann::json& document);
    // the inputs whose values differ between two documents ("android.gradle_dependencies", "files/...")
    std::vector<std::string> changedInputs(const nlohmann::json& before, const nlohmann::json& after);

    // The sha256 of the files a player template is built from below the editor's engine/: its Java, its resources,
    // the Gradle project and jasper-template.gradle ("" when the folder cannot be read)
    std::string playerSourcesSha256(const fs::path& engineDir);

    // ---- R12: the cache

    // <project internal path>/android-templates
    fs::path cacheRoot(const fs::path& projectInternalPath);
    // "" when dir holds a complete template: its template.json, of this format, lists every file with the sha256 it
    // has. Else why not
    std::string verifyTemplate(const fs::path& dir);
    // writes template.json: `meta` plus "files", every file below dir with its sha256 and size
    bool writeTemplateJson(const fs::path& dir, nlohmann::json meta, std::string& error);
    // removes all but the `keep` newest templates (template.json's "created", then the folder's time), never `current`;
    // also staging folders of builds that are gone. The removed folders
    std::vector<fs::path> evictTemplates(const fs::path& root, size_t keep, const std::string& current);
    // renames a complete template folder into root/<fingerprint> (replacing a damaged one there)
    bool installTemplate(const fs::path& staging, const fs::path& root, const std::string& fingerprint, std::string& error);

    // The settings moved into the fingerprint (R10), per base fingerprint (that of the inputs without them):
    // root/moved.json
    // setting -> the rule that moved it (missingSentinels' words)
    std::map<std::string, std::string> movedSettings(const fs::path& root, const std::string& baseFingerprint);
    bool recordMovedSettings(const fs::path& root, const std::string& baseFingerprint, const std::map<std::string, std::string>& settings,
                             std::string& error);

    // The sentinels of a merged manifest (R10): each repack-applied setting whose sentinel is not where the editor writes
    // it, with the reason ("tools:replace on android:label")
    std::map<std::string, std::string> missingSentinels(const std::string& mergedManifest, const std::vector<std::string>& expected);

    // ---- R8: building a template (and the full Gradle build S103 AC7 compares a repack with)

    struct GradleBuild {
        Inputs inputs;
        fs::path engineDir;            // the editor's engine/ (workspaces/androidstudio, platform/android)
        fs::path workDir;              // the Gradle project is written in workDir/gradle
        fs::path libsDir;              // <abi>/*.so for jniLibs (a player runtime's android/lib)
        GradleTools tools;
        // a full build (S103 AC7): the per-build values written in, the content, the format and the ABIs. Else a
        // template, collected into templateOut
        bool full = false;
        fs::path templateOut;
        fs::path contentDir;           // full: the game's content (the package's assets root)
        std::string format;            // full: "apk" or "aab"
        std::vector<std::string> abis; // full: the ABIs packaged
        // full: the repack-applied values
        std::string label;
        unsigned int versionCode = 1;
        std::string versionName = "1.0";
        PresentationSettings presentation;
    };

    // Writes the Gradle project; false with error on a problem in the project's settings or files
    bool writeGradleProject(const GradleBuild& build, std::string& error);

    // A Gradle line that names a file and line (Kotlin's "e: file:///a.kt:3:5", javac's "a.java:3: error:", the manifest
    // merger's and aapt2's), or a dependency that could not be resolved, with the repositories searched; "" otherwise
    std::string gradleDiagnostic(const std::string& line);

    // What a Gradle line says about a JVM of the build running out of memory: "heap" (Java heap space, GC overhead,
    // the daemon stopped as its heap is exhausted or its collector thrashes), "metaspace", "kotlin" (the Kotlin
    // compiler's own daemon), "killed" (the build daemon disappeared, as the system's out-of-memory killer leaves it);
    // "" for any other line
    std::string gradleMemoryFailure(const std::string& line);

    // The line a build that ran out of memory leads its error with: the cause, the value the build used
    // (jvmArgs: org.gradle.jvmargs, "" when unknown), the setting that changes it (Project Settings > Native Plugins >
    // Android > Gradle Properties, android.gradle_properties) with an example line, and this machine's memory
    // (systemMiB, 0 when unknown), which bounds it
    std::string gradleMemoryAdvice(const std::string& cause, const std::string& jvmArgs, int systemMiB);

    // The memory the editor's own Gradle runs (a template, its full build) get from this machine (physicalMiB and
    // cores: 0 when unknown): a heap of a quarter of the memory within 2 and 8 GiB (the Android documentation's
    // metaspace and encoding with it), the Kotlin daemon's own heap at most 2 GiB, and about one parallel worker per GiB
    // of heap within 2 and the cores. Unknown memory: the exported project's constant 4 GiB line and no workers cap
    struct GradleMemory {
        std::string jvmArgs;          // org.gradle.jvmargs
        std::string kotlinJvmArgs;    // kotlin.daemon.jvmargs
        unsigned workersMax = 0;      // org.gradle.workers.max; 0: Gradle's own default (the cores)
    };
    GradleMemory gradleMemoryFor(int physicalMiB, unsigned cores);

    // Its gradle.properties lines, but for the keys the project's own lines set (android.gradle_properties), key by
    // key; with the project's org.gradle.jvmargs none at all: the workers and the Kotlin heap derive from our heap
    std::vector<std::string> gradleMemoryLines(const GradleMemory& memory, const std::vector<std::string>& projectLines);

    // Runs Gradle headless (--no-daemon, GRADLE_USER_HOME, the build's cancel through runner), each line to onLine,
    // with this machine's gradleMemoryLines written into the project's gradle.properties first (after the
    // fingerprint: a template does not depend on the machine that built it).
    // False with an error holding Gradle's diagnostics (file and line) and its "What went wrong", led by the
    // memory advice when a JVM of the build ran out of memory (gradleMemoryAdvice).
    bool runGradle(const GradleBuild& build, CommandRunner& runner, const std::function<void(const std::string&)>& onLine,
                   std::string& error);

    // The file a full build made (app/build/outputs/apk|bundle/<variant>/*), "" when none
    fs::path fullBuildOutput(const GradleBuild& build);

    // ---- the template a build uses (R8, R12)

    struct EnsureRequest {
        GradleBuild build;             // inputs, engineDir, libsDir (the stub libraries), tools; workDir and templateOut
                                       // are set here (a staging folder in the cache)
        fs::path root;                 // cacheRoot()
        bool rebuild = false;          // Rebuild Android Template (build --rebuild-android-template)
        // this build's value of a repack-applied setting (R10), for when its sentinel moved it into the fingerprint
        std::function<std::string(const std::string& setting)> movedValue;
        fs::path bundletool;           // the jar that dumps the bundle's config
    };

    struct EnsureResult {
        fs::path dir;                  // root/<fingerprint>
        std::string fingerprint;
        bool built = false;            // false: the cached one
        std::string rebuildReason;     // why it was built ("no template of this dependency set", ...)
        std::vector<std::string> changed;   // the inputs that differ from the newest template's
        nlohmann::json deps;           // android-deps.json
        std::map<std::string, std::string> moved;   // settings moved into the fingerprint, with the rule that did it
        double gradleSeconds = 0;
    };

    // The template of the request's dependency set: the cached one when it verifies, else built with Gradle and put in
    // place complete (a failed or cancelled build leaves the cache as it was). Gradle's lines go to onLine.
    bool ensureTemplate(const EnsureRequest& request, CommandRunner& runner, const std::function<void(const std::string&)>& onLine,
                        EnsureResult& result, std::string& error);

    // The newest template's android-deps.json in root (null when there is none): Build Settings compares it with the
    // current one ("Rebuilds on next build: <changed input>")
    nlohmann::json newestTemplateDeps(const fs::path& root, std::string* fingerprint = nullptr);

}
