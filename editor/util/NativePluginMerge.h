// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Drop-in native plugins (docs/specs/S103-android-compile-in-editor.md R19-R23,
// docs/mcp/guide/native-bridge.md §8-10): a folder plugins/native/<Name>/ with a plugin.yaml
// brings its sources, SDK dependencies, manifest and Info.plist entries and the per-project
// values it needs. Each build merges them with the project-wide settings (the "project" plugin)
// into the effective native settings, of the same shape as the project's own, so every exporter
// (Android Gradle project, Xcode, Web, the prebuilt carry), NativeNeeds and the Android template
// fingerprint read one result. Nothing a plugin contributes is ever written into the project's
// settings: deleting its folder removes it from the next build.

#include "Project.h"
#include "ShippingTypes.h"
#include "util/ApplePrivacy.h"

#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace jasperengine::editor::NativePluginMerge {

    namespace fs = std::filesystem;

    // plugin.yaml schemaVersion this editor reads; a newer one is refused
    constexpr int SCHEMA_VERSION = 1;

    // The source name of the project-wide settings and the flat platform folders
    constexpr const char* PROJECT = "project";

    // A per-project value a plugin declares (plugin.yaml values[])
    struct ValueSpec {
        std::string name;                     // ADSKIT_ANDROID_APP_ID: used as ${ADSKIT_ANDROID_APP_ID}
        bool required = false;
        bool hasDefault = false;
        std::string defaultValue;
        std::vector<std::string> platforms;   // android, ios, macos, web; empty: every platform
        std::string description;
        bool appliesTo(const std::string& platform) const;
    };

    // plugin.yaml, schema v1. Each section holds only the native-plugin fields of the
    // project-wide settings of the same name (android.gradle_dependencies, ios.cocoapods, ...)
    struct Manifest {
        int schemaVersion = SCHEMA_VERSION;
        std::string name;
        std::string version;
        std::string description;
        std::vector<ValueSpec> values;
        AndroidProjectSettings android;       // gradleDependencies, gradleRepositories, gradlePlugins, gradleProperties,
                                              // extraPermissions (plugin.yaml: permissions), manifestXml, manifestApplicationXml
        IOSProjectSettings ios;               // cocoapods, swiftPackages, frameworks, plistEntries, plistXml, entitlementsXml
        MacOSProjectSettings macos;           // frameworks, plistEntries
        ApplePrivacy::Manifest privacy;       // apple.privacy
        std::vector<std::string> scriptUrls;  // web.script_urls
    };

    // Reads plugin.yaml. `file` names it in messages ("plugins/native/AdsKit/plugin.yaml"),
    // `folderName` is the folder it is in (name must equal it, compared case-insensitively).
    // False with `error` for YAML that does not parse, a newer schemaVersion (naming the editor
    // needed), a name that differs from the folder or a value that is not a NAME. An unknown key
    // is a warning naming the file and line, so a newer plugin still loads.
    bool parseManifest(const std::string& text, const std::string& file, const std::string& folderName, Manifest& out,
                       std::vector<std::string>& warnings, std::string& error);

    // A plugin name: [A-Za-z][A-Za-z0-9_-]*, and none of the reserved platform folder names
    bool isPluginName(const std::string& name);

    // The commented plugin.yaml New Plugin Folder writes
    std::string manifestTemplate(const std::string& name);

    // project.yaml nativePlugins (MCP native_plugins.<Name>.<VALUE>): plugin -> value -> text
    using Values = std::map<std::string, std::map<std::string, std::string>>;

    // One plugin folder as the build sees it
    struct Plugin {
        std::string name;                 // the folder's name
        Manifest manifest;                // as read (no substitution)
        std::string error;                // plugin.yaml could not be used: the folder contributes nothing and fails every build
        std::vector<std::string> warnings;
        // its platform folders' files, relative to <name>/<platform>, as NativePlugins::Scan lists them
        std::map<std::string, std::vector<std::string>> files;
        // the platforms it contributes to: its manifest sections and platform folders
        // ("android", "ios", "macos", "web", "cpp"; apple/ counts for ios and macos)
        std::vector<std::string> platforms;
    };

    // The project-wide side of a merge
    struct ProjectInput {
        AndroidProjectSettings android;
        IOSProjectSettings ios;
        MacOSProjectSettings macos;
        WebProjectSettings web;
        ApplePrivacy::Manifest privacy;
        Values values;
        // Gradle plugin config files of the flat android/ folder (google-services.json ...)
        std::vector<std::string> androidConfigFiles;
    };

    // One merged entry and the plugins it came from ("project" for the project-wide settings)
    struct Item {
        std::string platform;             // android, ios, macos, apple (both), web
        std::string key;                  // the setting's MCP key: "android.gradle_dependencies"
        std::string value;                // the entry as the exporters read it
        std::vector<std::string> from;    // plugin names, "project" first when it is one of them
    };

    // Two sources that want different things; a build of one of `platforms` fails on it
    struct Conflict {
        std::vector<std::string> platforms;
        std::string key;
        std::vector<std::string> plugins;  // both sources
        std::string message;               // "AdsKit wants a:b:24.1.0, Mediation wants a:b:23.6.0: pin one in ..."
    };

    // A required value with no setting and no default
    struct MissingValue {
        std::string plugin;
        std::string value;
        std::vector<std::string> platforms;   // empty: every platform
        // "Plugin AdsKit needs ADSKIT_ANDROID_APP_ID: set it in Project Settings > Native Plugins > AdsKit"
        std::string message;
        bool appliesTo(const std::string& platform) const;
    };

    struct Effective {
        // The project's settings with their native-plugin fields replaced by the merged ones
        AndroidProjectSettings android;
        IOSProjectSettings ios;
        MacOSProjectSettings macos;
        WebProjectSettings web;
        ApplePrivacy::Manifest privacy;
        // the plugin folders, in name order (the merge order)
        std::vector<Plugin> plugins;
        // the substituted value each plugin's entries used: plugin -> value -> text
        Values substituted;
        std::vector<Item> items;
        std::vector<Conflict> conflicts;
        std::vector<MissingValue> missing;
        std::vector<std::string> notes;       // a project-wide pin overriding a plugin
        std::vector<std::string> warnings;    // folders without plugin.yaml, unknown keys
        // values stored for plugins that are not there (shown greyed, never applied)
        Values orphanValues;
        // Gradle plugin config files: file name -> the android folder holding it, below
        // plugins/native ("android", "Firebase/android")
        std::map<std::string, std::string> androidConfigFiles;

        bool hasPluginFolders() const { return !plugins.empty(); }
        // The plugin folders with Android sources, resources or libraries: one Gradle module each
        std::vector<std::string> androidModules() const;
        // What fails a build for `platform` ("android", "ios", "macos", "web", "linux", "windows";
        // "all" for Export as project, which writes every platform): every error, one per line, in
        // the order a user should fix them; "" when the build may go on
        std::string errorFor(const std::string& platform) const;
    };

    // The pure merge (R21, R22): the project-wide settings first, then each plugin in name order
    Effective merge(const ProjectInput& project, std::vector<Plugin> plugins);

    // The plugin folders of a project (R19), each with its plugin.yaml read; `warnings` gets one
    // line per folder below plugins/native that is neither a platform folder nor a plugin
    std::vector<Plugin> scanPlugins(const fs::path& projectPath, std::vector<std::string>* warnings = nullptr);

    // THE effective native settings of a project: what every build reads (R22). Reads
    // plugins/native and the project's settings; also checks Android class names across folders
    // and the Gradle plugin config files. Main thread or a copy of the project.
    Effective compute(const Project& project);
    // The same from a project folder and its project-wide settings (the flat android/ folder's
    // config files are found here, whatever `project` says)
    Effective compute(const fs::path& projectPath, ProjectInput project);

    // The Gradle module of a plugin folder: "np-<name>" (R22)
    std::string androidModuleName(const std::string& plugin);

    // Gradle plugin config files of an android folder: its top-level *.json files
    // (google-services.json, agconnect-services.json), relative to that folder
    std::vector<std::string> androidConfigFiles(const std::vector<std::string>& androidFiles);

    // S103 R7 / R23: the merged Android result for the Android template's fingerprint, as sorted
    // (name, value) pairs for android-deps.json:
    //   "settings/<key>/<n>"            each entry of the merged android.* native fields
    //   "plugin/<Name>/plugin.yaml"     its sha256, for each plugin with Android entries or files
    //   "plugin/<Name>/android/<file>"  the sha256 of each of its Android files
    //   "plugin/<Name>/value/<VALUE>"   each substituted value that applies to Android
    // A plugin with only Apple or web entries is not an input. The flat android/ folder is not
    // listed here (R7 lists it as its own input).
    std::vector<std::pair<std::string, std::string>> androidFingerprintInputs(const Effective& effective, const fs::path& projectPath);

}
